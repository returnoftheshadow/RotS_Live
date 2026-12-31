"""Reads the functions that other files can see out of 32-bit x86 ELF object files."""

import struct
from bisect import bisect_left
from collections import defaultdict
from dataclasses import dataclass, field
from pathlib import Path

# Identification bytes of a 32-bit little-endian ELF file.
ELF_MAGIC = b"\x7fELF\x01\x01"

# Machine number of 32-bit x86, the only one whose relocations are read here.
MACHINE_386 = 3

# Offset in the file header of the section table's position.
SECTION_TABLE_FIELD = 32

# Offset in the file header of the table's entry size, entry count and name section.
SECTION_COUNT_FIELD = 46

# Layout of a section header.
SECTION_LAYOUT = struct.Struct("<10I")

# Layout of a symbol: name, value, size, binding with type, visibility and section.
SYMBOL_LAYOUT = struct.Struct("<IIIBBH")

# Layout of a relocation: its place, then its symbol and type in one number.
RELOCATION_LAYOUT = struct.Struct("<II")

# Section type of a symbol table.
SYMBOL_TABLE = 2

# Section type of a relocation table.
RELOCATIONS = 9

# Symbol binding of an ordinary function, which only one object file may define.
GLOBAL_BINDING = 1

# Symbol binding of an inline function, which other object files may also define.
WEAK_BINDING = 2

# Symbol type of any function.
FUNCTION_TYPE = 2

# Section numbers from here up have special meanings, such as "undefined" and "absolute".
RESERVED_SECTIONS = 0xFF00

# Bytes a relocation overwrites when the program is linked.
RELOCATED_BYTES = 4


@dataclass(frozen=True)
class CompiledFunction:
    """The compiled body of one function in one object file."""

    # Machine code, with every address the linker fills in set to zero.
    code: bytes
    # Mangled names the code refers to, in order. A literal or local label has an empty name.
    references: tuple[str, ...]
    # Name of the section holding the function.
    section: str
    # Where the function starts in that section, in bytes.
    offset: int
    # Whether other files may define it too, as for an inline or template function. Two bodies are
    # equal whichever way each was declared.
    inline: bool = field(compare=False)


@dataclass(frozen=True)
class Section:
    """One section of an object file."""

    # Name, such as ".text._Z3addii".
    name: str
    # Section type number.
    kind: int
    # Contents, or nothing for a section that takes no file space.
    data: bytes
    # Related section: a symbol table's names, or a relocation table's symbols.
    link: int
    # Section that a relocation table applies to.
    target: int


def read_name(names: bytes, offset: int) -> str:
    """Return the zero-terminated name at offset in a string table."""
    end = names.index(b"\0", offset)
    return names[offset:end].decode("ascii", errors="replace")


def read_sections(path: Path) -> list[Section]:
    """Return the sections of path in order. Raise ValueError unless it is a 32-bit x86 object."""
    content = path.read_bytes()
    machine = int.from_bytes(content[18:20], "little")
    if not content.startswith(ELF_MAGIC) or machine != MACHINE_386:
        raise ValueError(f"Not a 32-bit x86 object file: {path}")

    table, = struct.unpack_from("<I", content, SECTION_TABLE_FIELD)
    size, count, names_index = struct.unpack_from("<HHH", content, SECTION_COUNT_FIELD)
    if size != SECTION_LAYOUT.size or not 0 < count < RESERVED_SECTIONS:
        raise ValueError(f"Unsupported section table: {path}")

    headers = [SECTION_LAYOUT.unpack_from(content, table + number * size)
               for number in range(count)]
    names_start = headers[names_index][4]
    names = content[names_start:names_start + headers[names_index][5]]
    sections = []
    for name, kind, _, _, start, length, link, target, _, _ in headers:
        text = read_name(names, name)
        section = Section(text, kind, content[start:start + length], link, target)
        sections.append(section)

    return sections


def read_functions(path: Path) -> dict[str, CompiledFunction]:
    """Return path's functions by mangled name, without those private to its source file.

    Raise ValueError unless path is a 32-bit x86 object file.
    """
    sections = read_sections(path)
    symbols = []
    relocations = defaultdict(list)
    for section in sections:
        if section.kind == SYMBOL_TABLE:
            names = sections[section.link].data
            entries = SYMBOL_LAYOUT.iter_unpack(section.data)
            for name, value, size, info, _, owner in entries:
                text = read_name(names, name)
                symbols.append((text, value, size, info, owner))
        elif section.kind == RELOCATIONS:
            entries = RELOCATION_LAYOUT.iter_unpack(section.data)
            relocations[section.target].extend(entries)

    for entries in relocations.values():
        entries.sort()

    functions = {}
    for name, value, size, info, owner in symbols:
        binding = info >> 4
        if binding not in (GLOBAL_BINDING, WEAK_BINDING) or info & 15 != FUNCTION_TYPE:
            continue

        if not 0 < owner < RESERVED_SECTIONS:
            continue

        code = bytearray(sections[owner].data[value:value + size])
        references = []
        # Ordinary functions share one section, so go straight to this one's relocations.
        entries = relocations[owner]
        first = bisect_left(entries, (value, 0))
        last = bisect_left(entries, (value + size, 0))
        for place, detail in entries[first:last]:
            start = place - value
            code[start:start + RELOCATED_BYTES] = bytes(RELOCATED_BYTES)
            # The low byte is the relocation's type and the rest its symbol number.
            references.append(symbols[detail >> 8][0])

        functions[name] = CompiledFunction(bytes(code), tuple(references), sections[owner].name,
                                           value, binding == WEAK_BINDING)

    return functions
