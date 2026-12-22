"""Fail when two object files define one inline function with different bodies.

The linker keeps whichever copy it meets first, so the program's behaviour would depend on link
order. Run this on a finished 32-bit build tree, inside the environment that built it.
"""

import argparse
import json
import shlex
import subprocess
from collections import defaultdict
from collections.abc import Iterable, Mapping
from pathlib import Path

import elf_objects

# Inline functions known to differ, by mangled name. Each is temporary: the check fails once the
# difference is gone, so that the entry is removed with it.
KNOWN_DIFFERENCES = frozenset({
    # do_squareroot(int, char_data*) in profs.cpp and utility.cpp.
    "_Z13do_squarerootiP9char_data",
})

# Names the compiler adds to reach other symbols or guard the stack. Whether it needs them
# depends on what else the source file defines, not on the function's body.
COMPILER_REFERENCES = ("_GLOBAL_OFFSET_TABLE_", "__stack_chk_fail", "__x86.get_pc_thunk.")

# The compiled copies of one function that share a body, by that body.
Variants = dict[elf_objects.InlineFunction, list[Path]]


def read_objects(build: Path, source: Path) -> dict[Path, str]:
    """Return the build's production objects and the source each came from, relative to source.

    Raise ValueError when there are none or one has not been built.
    """
    database = (build / "compile_commands.json").read_text(encoding="utf-8")
    entries = json.loads(database)
    objects = {}
    for entry in entries:
        directory = Path(entry["directory"])
        file = (directory / entry["file"]).resolve()
        command = shlex.split(entry["command"])
        if not file.is_relative_to(source) or "-DTESTING" in command:
            continue

        relative = file.relative_to(source)
        if "tests" in relative.parts:
            continue

        output = directory / command[command.index("-o") + 1]
        if not output.is_file():
            raise ValueError(f"Not built: {output}")

        objects[output] = relative.as_posix()

    if not objects:
        raise ValueError(f"No production objects in {build}")

    return objects


def find_variants(objects: Iterable[Path]) -> tuple[dict[str, Variants], int]:
    """Return the functions compiled to more than one body, and how many objects share any."""
    variants = defaultdict(lambda: defaultdict(list))
    for path in objects:
        functions = elf_objects.read_inline_functions(path)
        for name, function in functions.items():
            variants[name][function].append(path)

    shared = 0
    different = {}
    for name, bodies in variants.items():
        copies = sum(len(paths) for paths in bodies.values())
        if copies > 1:
            shared += 1

        if len(bodies) > 1:
            different[name] = bodies

    return different, shared


def source_line(path: Path, function: elf_objects.InlineFunction) -> str:
    """Return the file and line that function's code in path was compiled from.

    Raise ValueError when path has no debug information.
    """
    output = subprocess.check_output(
        ["addr2line", "-j", function.section, "-e", path, hex(function.offset)], text=True)
    # A discriminator may follow the line: "file.h:12 (discriminator 1)".
    location = output.split(" (")[0].strip()
    if location.startswith("??") or location.endswith((":0", ":?")):
        raise ValueError(f"No debug information for {function.section} in {path}")

    return location


def own_references(function: elf_objects.InlineFunction) -> tuple[str, ...]:
    """Return the names the function's source refers to, in order."""
    return tuple(name for name in function.references
                 if name and not name.startswith(COMPILER_REFERENCES))


def find_definitions(bodies: Variants) -> dict[str, Path]:
    """Return one object for each distinct definition among bodies, by where it was written.

    One definition can compile to different code, because the compiler reaches a symbol more
    directly in the file that defines it. Bodies are therefore the same definition when they come
    from one source line and refer to the same names in the same order.
    """
    definitions = {}
    for function, paths in bodies.items():
        location = source_line(paths[0], function)
        definitions.setdefault((location, own_references(function)), paths[0])

    if len(definitions) < 2:
        return {}

    return {f"{location} in {path.name}": path for (location, _), path in definitions.items()}


def demangle(name: str) -> str:
    """Return the C++ spelling of a mangled name."""
    output = subprocess.check_output(["c++filt", name], text=True)
    return output.strip()


def report_differences(differences: Mapping[str, Iterable[str]],
                       known: frozenset[str]) -> list[str]:
    """Return a message for each unknown difference and each known one that is gone."""
    messages = []
    unexpected = sorted(differences.keys() - known)
    for name in unexpected:
        places = ", ".join(sorted(differences[name]))
        messages.append(f"{demangle(name)} has different inline bodies: {places}")

    resolved = sorted(known - differences.keys())
    for name in resolved:
        messages.append(f"{demangle(name)} no longer differs. Remove it from KNOWN_DIFFERENCES in "
                        "scripts/inline_functions.py")

    return messages


def main() -> None:
    """Fail on an inline function with two bodies, or a known difference that is gone."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path, help="finished 32-bit CMake build tree")
    arguments = parser.parse_args()
    source = Path(__file__).resolve().parents[1] / "src"
    objects = read_objects(arguments.build, source)
    variants, shared = find_variants(objects)
    differences = {}
    for name, bodies in variants.items():
        definitions = find_definitions(bodies)
        if definitions:
            differences[name] = definitions

    messages = report_differences(differences, KNOWN_DIFFERENCES)
    for message in messages:
        print(message)

    print(f"{len(objects)} objects share {shared} inline functions, "
          f"{len(KNOWN_DIFFERENCES)} known to differ")
    if messages:
        raise SystemExit("Give each inline function one definition in one header, or put helpers "
                         "private to one file in an anonymous namespace.")


if __name__ == "__main__":
    main()
