"""Declaration checks: which new classes, members, header functions and enums lack a comment, and which comments say too little.

The file is parsed with tree-sitter. A declaration has a comment when an own-line comment, or
the last of a block of them, ends on the line directly above it, or when a comment starts on its
last line after it. One comment above the first of a group of data members with no blank line
between them covers the whole group. A declaration counts as changed when the line it starts on
does. Anything inside or overlapping a region tree-sitter could not parse is skipped, and so is a
declaration made by a call-like macro such as ACMD(do_look).

Without tree-sitter the checks report one advisory finding saying how to install it.
"""

from __future__ import annotations

import re
from dataclasses import dataclass, field
from typing import TYPE_CHECKING, Callable, Dict, FrozenSet, List, Optional, Set, Tuple

from scripts.lint.findings import Finding, Severity, guide_section

try:
    import tree_sitter
    import tree_sitter_cpp
except ImportError:
    TREE_SITTER_AVAILABLE = False
else:
    TREE_SITTER_AVAILABLE = True

if TYPE_CHECKING:
    from tree_sitter import Node, Parser

# How to install the parser, quoted by the finding reported when it is missing.
SETUP_HINT = "run: make lint-setup"

# The style-reference section every declaration rule cites.
COMMENTS_SECTION = 11

# The suffixes of header files, for the header-only rules.
HEADER_SUFFIXES = (".h", ".hpp")

# Nodes that wrap a declaration without changing its scope: conditional compilation and templates.
SCOPE_WRAPPERS = frozenset(
    (
        "preproc_if", "preproc_ifdef", "preproc_else", "preproc_elif", "preproc_elifdef",
        "template_declaration",
    )
)

# The bodies whose declarations are at namespace scope: the file, a namespace and an extern "C" block.
NAMESPACE_SCOPES = frozenset(("translation_unit", "declaration_list"))

# The body of a class, struct or union.
CLASS_SCOPE = "field_declaration_list"

# Nodes that start a declaration whose type specifier begins on the same line; a comment above
# them documents the class or enum they define.
TYPE_DECLARATION_WRAPPERS = frozenset(("declaration", "type_definition", "field_declaration"))

# The specifiers that mark a method as overriding a base-class method.
OVERRIDE_SPECIFIERS = frozenset((b"override", b"final"))

# Declarator nodes that wrap the declared name or function without changing what is declared.
DECLARATOR_WRAPPERS = frozenset(("pointer_declarator", "reference_declarator", "init_declarator"))

# Node types that can hold the declared name at the bottom of a declarator chain.
NAME_NODES = frozenset(
    (
        "identifier", "field_identifier", "type_identifier", "qualified_identifier",
        "destructor_name", "operator_name", "template_function",
    )
)

# The name of a call-like macro: an all-caps identifier, as in ACMD or SPECIAL.
MACRO_NAME = re.compile(r"^[A-Z][A-Z0-9_]*$")

# Words of a comment, after lower-casing.
COMMENT_WORD = re.compile(r"[a-z0-9]+")

# The boundaries inside a PascalCase or camelCase name.
CASE_BOUNDARY = re.compile(r"(?<=[a-z0-9])(?=[A-Z])|(?<=[A-Z])(?=[A-Z][a-z])")

# Words that carry no meaning of their own, ignored when deciding whether a comment echoes a name.
STOP_WORDS: FrozenSet[str] = frozenset(
    (
        "a", "an", "the", "of", "for", "to", "in", "on", "at", "by", "and", "or", "is", "are",
        "this", "that", "with", "its", "it", "be", "as", "from",
    )
)


@dataclass
class SourceFile:
    """One parsed file and the lookups every rule shares."""

    # The file's repository-relative path.
    path: str
    # The file's bytes, as parsed.
    source: bytes
    # The file's lines, without their line endings.
    lines: List[bytes]
    # Whether the file is a header, for the header-only rules.
    is_header: bool
    # The comments ending on each 0-based row.
    comments_ending: Dict[int, List[Node]] = field(default_factory=dict)
    # The comments starting on each 0-based row.
    comments_starting: Dict[int, List[Node]] = field(default_factory=dict)
    # The byte ranges, end exclusive, of every ERROR and MISSING node.
    error_ranges: List[Tuple[int, int]] = field(default_factory=list)
    # The (start, end) bytes of each data member to the first data member of its group.
    group_leaders: Dict[Tuple[int, int], Node] = field(default_factory=dict)


@dataclass(frozen=True)
class DeclarationRule:
    """One declaration rule and how its findings read."""

    # The rule's kebab-case id.
    rule: str
    # Whether the rule's findings block.
    severity: Severity
    # The finding's message; "{name}" is replaced by the declared name.
    message: str
    # Whether a node is a declaration this rule requires a comment on; None for the rules that
    # judge the comments that are there.
    selects: Optional[Callable[[Node, SourceFile], bool]] = None
    # Whether a comment above the first member of the node's group covers the node.
    group_covers: bool = False


def _text(node: Node, source: bytes) -> str:
    """The source text of node."""
    return source[node.start_byte : node.end_byte].decode("utf-8", errors="replace")


def _key(node: Node) -> Tuple[int, int]:
    """A node's byte range, which identifies it among the nodes of one tree."""
    return (node.start_byte, node.end_byte)


def _scope(node: Node) -> Optional[str]:
    """The type of the body that declares node, looking through preprocessor conditionals and templates."""
    parent = node.parent
    while parent is not None and parent.type in SCOPE_WRAPPERS:
        parent = parent.parent
    return None if parent is None else parent.type


def _declarators(node: Node) -> List[Node]:
    """The declarator children of a declaration node."""
    return node.children_by_field_name("declarator")


def _inner_declarator(declarator: Node) -> Optional[Node]:
    """The declarator a wrapper declarator wraps, or None.

    A reference declarator has no declarator field; what it wraps is its only named child.
    """
    inner = declarator.child_by_field_name("declarator")
    if inner is None and declarator.type == "reference_declarator":
        inner = next(iter(declarator.named_children), None)
    return inner


def _function_declarator(declarator: Optional[Node]) -> Optional[Node]:
    """The function declarator a declarator declares a function with, or None for a variable or function pointer."""
    while declarator is not None and declarator.type in DECLARATOR_WRAPPERS:
        declarator = _inner_declarator(declarator)
    if declarator is None or declarator.type != "function_declarator":
        return None
    inner = declarator.child_by_field_name("declarator")
    if inner is None or inner.type == "parenthesized_declarator":
        return None
    return declarator


def _declared_function(node: Node) -> Optional[Node]:
    """The function declarator of a function declaration or definition, or None."""
    for declarator in _declarators(node):
        function = _function_declarator(declarator)
        if function is not None:
            return function
    return None


def _is_macro_declaration(function: Node, source: bytes) -> bool:
    """Whether a function declarator is a call-like macro invocation such as ACMD(do_look)."""
    name = function.child_by_field_name("declarator")
    return name is not None and name.type in ("identifier", "field_identifier") and (
        MACRO_NAME.match(_text(name, source)) is not None
    )


def _name_node(declarator: Optional[Node]) -> Optional[Node]:
    """The node naming what a declarator declares."""
    while declarator is not None and declarator.type not in NAME_NODES:
        inner = _inner_declarator(declarator)
        if inner is None:
            inner = next((child for child in declarator.named_children if child.type in NAME_NODES), None)
        declarator = inner
    return declarator


def _declared_name(node: Node, source: bytes) -> str:
    """The name node declares, for messages; an unnamed class or enum is "anonymous"."""
    if node.type in ("class_specifier", "struct_specifier", "enum_specifier", "enumerator"):
        name = node.child_by_field_name("name")
        return "anonymous" if name is None else _text(name, source)
    declarators = _declarators(node)
    name = _name_node(declarators[0]) if declarators else None
    return "anonymous" if name is None else _text(name, source)


def _unqualified_name(node: Node, source: bytes) -> str:
    """The declared name without its class or namespace qualifier."""
    return _declared_name(node, source).rsplit("::", 1)[-1]


def _is_data_member(node: Node, source_file: SourceFile) -> bool:
    """Whether node declares a data member of a class or struct, rather than a method or nested type."""
    if node.type != "field_declaration" or _scope(node) != CLASS_SCOPE:
        return False
    declarators = _declarators(node)
    return bool(declarators) and all(_function_declarator(declarator) is None for declarator in declarators)


def _has_body_with(node: Node, body_type: str) -> bool:
    """Whether node has a body child of body_type."""
    body = node.child_by_field_name("body")
    return body is not None and body.type == body_type


def _is_class_with_body(node: Node, source_file: SourceFile) -> bool:
    """Whether node defines a class or struct with a body."""
    return node.type in ("class_specifier", "struct_specifier") and _has_body_with(node, CLASS_SCOPE)


def _is_header_enum(node: Node, source_file: SourceFile) -> bool:
    """Whether node defines an enum with a body in a header."""
    return source_file.is_header and node.type == "enum_specifier" and _has_body_with(node, "enumerator_list")


def _is_header_enumerator(node: Node, source_file: SourceFile) -> bool:
    """Whether node is an enumerator of an enum defined in a header."""
    return source_file.is_header and node.type == "enumerator"


def _is_exempt_function(node: Node, function: Node) -> bool:
    """Whether a function is defaulted, deleted or an override (marked override or final), which need no comment of their own."""
    if any(child.type in ("default_method_clause", "delete_method_clause") for child in node.children):
        return True
    return any(child.type == "virtual_specifier" and child.text in OVERRIDE_SPECIFIERS for child in function.children)


def _is_header_function(node: Node, source_file: SourceFile) -> bool:
    """Whether node declares or defines a function at namespace or class scope in a header, needing a contract."""
    if not source_file.is_header or node.type not in ("declaration", "field_declaration", "function_definition"):
        return False
    scope = _scope(node)
    if scope not in NAMESPACE_SCOPES and scope != CLASS_SCOPE:
        return False
    function = _declared_function(node)
    if function is None or _is_macro_declaration(function, source_file.source):
        return False
    return not _is_exempt_function(node, function)


# The rules that require a comment, in report order for findings on the same line.
REQUIRED_COMMENT_RULES: Tuple[DeclarationRule, ...] = (
    DeclarationRule(
        "class-comment", Severity.BLOCKING,
        "'{name}' has no comment: say what the class or struct is for",
        _is_class_with_body,
    ),
    DeclarationRule(
        "member-comment", Severity.BLOCKING,
        "member '{name}' has no comment: say what it holds or what it is for",
        _is_data_member, group_covers=True,
    ),
    DeclarationRule(
        "header-function-comment", Severity.BLOCKING,
        "'{name}' is declared in a header with no comment: state its contract above the declaration",
        _is_header_function,
    ),
    DeclarationRule(
        "enum-comment", Severity.BLOCKING,
        "enum '{name}' has no comment: say what it represents",
        _is_header_enum,
    ),
    DeclarationRule(
        "enumerator-comment", Severity.BLOCKING,
        "enumerator '{name}' has no comment: say what it means",
        _is_header_enumerator,
    ),
)

# A comment that only repeats the name of the declaration it documents.
NAME_ECHO_RULE = DeclarationRule(
    "name-echo", Severity.ADVISORY,
    "the comment on '{name}' only repeats its name: say what it holds, why it exists or what it promises",
)

# A contract written on a .cpp definition that its header declaration lacks.
CONTRACT_ON_DEFINITION_RULE = DeclarationRule(
    "contract-on-definition", Severity.ADVISORY,
    "'{name}' has its comment on the .cpp definition only: move the contract to the header declaration",
)

# What is reported when tree-sitter cannot be imported.
TREE_SITTER_MISSING_RULE = DeclarationRule(
    "tree-sitter-missing", Severity.ADVISORY,
    "the declaration and comment checks did not run because tree-sitter is not installed; " + SETUP_HINT,
)

# The parser, created on first use; None until then.
_parser: Optional[Parser] = None


def _cpp_parser() -> Parser:
    """The shared C++ parser."""
    global _parser
    if _parser is None:
        _parser = tree_sitter.Parser(tree_sitter.Language(tree_sitter_cpp.language()))
    return _parser


def _all_nodes(root: Node) -> List[Node]:
    """Every node of a tree in document order, unnamed tokens included."""
    nodes: List[Node] = []
    pending = [root]
    while pending:
        node = pending.pop()
        nodes.append(node)
        pending.extend(reversed(node.children))
    return nodes


def _overlaps_error(node: Node, source_file: SourceFile) -> bool:
    """Whether node lies inside or overlaps a region tree-sitter could not parse."""
    for error_start, error_end in source_file.error_ranges:
        if error_start == error_end:
            if node.start_byte <= error_start <= node.end_byte:
                return True
        elif node.start_byte < error_end and error_start < node.end_byte:
            return True
    return False


def _is_own_line(comment: Node, source_file: SourceFile) -> bool:
    """Whether a comment starts its line, rather than trailing code."""
    row, column = comment.start_point
    return not source_file.lines[row][:column].strip()


def _anchor(node: Node) -> Node:
    """The node whose lines a comment documenting node sits beside: node, or the template or
    declaration it starts on the same line as."""
    while node.parent is not None:
        parent = node.parent
        if parent.type == "template_declaration" or (
            parent.type in TYPE_DECLARATION_WRAPPERS
            and node.type in ("class_specifier", "struct_specifier", "enum_specifier")
            and parent.start_point[0] == node.start_point[0]
        ):
            node = parent
            continue
        break
    return node


def _comment_block_above(node: Node, source_file: SourceFile) -> List[Node]:
    """The contiguous own-line comments ending directly above node, top first; empty when there are none."""
    block: List[Node] = []
    row = _anchor(node).start_point[0] - 1
    while row >= 0:
        comment = next(
            (candidate for candidate in source_file.comments_ending.get(row, []) if _is_own_line(candidate, source_file)),
            None,
        )
        if comment is None:
            break
        block.insert(0, comment)
        row = comment.start_point[0] - 1
    return block


def _trailing_comment(node: Node, source_file: SourceFile) -> Optional[Node]:
    """The comment that starts on node's last line after it, or None."""
    anchor = _anchor(node)
    for comment in source_file.comments_starting.get(anchor.end_point[0], []):
        if comment.start_byte >= anchor.end_byte:
            return comment
    return None


def _has_words(comment_text: str) -> bool:
    """Whether a comment says anything, unlike a //==== separator line."""
    return COMMENT_WORD.search(comment_text.lower()) is not None


def _comment_text_above(node: Node, source_file: SourceFile) -> Optional[str]:
    """The text of the comment block directly above node, or None when there is none or it has no words."""
    block_text = "\n".join(_text(comment, source_file.source) for comment in _comment_block_above(node, source_file))
    return block_text if _has_words(block_text) else None


def _own_comment_text(node: Node, source_file: SourceFile) -> Optional[str]:
    """The text of the comment documenting node directly, above or trailing; None when it has none.

    A comment without words, such as a separator line, documents nothing and counts as none.
    """
    above = _comment_text_above(node, source_file)
    if above is not None:
        return above
    trailing = _trailing_comment(node, source_file)
    if trailing is None:
        return None
    trailing_text = _text(trailing, source_file.source)
    return trailing_text if _has_words(trailing_text) else None


def _name_words(name: str) -> List[str]:
    """The lower-case snake_case and PascalCase words of a name."""
    words: List[str] = []
    for part in name.rsplit("::", 1)[-1].split("_"):
        words.extend(piece.lower() for piece in CASE_BOUNDARY.split(part) if piece)
    return words


def _spells_by_prefixes(name: str, words: List[str]) -> bool:
    """Whether name is a non-empty prefix of each word in turn, run together, as charset is of "character set"."""
    if not words:
        return not name
    word = words[0]
    for length in range(min(len(word), len(name)), 0, -1):
        if word[:length] == name[:length] and _spells_by_prefixes(name[length:], words[1:]):
            return True
    return False


def is_name_echo(comment_text: str, name: str) -> bool:
    """Whether a comment's meaningful words only repeat the declared name, as "Character set." does for charset."""
    words = [word for word in COMMENT_WORD.findall(comment_text.lower()) if word not in STOP_WORDS]
    if not words:
        return False
    name_words = _name_words(name)
    if not name_words:
        return False
    if all(word in name_words for word in words):
        return True
    return _spells_by_prefixes("".join(name_words), words)


def _data_member_groups(nodes: List[Node], source_file: SourceFile) -> Dict[Tuple[int, int], Node]:
    """Each data member's key to the first member of its group: consecutive members with no blank
    line or other declaration between them."""
    leaders: Dict[Tuple[int, int], Node] = {}
    for container in nodes:
        if container.type != CLASS_SCOPE and container.type not in SCOPE_WRAPPERS:
            continue
        leader: Optional[Node] = None
        previous: Optional[Node] = None
        for child in container.named_children:
            if child.type == "comment":
                continue
            if not _is_data_member(child, source_file):
                leader = None
                previous = None
                continue
            touching = previous is not None and all(
                source_file.lines[row].strip() for row in range(previous.end_point[0] + 1, child.start_point[0])
            )
            if not touching or leader is None:
                leader = child
            leaders[_key(child)] = leader
            previous = child
    return leaders


def _parse(path: str, source: bytes) -> Tuple[SourceFile, List[Node]]:
    """source parsed, with its shared lookups, and every node of its tree in document order."""
    tree = _cpp_parser().parse(source)
    source_file = SourceFile(
        path=path,
        source=source,
        lines=source.split(b"\n"),
        is_header=path.endswith(HEADER_SUFFIXES),
    )
    nodes = _all_nodes(tree.root_node)
    for node in nodes:
        if node.type == "comment":
            source_file.comments_ending.setdefault(node.end_point[0], []).append(node)
            source_file.comments_starting.setdefault(node.start_point[0], []).append(node)
        if node.is_error or node.is_missing:
            source_file.error_ranges.append(_key(node))
    source_file.group_leaders = _data_member_groups(nodes, source_file)
    return source_file, nodes


def _finding(source_file: SourceFile, node: Node, rule: DeclarationRule, name: str) -> Finding:
    """A finding of rule on the line node starts on."""
    return Finding(
        path=source_file.path,
        line=node.start_point[0] + 1,
        rule=rule.rule,
        message=rule.message.format(name=name),
        guide_section=guide_section(COMMENTS_SECTION),
        severity=rule.severity,
    )


def _node_findings(node: Node, source_file: SourceFile) -> List[Finding]:
    """The required-comment and name-echo findings on one declaration node."""
    findings: List[Finding] = []
    for rule in REQUIRED_COMMENT_RULES:
        if rule.selects is None or not rule.selects(node, source_file):
            continue
        name = _declared_name(node, source_file.source)
        comment_text = _own_comment_text(node, source_file)
        if comment_text is not None:
            if is_name_echo(comment_text, name):
                findings.append(_finding(source_file, node, NAME_ECHO_RULE, name))
            continue
        if rule.group_covers:
            leader = source_file.group_leaders.get(_key(node))
            if leader is not None and _comment_text_above(leader, source_file) is not None:
                continue
        findings.append(_finding(source_file, node, rule, name))
    return findings


def _undocumented_header_functions(header_source: bytes) -> Tuple[Set[str], Set[str]]:
    """The unqualified names of the header's function declarations: those with a comment, and those without."""
    header, nodes = _parse("paired.h", header_source)
    documented: Set[str] = set()
    undocumented: Set[str] = set()
    for node in nodes:
        if _overlaps_error(node, header) or not _is_header_function(node, header):
            continue
        name = _unqualified_name(node, header.source)
        if _own_comment_text(node, header) is None:
            undocumented.add(name)
        else:
            documented.add(name)
    return documented, undocumented


def _contract_findings(nodes: List[Node], source_file: SourceFile, changed: Set[int], header_source: bytes) -> List[Finding]:
    """The changed .cpp definitions that carry a comment their header declaration lacks."""
    documented, undocumented = _undocumented_header_functions(header_source)
    findings: List[Finding] = []
    for node in nodes:
        if node.type != "function_definition" or node.start_point[0] + 1 not in changed:
            continue
        if _overlaps_error(node, source_file):
            continue
        function = _declared_function(node)
        if function is None or _is_macro_declaration(function, source_file.source):
            continue
        name = _unqualified_name(node, source_file.source)
        if name in undocumented and name not in documented and _comment_text_above(node, source_file) is not None:
            findings.append(_finding(source_file, node, CONTRACT_ON_DEFINITION_RULE, _declared_name(node, source_file.source)))
    return findings


def declaration_findings(path: str, source: bytes, changed: Set[int], paired_header_source: Optional[bytes]) -> List[Finding]:
    """The declaration and comment findings on the changed lines of one file.

    path is repository-relative, source is the whole file and changed holds the 1-based line
    numbers to report. paired_header_source is the header declaring a .cpp file's functions, or
    None when it has none; contract-on-definition needs it. Findings come in document order.
    Without tree-sitter the result is one advisory finding on the first changed line.
    """
    if not changed:
        return []
    if not TREE_SITTER_AVAILABLE:
        rule = TREE_SITTER_MISSING_RULE
        return [
            Finding(
                path=path,
                line=min(changed),
                rule=rule.rule,
                message=rule.message,
                guide_section=guide_section(COMMENTS_SECTION),
                severity=rule.severity,
            )
        ]
    source_file, nodes = _parse(path, source)
    findings: List[Finding] = []
    for node in nodes:
        if not node.is_named or node.start_point[0] + 1 not in changed or _overlaps_error(node, source_file):
            continue
        findings.extend(_node_findings(node, source_file))
    if paired_header_source is not None and not source_file.is_header:
        findings.extend(_contract_findings(nodes, source_file, changed, paired_header_source))
        findings.sort(key=lambda finding: finding.line)
    return findings
