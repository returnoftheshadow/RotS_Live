"""Compare the expanded deploy Makefile with the CMake server inventory."""

import argparse
import json
import re
import shlex
import subprocess
from collections import Counter
from collections.abc import Iterable
from pathlib import Path


def inventory(text: str) -> dict[str, Counter[str]]:
    """Return how often each entry occurs in the server's source and flag variables in text.

    Raise ValueError when one of the variables is missing.
    """
    result = {}
    for name in ("SOURCES", "ROTS_CPPFLAGS", "ROTS_CXXFLAGS"):
        match = re.search(rf"^{name}[ \t]*:=[ \t]*(.*)$", text, re.MULTILINE)
        if not match:
            raise ValueError(f"Missing expanded {name}")

        values = shlex.split(match[1])
        result[name] = Counter(values)
    return result


def optimization_level(words: Iterable[str]) -> str:
    """Return the optimization option among a compile command's words: the last one, or -O0."""
    level = "-O0"
    for word in words:
        if word.startswith("-O"):
            level = word
    return level


def optimization_levels(commands: Iterable[str], sources: Iterable[str]) -> dict[str, str]:
    """Return the optimization option that commands compile each of sources with.

    Commands with -DTESTING compile a source again for its tests and do not count. Raise ValueError
    when no other command compiles a source.
    """
    levels = {}
    remaining = set(sources)
    for command in commands:
        words = shlex.split(command)
        if "-c" not in words or "-DTESTING" in words:
            continue

        level = optimization_level(words)
        for source in list(remaining):
            if any(word == source or word.endswith(f"/src/{source}") for word in words):
                levels[source] = level
                remaining.remove(source)

    if remaining:
        raise ValueError(f"No command compiles {sorted(remaining)}")

    return levels


def main() -> None:
    """Fail if either build drops or adds sources, include paths or compile flags.

    Optimization is compared for each source, because only the component libraries have it.
    """
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    arguments = parser.parse_args()
    manifest = arguments.build / "make-manifest.txt"
    manifest_text = manifest.read_text(encoding="utf-8")
    expected = inventory(manifest_text)
    source = Path(__file__).resolve().parents[1] / "src"
    database = subprocess.check_output(["make", "-C", source, "-pn", "all"], text=True)
    actual = inventory(database)
    differences = []
    for name, values in expected.items():
        if values != actual[name]:
            missing = values - actual[name]
            extra = actual[name] - values
            differences.append(f"{name}: missing {missing}, extra {extra}")

    if expected["SOURCES"] == actual["SOURCES"]:
        cmake_entries = json.loads((arguments.build / "compile_commands.json").read_text(encoding="utf-8"))
        cmake_commands = [entry["command"] for entry in cmake_entries]
        make_output = subprocess.check_output(["make", "-C", source, "-Bn", "all"], text=True)
        cmake_levels = optimization_levels(cmake_commands, expected["SOURCES"])
        make_levels = optimization_levels(make_output.splitlines(), expected["SOURCES"])
        for name, cmake_level in sorted(cmake_levels.items()):
            if make_levels[name] != cmake_level:
                differences.append(f"{name}: CMake uses {cmake_level}, Make uses {make_levels[name]}")

    if differences:
        raise SystemExit("\n".join(differences))

    print(f"Make matches CMake for {len(expected['SOURCES'])} server sources and compile flags")


if __name__ == "__main__":
    main()
