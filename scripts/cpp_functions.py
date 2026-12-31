"""Finds C++ function definitions and reduces their bodies to comparable token sequences.

This is a tokenizer with scope tracking, not a compiler front end: it needs no headers, include
paths or installed library. Macros are read as written.
"""

import re
from collections.abc import Iterator, Sequence
from dataclasses import dataclass

# One C++ token, comment or preprocessor line. A '#' outside a directive always starts one.
TOKEN_PATTERN = re.compile(
    r"""
      (?P<space>\s+|\\\r?\n)
    | (?P<comment>//(?:\\\r?\n|[^\n])*|/\*.*?\*/)
    | (?P<directive>\#(?:\\\r?\n|/\*.*?\*/|//[^\n]*|[^\n])*)
    | (?P<raw>(?:u8|[uUL])?R"(?P<fence>[^\s()\\"]{0,16})\(.*?\)(?P=fence)")
    | (?P<literal>(?:u8|[uUL])?(?:"(?:\\.|[^"\\\n])*"|'(?:\\.|[^'\\\n])+'))
    | (?P<number>\.?\d(?:[eEpP][+-]|'?[\w.])*)
    | (?P<word>[A-Za-z_]\w*)
    | (?P<symbol>->\*?|::|\+\+|--|&&|\|\||<<=?|[-+*/%&|^=!<>]=|\.\.\.|.)
    """,
    re.VERBOSE | re.DOTALL)

# The conditional a preprocessor line opens, continues or closes, with its condition.
CONDITIONAL_PATTERN = re.compile(r"#\s*(if|ifdef|ifndef|elif|else|endif)\b\s*(\S*)")

# A name, as opposed to a literal or a symbol. Keywords match too.
WORD_PATTERN = re.compile(r"[A-Za-z_]\w*")

# A macro that defines a command or special procedure, such as ACMD(do_say).
MACRO_PATTERN = re.compile(r"[A-Z][A-Z0-9_]+")

# Each opening bracket and the one that closes it.
CLOSERS = {"(": ")", "[": "]", "{": "}"}

# Type words that form a declaration's type without naming a class.
BUILTIN_TYPES = frozenset({
    "auto", "bool", "char", "char16_t", "char32_t", "double", "float", "int", "long", "short",
    "signed", "unsigned", "void", "wchar_t"})

# Words that may come before a declaration's type.
SPECIFIERS = frozenset({
    "class", "const", "constexpr", "enum", "extern", "inline", "mutable", "register", "static",
    "struct", "thread_local", "typename", "union", "volatile"})

# Words that start a statement or expression, so they are neither a type nor a declared name.
STATEMENT_WORDS = frozenset({
    "alignas", "break", "case", "catch", "const_cast", "continue", "decltype", "default", "delete",
    "do", "dynamic_cast", "else", "false", "for", "friend", "goto", "if", "namespace", "new",
    "noexcept", "nullptr", "operator", "private", "protected", "public", "reinterpret_cast",
    "return", "sizeof", "static_assert", "static_cast", "switch", "template", "this", "throw",
    "true", "try", "typedef", "using", "while"})

# Words whose parentheses are not a function's parameter list.
NOT_FUNCTION_NAMES = (STATEMENT_WORDS | BUILTIN_TYPES | SPECIFIERS
                      | {"__attribute__", "__declspec", "typeid"})

# Statements whose parentheses may declare a name.
DECLARING_STATEMENTS = frozenset({"catch", "for", "if", "switch", "while"})

# Tokens after which a new statement, and so a declaration, can start.
STATEMENT_ENDS = frozenset({"{", "}", ";"})


@dataclass(frozen=True)
class Token:
    """One token and where it was written."""

    # Spelling exactly as in the source.
    text: str
    # Line it starts on, counted from 1.
    line: int


@dataclass(frozen=True)
class Function:
    """One function definition found in a source file."""

    # Name with any enclosing or written class, without namespaces declared around it.
    name: str
    # Line the name is on, counted from 1.
    line: int
    # Constructor initializers and body, with parameters and locals renamed in order of use.
    body: tuple[str, ...]
    # Tokens between and including the body's braces, without constructor initializers.
    size: int


# The preprocessor branch a token is in: a (conditional number, branch number) pair per #if.
Branches = tuple[tuple[int, int], ...]


def is_name(text: str) -> bool:
    """Return whether text can name a variable, function or class."""
    if not WORD_PATTERN.fullmatch(text):
        return False

    return text not in NOT_FUNCTION_NAMES


def read_tokens(source: str) -> tuple[list[tuple[Token, Branches]], list[int]]:
    """Return each token with its preprocessor branches, and each conditional's branch count.

    The branch written under "#if 0" is numbered -1 and not counted.
    """
    tokens = []
    counts = []
    branches: Branches = ()
    line = 1
    for match in TOKEN_PATTERN.finditer(source):
        text = match.group()
        kind = match.lastgroup
        if kind == "directive":
            branches = enter_directive(text, branches, counts)
        elif kind not in ("space", "comment"):
            token = Token(text, line)
            tokens.append((token, branches))

        line += text.count("\n")

    return tokens, counts


def enter_directive(text: str, branches: Branches, in_out_counts: list[int]) -> Branches:
    """Return the branches in force after a preprocessor line, and count any it opens."""
    match = CONDITIONAL_PATTERN.match(text)
    if not match:
        return branches

    keyword, condition = match.groups()
    if keyword in ("if", "ifdef", "ifndef"):
        number = len(in_out_counts)
        if keyword == "if" and condition == "0":
            in_out_counts.append(0)
            return branches + ((number, -1),)

        in_out_counts.append(1)
        return branches + ((number, 0),)

    if not branches:
        return branches

    if keyword == "endif":
        return branches[:-1]

    number, _ = branches[-1]
    following = in_out_counts[number]
    in_out_counts[number] += 1
    return branches[:-1] + ((number, following),)


def preprocessor_views(source: str) -> Iterator[list[Token]]:
    """Yield source's tokens once per alternative, so that braces balance in each #else branch.

    View N takes the Nth branch of every conditional, or the last branch of one with fewer.
    """
    tokens, counts = read_tokens(source)

    def visible(branches: Branches, view: int) -> bool:
        """Return whether view includes the code written in branches."""
        return all(branch >= 0 and branch == min(view, counts[number] - 1)
                   for number, branch in branches)

    # A file without conditionals, or with only "#if 0", still has one view.
    view_count = max([1, *counts])
    for view in range(view_count):
        yield [token for token, branches in tokens if visible(branches, view)]


def closing_index(texts: Sequence[str], start: int) -> int:
    """Return the index of the bracket that closes the one at start, or the end of texts."""
    opener = texts[start]
    closer = CLOSERS[opener]
    depth = 0
    for index in range(start, len(texts)):
        if texts[index] == opener:
            depth += 1
        elif texts[index] == closer:
            depth -= 1
            if not depth:
                return index

    return len(texts)


def closing_angle(texts: Sequence[str], start: int, *,
                  template_header: bool = False) -> int | None:
    """Return the index of the '>' that closes the '<' at start, or None for a comparison.

    A logical operator means a comparison, except in a template_header, where conditions are usual.
    """
    depth = 0
    index = start
    while index < len(texts):
        text = texts[index]
        if text in CLOSERS and text != "{":
            index = closing_index(texts, index)
        elif text == "<":
            depth += 1
        elif text == ">":
            depth -= 1
            if not depth:
                return index
        elif text in ("{", "}", ";", ")"):
            return None
        elif text in ("&&", "||") and not template_header:
            return None

        index += 1

    return None


def split_list(texts: Sequence[str]) -> list[list[str]]:
    """Return the comma-separated items of texts, ignoring commas inside brackets."""
    items = [[]]
    index = 0
    while index < len(texts):
        text = texts[index]
        end = index
        if text in CLOSERS:
            end = closing_index(texts, index)
        elif text == "<":
            end = closing_angle(texts, index) or index
        elif text == ",":
            items.append([])
            index += 1
            continue

        items[-1].extend(texts[index:end + 1])
        index = end + 1

    return items


def parameter_names(texts: Sequence[str]) -> set[str]:
    """Return the names declared by a parameter list, given without its parentheses."""
    names = set()
    parameters = split_list(texts)
    for parameter in parameters:
        if "=" in parameter:
            parameter = parameter[:parameter.index("=")]

        while parameter and parameter[-1] == "]" and "[" in parameter:
            parameter = parameter[:parameter.index("[")]

        pointer = pointer_name(parameter)
        if pointer:
            names.add(pointer)
        elif len(parameter) > 1 and is_name(parameter[-1]) and parameter[-2] != "::":
            # In "const Room" the last word is the type of an unnamed parameter.
            if not SPECIFIERS.issuperset(parameter[:-1]):
                names.add(parameter[-1])

    return names


def pointer_name(texts: Sequence[str]) -> str | None:
    """Return the name declared by a function pointer such as "void (*name)(int)", if any."""
    for index in range(len(texts) - 3):
        if texts[index] == "(" and texts[index + 1] in ("*", "&") and texts[index + 3] == ")":
            if is_name(texts[index + 2]):
                return texts[index + 2]

    return None


def type_end(texts: Sequence[str], start: int) -> int | None:
    """Return the index after the type that starts at start, or None when there is none."""
    index = start
    while index < len(texts) and texts[index] in SPECIFIERS:
        index += 1

    first = index
    while index < len(texts) and texts[index] in BUILTIN_TYPES:
        index += 1

    if index == first:
        if index < len(texts) and texts[index] == "::":
            index += 1

        while index < len(texts) and is_name(texts[index]):
            index += 1
            if index < len(texts) and texts[index] == "<":
                angle = closing_angle(texts, index)
                if angle is None:
                    return None

                index = angle + 1

            if index >= len(texts) or texts[index] != "::":
                break

            index += 1

    if index == first:
        return None

    while index < len(texts) and texts[index] in ("*", "&", "&&", "const", "volatile"):
        index += 1

    return index


def declared_names(texts: Sequence[str], start: int) -> set[str]:
    """Return the variables declared by the statement at start, or none for an expression."""
    index = type_end(texts, start)
    if index is None or index >= len(texts):
        return set()

    if texts[index] == "[" and "auto" in texts[start:index]:
        bindings = texts[index + 1:closing_index(texts, index)]
        return {text for text in bindings if is_name(text)}

    if texts[index] == "(":
        pointer = pointer_name(texts[index:index + 4])
        if pointer:
            return {pointer}

        return set()

    names = set()
    while index + 1 < len(texts) and is_name(texts[index]):
        if texts[index + 1] not in ("=", ";", "(", "{", "[", ",", ":", ")"):
            break

        names.add(texts[index])
        index = next_declarator(texts, index + 1)

    return names


def next_declarator(texts: Sequence[str], start: int) -> int:
    """Return the index of the next name in a declaration such as "int a = 1, *b", or the end."""
    index = start
    while index < len(texts):
        text = texts[index]
        if text in CLOSERS:
            index = closing_index(texts, index)
        elif text == ",":
            index += 1
            while index < len(texts) and texts[index] in ("*", "&"):
                index += 1

            return index
        elif text in (";", ")", "}", ":"):
            return len(texts)

        index += 1

    return index


def local_names(body: Sequence[str]) -> set[str]:
    """Return the variables, bindings and lambda parameters declared anywhere in body."""
    names = set()
    for index in range(1, len(body)):
        previous = body[index - 1]
        opens_statement = previous == "(" and body[index - 2] in DECLARING_STATEMENTS
        if previous in STATEMENT_ENDS or opens_statement:
            names |= declared_names(body, index)

        # A '[' after an operand is a subscript; anywhere else it starts a lambda.
        after_operand = previous in (")", "]") or is_name(previous) or previous == "this"
        if body[index] == "[" and not after_operand:
            captured = closing_index(body, index)
            if captured + 1 < len(body) and body[captured + 1] == "(":
                end = closing_index(body, captured + 1)
                names |= parameter_names(body[captured + 2:end])

    return names


def normalize(body: Sequence[str], parameters: set[str]) -> tuple[str, ...]:
    """Return body with each parameter and local replaced by its number in order of first use."""
    names = parameters | local_names(body)
    numbers = {}
    normalized = []
    previous = ""
    for text in body:
        replaced = text
        # After these the word names a member, even if a local has the same name.
        if text in names and previous not in (".", "->", "::"):
            number = numbers.setdefault(text, len(numbers))
            replaced = f"${number}"

        normalized.append(replaced)
        previous = text

    return tuple(normalized)


def without_prefix(head: Sequence[str]) -> int:
    """Return how many tokens of head are template parameter lists and leading attributes."""
    index = 0
    while index < len(head):
        if head[index] == "template" and head[index + 1:index + 2] == ["<"]:
            angle = closing_angle(head, index + 1, template_header=True)
            if angle is None:
                return index

            index = angle + 1
        elif head[index] == "[":
            index = closing_index(head, index) + 1
        else:
            return index

    return index


def parameter_list_start(head: Sequence[str]) -> int | None:
    """Return the index of the '(' that opens a function's parameters, or None without one."""
    index = without_prefix(head)
    if "operator" in head:
        start = head.index("operator") + 1
        if head[start:start + 2] == ["(", ")"]:
            start += 2

        if "(" not in head[start:]:
            return None

        return head.index("(", start)

    while index < len(head):
        text = head[index]
        if text == "=":
            return None

        if text == "(":
            named = index > 0 and (is_name(head[index - 1]) or head[index - 1] == ">")
            if named:
                return index

            index = closing_index(head, index)
        elif text == "<":
            index = closing_angle(head, index) or index

        index += 1

    return None


def starts_body(head: Sequence[str], parameters_end: int) -> bool:
    """Return whether the '{' after head opens a body, not a constructor's member initializer."""
    rest = head[parameters_end + 1:]
    if ":" not in rest:
        return True

    return rest[-1] in (")", "}", "...")


def function_name(head: Sequence[str], parameters_start: int) -> str:
    """Return the name written before the parameter list, with its class but not its return type."""
    if "operator" in head:
        first = head.index("operator")
        spelled = head[first + 1:parameters_start]
        separator = ""
        if WORD_PATTERN.match(spelled[0]):
            separator = " "

        name = "operator" + separator + "".join(spelled)
    else:
        first = parameters_start - 1
        if head[first] == ">":
            while first > 0 and head[first] != "<":
                first -= 1

            first -= 1

        name = head[first]
        if first > 0 and head[first - 1] == "~":
            first -= 1
            name = "~" + name

    while first > 1 and head[first - 1] == "::" and is_name(head[first - 2]):
        first -= 2
        name = f"{head[first]}::{name}"

    return name


def scope_name(head: Sequence[str]) -> str | None:
    """Return the class a '{' after head opens, "" for a namespace, or None for neither."""
    declaration = head[without_prefix(head):]
    if "namespace" in declaration or declaration[:1] == ["extern"] and len(declaration) == 2:
        return ""

    if "enum" in declaration or "=" in declaration:
        return None

    if not {"class", "struct", "union"}.intersection(declaration):
        return None

    if ":" in declaration:
        declaration = declaration[:declaration.index(":")]

    names = [text for text in declaration if is_name(text) and text != "final"]
    if not names:
        return ""

    return names[-1]


def create_function(head: Sequence[Token], parameters_start: int, body: Sequence[str],
                    classes: Sequence[str]) -> Function:
    """Return the function declared by head, whose parameter list opens at parameters_start."""
    texts = [token.text for token in head]
    parameters_end = closing_index(texts, parameters_start)
    parameters = texts[parameters_start + 1:parameters_end]
    name = function_name(texts, parameters_start)
    if len(parameters) == 1 and MACRO_PATTERN.fullmatch(name) and is_name(parameters[0]):
        name = parameters[0]

    enclosing = [text for text in classes if text]
    qualified = "::".join([*enclosing, name])
    # A constructor's initializers do part of its work, so they are compared with the body.
    rest = texts[parameters_end + 1:]
    initializers = []
    if ":" in rest:
        initializers = rest[rest.index(":"):]

    names = parameter_names(parameters)
    compared = normalize([*initializers, *body], names)
    return Function(qualified, head[parameters_start - 1].line, compared, len(body))


def view_functions(tokens: Sequence[Token]) -> Iterator[Function]:
    """Yield the functions defined at namespace or class scope in one preprocessor view.

    Raise ValueError when the braces do not balance, since later functions would be lost.
    """
    texts = [token.text for token in tokens]
    classes = []
    head_start = 0
    index = 0
    while index < len(texts):
        text = texts[index]
        if text in ("(", "["):
            index = closing_index(texts, index)
        elif text == ";" or text == ":" and texts[index - 1] in ("public", "private", "protected"):
            head_start = index + 1
        elif text == "}":
            head_start = index + 1
            if not classes:
                raise ValueError(f"Unmatched '}}' on line {tokens[index].line}")

            classes.pop()
        elif text == "{":
            head = texts[head_start:index]
            parameters_start = parameter_list_start(head)
            end = closing_index(texts, index)
            if end == len(texts):
                raise ValueError(f"Unclosed '{{' on line {tokens[index].line}")

            if parameters_start is not None:
                parameters_end = closing_index(head, parameters_start)
                if starts_body(head, parameters_end):
                    yield create_function(tokens[head_start:index], parameters_start,
                                          texts[index:end + 1], classes)
                    head_start = end + 1

                index = end
            else:
                name = scope_name(head)
                if name is None:
                    index = end
                else:
                    classes.append(name)
                    head_start = index + 1

        index += 1


def find_functions(source: str) -> list[Function]:
    """Return every function defined in source, in file order and across #if branches."""
    functions = set()
    views = preprocessor_views(source)
    for tokens in views:
        found = view_functions(tokens)
        functions.update(found)

    return sorted(functions, key=lambda function: (function.line, function.name))
