"""Line-by-line pattern checks: short names, banned C calls and macros, POSIX headers, and comment wording.

Each rule reads one view of a line: its code with comments removed and literal contents blanked,
the code of a preprocessor directive, or its comment text. The views are built in one pass over
the whole file, so block comments and raw strings that span lines are classified correctly; only
changed lines are then checked. A signed `Note(<name>):` comment block is exempt from every rule.
"""

from __future__ import annotations

import fnmatch
import re
from dataclasses import dataclass
from typing import Callable, List, Optional, Set, Tuple

from scripts.lint.findings import Finding, Severity, guide_section

# Files that own platform code today and may include POSIX headers; fnmatch patterns over
# repository-relative paths.
POSIX_EXEMPT_FILES: Tuple[str, ...] = ("src/comm.cpp", "src/signals.cpp", "src/account_management*")

# The scope of a rule that reads code outside preprocessor directives.
CODE_SCOPE = "code"

# The scope of a rule that reads the code of preprocessor directives.
PREPROCESSOR_SCOPE = "preprocessor"

# The scope of a rule that reads comment text.
COMMENT_SCOPE = "comment"

# The suffixes of header files, for the header-only rules.
HEADER_SUFFIXES = (".h", ".hpp")

# A signed annotation; it and the comment lines directly after it are exempt from every rule.
SIGNED_NOTE = re.compile(r"\bNote\(\s*[^()\s][^()]*\):", re.IGNORECASE)

# The text before a quote that makes it part of a raw string's opening: R with an optional
# encoding prefix.
RAW_STRING_PREFIX = re.compile(r"(?:^|[^\w])(?:u8|u|U|L)?R$")

# A raw string's opening from its quote: the delimiter, in group 1, then "(".
RAW_STRING_DELIMITER = re.compile(r'"([^()\\\s]{0,16})\(')

# The text before an apostrophe that makes it a digit separator, as in 1'000.
DIGIT_SEPARATOR_PREFIX = re.compile(r"(?:^|[^\w])\d[\w']*$")

# Words that can stand where the short-name pattern expects a type but start no declaration.
NOT_A_TYPE = frozenset(
    (
        "return", "delete", "goto", "case", "throw", "new", "sizeof", "alignof", "decltype",
        "co_return", "co_yield", "co_await", "else", "do", "using", "namespace", "typedef",
        "class", "struct", "union", "enum", "typename", "template", "operator", "public",
        "private", "protected", "and", "or", "not",
    )
)

# A declaration of a one- or two-character name: a type, then the name, then what may follow a
# declarator. The pointer or reference sits against the type or the name, never spaced on both
# sides, so `width * dx` and `ready && ok` are not read as declarations. A name followed by `::`
# is a qualifier, as in `const fs::path`, not a declared name.
SHORT_NAME_DECLARATION = re.compile(
    r"\b(?P<type>[A-Za-z_]\w*(?:\s*<[\w:,\s*<>]*>)?)"
    r"(?:[*&]+\s+|\s+[*&]+|\s+)"
    r"(?P<name>[A-Za-z_]\w?)\b\s*(?:[=;,)\[{]|:(?!:)|$)"
)

# A call to a C library function the guide replaces, outside member access.
BANNED_CALL = re.compile(r"(?<![.>\w])(?P<name>sprintf|strcpy|strcat|malloc|calloc|realloc|free|system)\s*\(")

# A call to atoi, which the guide's parsing section replaces.
ATOI_CALL = re.compile(r"(?<![.>\w])(?P<name>atoi)\s*\(")

# The NULL macro.
NULL_MACRO = re.compile(r"\bNULL\b")

# The legacy allocation macros.
CREATE_MACRO = re.compile(r"\b(?P<name>CREATE|RECREATE)\s*\(")

# A parenthesised built-in or project type followed by an operand: a C-style cast. A blanked
# string or character literal is an operand too, as in (char)'\0'.
C_CAST = re.compile(
    r"\(\s*(?:const\s+)?(?:unsigned\s+|signed\s+)?"
    r"(?P<name>char|short|int|long|float|double|bool|size_t|u?int(?:8|16|32|64)_t|\w+_data|\w+_type)"
    r"(?:\s*\*+)?\s*\)\s*[\w(&*'\"]"
)

# Words after which a parenthesised type is a cast rather than a parameter list.
CAST_AFTER_KEYWORDS = frozenset(("return", "case", "throw", "co_return", "co_yield", "else", "do"))

# An object-like macro definition with a value. Group name is the macro, value its replacement.
DEFINE_WITH_VALUE = re.compile(r"^\s*#\s*define\s+(?P<name>\w+)(?:\s+(?P<value>.*?))?\s*$")

# One numeric literal, decimal or hexadecimal, with an optional suffix.
NUMERIC_LITERAL = r"(?:0[xX][0-9a-fA-F']+|\d[\d']*(?:\.\d*)?(?:[eE][-+]?\d+)?)[uUlLfF]*"

# A replacement made only of literals and the operators that combine them, such as (1 << 3). String
# and character literals arrive blanked as "" and ''.
LITERAL_VALUE = re.compile(r"^(?:\s|[()+\-*/%<>|&~^]|" + NUMERIC_LITERAL + r'|""|\'\')+$')

# An include-guard test; group name is the guarded macro.
IFNDEF_DIRECTIVE = re.compile(r"^\s*#\s*ifndef\s+(?P<name>\w+)\s*$")

# An include of a POSIX-only system header.
POSIX_HEADER = re.compile(
    r"^\s*#\s*include\s*<(?P<name>unistd\.h|sys/[^>]+|dirent\.h|fcntl\.h|pwd\.h|grp\.h|netinet/[^>]+"
    r"|arpa/[^>]+|netdb\.h|signal\.h|crypt\.h)>"
)

# A const or constexpr declaration whose name is kCamelCase.
KCAMEL_CONSTANT = re.compile(r"\b(?:const|constexpr)\b[^;=(]*?\b(?P<name>k[A-Z]\w*)\s*(?:[=;{\[]|$)")

# A using-directive.
USING_NAMESPACE = re.compile(r"\busing\s+namespace\b")

# The include-once pragma.
PRAGMA_ONCE = re.compile(r"^\s*#\s*pragma\s+once\b")

# Task ids, pull-request numbers and plan or backlog paths in comment text.
TRACKING_HANDLE = re.compile(r"\bTASK-\d+|\bPR #?\d+|\bTask \d+\b|docs/superpowers/|\bbacklog/")

# Wording that narrates a change instead of describing the code. "used to" counts only after a
# subject that is not a form of "be", so "this used to set" matches but "is used to store" and a
# sentence opening "Used to get" do not.
HISTORY_WORDING = re.compile(
    r"\b(?:previously|no longer|the old (?:code|loop|behaviou?r))\b"
    r"|(?<=[A-Za-z] )(?<!\bis )(?<!\bare )(?<!\bwas )(?<!\bwere )(?<!\bbe )(?<!\bbeen )(?<!\bbeing )\bused to\b",
    re.IGNORECASE,
)


@dataclass(frozen=True)
class LineText:
    """One source line split into the views the rules read."""

    # The line's code: comments replaced by a space and literal contents removed.
    code: str
    # The text of every comment on the line, delimiters included.
    comment: str
    # Whether the line belongs to a preprocessor directive, continuation lines included.
    is_directive: bool

    @property
    def is_comment_only(self) -> bool:
        """Whether the line holds a comment and no code."""
        return bool(self.comment) and not self.code.strip()


@dataclass(frozen=True)
class LineContext:
    """What a rule's acceptance test may consult besides its match."""

    # The file's repository-relative path.
    path: str
    # The line being checked.
    text: LineText
    # The code of the closest earlier line that has code, or an empty string.
    previous_code: str


@dataclass(frozen=True)
class LexicalRule:
    """One pattern check and how its matches become findings."""

    # The rule's kebab-case id.
    rule: str
    # Whether the rule's findings block.
    severity: Severity
    # The style-reference section number explaining the rule.
    section: int
    # The pattern searched for; a group called name, when present, fills the message.
    pattern: re.Pattern[str]
    # Which view of the line the pattern reads: CODE_SCOPE, PREPROCESSOR_SCOPE or COMMENT_SCOPE.
    scope: str
    # The finding's message; "{name}" is replaced by the match's name group or matched text.
    message: str
    # Rejects a match that only looks like a violation; None accepts every match.
    accepts: Optional[Callable[[re.Match[str], LineContext], bool]] = None


def is_posix_exempt(path: str) -> bool:
    """Whether the repository-relative path may include POSIX headers."""
    normalized = path.replace("\\", "/")
    return any(fnmatch.fnmatchcase(normalized, pattern) for pattern in POSIX_EXEMPT_FILES)


def _is_header(path: str) -> bool:
    """Whether path names a header file."""
    return path.endswith(HEADER_SUFFIXES)


def _accepts_short_name(match: re.Match[str], context: LineContext) -> bool:
    """Whether a short-name match follows a type rather than a keyword such as return or case."""
    return match.group("type").split("<", 1)[0].strip() not in NOT_A_TYPE


def _accepts_c_cast(match: re.Match[str], context: LineContext) -> bool:
    """Whether a parenthesised type is a cast rather than a parameter list, sizeof or call."""
    before = context.text.code[: match.start()].rstrip()
    if not before:
        return True
    if before[-1] in ")]":
        return False
    word = re.search(r"\w+$", before)
    if word is None:
        return True
    return word.group(0) in CAST_AFTER_KEYWORDS


def _accepts_define_constant(match: re.Match[str], context: LineContext) -> bool:
    """Whether a definition gives a literal value to a name that is not the include guard just tested."""
    value = match.group("value")
    if not value or LITERAL_VALUE.match(value) is None:
        return False
    guard = IFNDEF_DIRECTIVE.match(context.previous_code)
    return guard is None or guard.group("name") != match.group("name")


def _accepts_posix_header(match: re.Match[str], context: LineContext) -> bool:
    """Whether the file is outside the POSIX exemptions."""
    return not is_posix_exempt(context.path)


def _accepts_in_header(match: re.Match[str], context: LineContext) -> bool:
    """Whether the file is a header."""
    return _is_header(context.path)


# Every lexical rule, in report order for findings on the same line.
LEXICAL_RULES: Tuple[LexicalRule, ...] = (
    LexicalRule(
        "short-name", Severity.BLOCKING, 2, SHORT_NAME_DECLARATION, CODE_SCOPE,
        "'{name}' is one or two characters: give the variable or parameter a descriptive name",
        _accepts_short_name,
    ),
    LexicalRule(
        "banned-call", Severity.BLOCKING, 3, BANNED_CALL, CODE_SCOPE,
        "{name}() is banned: use std::string, std::vector, std::filesystem or a bounded call such as snprintf",
    ),
    LexicalRule(
        "banned-call", Severity.BLOCKING, 7, ATOI_CALL, CODE_SCOPE,
        "atoi() is banned: it hides parse errors; use std::from_chars or a checked parse",
    ),
    LexicalRule(
        "null-macro", Severity.BLOCKING, 3, NULL_MACRO, CODE_SCOPE,
        "NULL is a C macro: use nullptr",
    ),
    LexicalRule(
        "create-macro", Severity.BLOCKING, 4, CREATE_MACRO, CODE_SCOPE,
        "{name} allocates raw memory: own the object with a container or smart pointer",
    ),
    LexicalRule(
        "c-cast", Severity.BLOCKING, 3, C_CAST, CODE_SCOPE,
        "C-style cast to {name}: use static_cast, or another named cast",
        _accepts_c_cast,
    ),
    LexicalRule(
        "define-constant", Severity.BLOCKING, 3, DEFINE_WITH_VALUE, PREPROCESSOR_SCOPE,
        "#define {name} is a constant: declare it constexpr instead",
        _accepts_define_constant,
    ),
    LexicalRule(
        "posix-header", Severity.BLOCKING, 3, POSIX_HEADER, PREPROCESSOR_SCOPE,
        "<{name}> is POSIX-only: use the C++ standard library so the code stays portable",
        _accepts_posix_header,
    ),
    LexicalRule(
        "kcamel-constant", Severity.BLOCKING, 2, KCAMEL_CONSTANT, CODE_SCOPE,
        "{name} uses kCamelCase: name constants in UPPER_CASE",
    ),
    LexicalRule(
        "using-namespace-header", Severity.BLOCKING, 8, USING_NAMESPACE, CODE_SCOPE,
        "using namespace in a header leaks into every includer: qualify the names instead",
        _accepts_in_header,
    ),
    LexicalRule(
        "pragma-once", Severity.BLOCKING, 9, PRAGMA_ONCE, PREPROCESSOR_SCOPE,
        "#pragma once is not used here: guard the header with #ifndef/#define",
    ),
    LexicalRule(
        "tracking-handle", Severity.BLOCKING, 11, TRACKING_HANDLE, COMMENT_SCOPE,
        "'{name}' is a tracking handle: comments describe the code, and traceability lives in the issue",
    ),
    LexicalRule(
        "history-wording", Severity.ADVISORY, 11, HISTORY_WORDING, COMMENT_SCOPE,
        "'{name}' narrates history: describe what the code does now",
    ),
)


def _skip_quoted(line: str, start: int, quote: str) -> int:
    """The index just past the literal opened by the quote at start, or the line's length if it never closes."""
    index = start + 1
    while index < len(line):
        character = line[index]
        if character == "\\":
            index += 2
            continue
        if character == quote:
            return index + 1
        index += 1
    return len(line)


def split_lines(lines: List[str]) -> List[LineText]:
    """Each line split into its code, its comment text and whether it is a directive.

    Block comments and raw strings may span lines; a line inside one is all comment or all
    literal. Ordinary string and character literals keep their quotes and lose their contents, so
    no rule matches text inside them.
    """
    texts: List[LineText] = []
    in_block_comment = False
    raw_string_end: Optional[str] = None
    directive_continues = False
    for line in lines:
        code: List[str] = []
        comment: List[str] = []
        index = 0
        while index < len(line):
            if in_block_comment:
                close = line.find("*/", index)
                if close < 0:
                    comment.append(line[index:])
                    break
                comment.append(line[index : close + 2])
                code.append(" ")
                in_block_comment = False
                index = close + 2
                continue
            if raw_string_end is not None:
                close = line.find(raw_string_end, index)
                if close < 0:
                    break
                code.append('"')
                index = close + len(raw_string_end)
                raw_string_end = None
                continue
            if line.startswith("//", index):
                comment.append(line[index:])
                break
            if line.startswith("/*", index):
                comment.append("/*")
                in_block_comment = True
                index += 2
                continue
            character = line[index]
            if character == '"':
                raw_opening = None
                if RAW_STRING_PREFIX.search(line[:index]) is not None:
                    raw_opening = RAW_STRING_DELIMITER.match(line, index)
                if raw_opening is not None:
                    code.append('"')
                    raw_string_end = ")" + raw_opening.group(1) + '"'
                    index = raw_opening.end()
                    continue
                code.append('""')
                index = _skip_quoted(line, index, '"')
                continue
            if character == "'" and DIGIT_SEPARATOR_PREFIX.search(line[:index]) is None:
                code.append("''")
                index = _skip_quoted(line, index, "'")
                continue
            code.append(character)
            index += 1
        code_text = "".join(code)
        is_directive = directive_continues or code_text.lstrip().startswith("#")
        directive_continues = is_directive and line.rstrip().endswith("\\")
        texts.append(LineText(code=code_text, comment="".join(comment), is_directive=is_directive))
    return texts


def _scope_text(text: LineText, scope: str) -> str:
    """The part of the line a rule with scope reads; empty when the line has none."""
    if scope == COMMENT_SCOPE:
        return text.comment
    if scope == PREPROCESSOR_SCOPE:
        return text.code if text.is_directive else ""
    return "" if text.is_directive else text.code


def _exempt_lines(texts: List[LineText]) -> Set[int]:
    """The 1-based numbers of lines in signed Note blocks: the signed line and the comment lines after it."""
    exempt: Set[int] = set()
    in_note_block = False
    for number, text in enumerate(texts, start=1):
        if SIGNED_NOTE.search(text.comment) is not None:
            in_note_block = True
            exempt.add(number)
            continue
        if in_note_block and text.is_comment_only:
            exempt.add(number)
            continue
        in_note_block = False
    return exempt


def lexical_findings(path: str, lines: List[str], changed: Set[int]) -> List[Finding]:
    """The lexical findings on the changed lines of one file.

    path is repository-relative, lines is the whole file and changed holds the 1-based line
    numbers to report. Findings come in line order, then rule-table order.
    """
    if not changed:
        return []
    texts = split_lines(lines)
    exempt = _exempt_lines(texts)
    findings: List[Finding] = []
    previous_code = ""
    for number, text in enumerate(texts, start=1):
        if number in changed and number not in exempt:
            context = LineContext(path=path, text=text, previous_code=previous_code)
            findings.extend(_line_findings(number, context))
        if text.code.strip():
            previous_code = text.code
    return findings


def _line_findings(number: int, context: LineContext) -> List[Finding]:
    """Every rule's findings on one line, one per distinct message."""
    findings: List[Finding] = []
    seen: Set[Tuple[str, str]] = set()
    for rule in LEXICAL_RULES:
        scope_text = _scope_text(context.text, rule.scope)
        if not scope_text:
            continue
        for match in rule.pattern.finditer(scope_text):
            if rule.accepts is not None and not rule.accepts(match, context):
                continue
            name = match.groupdict().get("name") or match.group(0).strip()
            message = rule.message.format(name=name)
            if (rule.rule, message) in seen:
                continue
            seen.add((rule.rule, message))
            findings.append(
                Finding(
                    path=context.path,
                    line=number,
                    rule=rule.rule,
                    message=message,
                    guide_section=guide_section(rule.section),
                    severity=rule.severity,
                )
            )
    return findings

