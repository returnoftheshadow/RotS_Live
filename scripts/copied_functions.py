"""Fail when a function's body repeats one in another file, beyond the copies already recorded.

Bodies are compared as tokens, with comments removed and parameters and locals renamed. This finds
copied code, not the same rule written differently. src/components/copied_functions.txt records
the copies allowed today and may only shrink.
"""

import argparse
import hashlib
import re
import subprocess
from collections import defaultdict
from collections.abc import Iterable, Mapping
from dataclasses import dataclass
from pathlib import Path

import cpp_functions

# Smallest body compared, in tokens with its braces. It admits "return $0 >= '0' && $0 <= '9';"
# and passes over getters, setters and empty bodies.
MINIMUM_TOKENS = 10

# The recorded copies, from the repository root. It stays out of components/baselines, where every
# file must belong to a legacy group.
BASELINE = Path("src/components/copied_functions.txt")

# The file types that hold C++.
SUFFIXES = frozenset({".cc", ".cpp", ".h", ".hpp", ".inc"})

# Where to look for the function's home, for the failure message.
CATALOG = "src/components/CATALOG.md"


@dataclass(frozen=True, order=True)
class Location:
    """One copy of a function, named so that edits elsewhere in its file do not change it."""

    # Source file, from the src folder.
    file: str
    # Function name with its class.
    function: str


# The copies of each repeated body, by the body's fingerprint.
Groups = dict[str, set[Location]]

# The line of each function by fingerprint and location, since overloads share a location.
Lines = dict[tuple[str, Location], int]


def fingerprint(body: Iterable[str]) -> str:
    """Return a short identifier shared by equal bodies."""
    content = "\n".join(body)
    digest = hashlib.sha256(content.encode())
    return digest.hexdigest()[:12]


def source_files(source: Path) -> list[Path]:
    """Return every C++ file under source except those in a tests folder."""
    files = []
    for path in source.rglob("*"):
        relative = path.relative_to(source)
        if path.suffix in SUFFIXES and "tests" not in relative.parts and path.is_file():
            files.append(path)

    return sorted(files)


def find_copies(source: Path) -> tuple[Groups, Lines, int]:
    """Return the bodies repeated across files, each function's line, and how many were read.

    Raise ValueError when a file cannot be read as C++.
    """
    copies = defaultdict(set)
    lines = {}
    count = 0
    files = source_files(source)
    for path in files:
        # Old server files hold Latin-1 bytes, which that encoding maps without failing.
        content = path.read_text(encoding="latin-1")
        relative = path.relative_to(source)
        try:
            functions = cpp_functions.find_functions(content)
        except ValueError as error:
            raise ValueError(f"{relative}: {error}") from error

        count += len(functions)
        for function in functions:
            location = Location(relative.as_posix(), function.name)
            if function.size >= MINIMUM_TOKENS:
                key = fingerprint(function.body)
                lines.setdefault((key, location), function.line)
                copies[key].add(location)

    repeated = {}
    for key, locations in copies.items():
        folders = {location.file for location in locations}
        if len(folders) > 1:
            repeated[key] = locations

    return repeated, lines, count


def format_groups(groups: Mapping[str, set[Location]]) -> str:
    """Return the baseline's text for groups, with each group's copies on consecutive lines."""
    ordered = sorted(groups.items(), key=lambda item: min(item[1]))
    lines = []
    for key, locations in ordered:
        members = sorted(locations)
        lines.extend(f"{key} {member.file} {member.function}\n" for member in members)

    return "".join(lines)


def parse_groups(text: str) -> Groups:
    """Return the groups that format_groups wrote. Raise ValueError for a malformed line."""
    groups = defaultdict(set)
    lines = text.splitlines()
    for line in lines:
        fields = line.split(" ", 2)
        if len(fields) != 3 or not re.fullmatch(r"[0-9a-f]{12}", fields[0]):
            raise ValueError(f"Malformed line in {BASELINE}: {line}")

        key, file, function = fields
        groups[key].add(Location(file, function))

    return dict(groups)


def describe_differences(observed: Groups, recorded: Groups, lines: Lines) -> list[str]:
    """Return a message for each unrecorded copy and each recorded copy that is gone."""

    def place(key: str, location: Location) -> str:
        """Return location as a clickable file and line."""
        return f"src/{location.file}:{lines[key, location]}: {location.function}"

    messages = []
    for key, locations in observed.items():
        added = sorted(locations - recorded.get(key, set()))
        for location in added:
            others = [other for other in locations if other.file != location.file]
            # An original is likelier to be a copy that was already recorded.
            original = min(others, key=lambda other: (other in added, other))
            messages.append(
                f"{place(key, location)} repeats the body of {place(key, original)}")

    for key, locations in recorded.items():
        gone = sorted(locations - observed.get(key, set()))
        messages.extend(f"{BASELINE}: {location.file} {location.function} is no longer a copy "
                        f"recorded as {key}" for location in gone)

    return messages


def find_growth(previous: Groups, current: Groups) -> list[Location]:
    """Return the first copy of each current group that previous does not allow.

    A group is allowed when an earlier one has its body, so a copy may move, or has its functions,
    so all copies may be edited alike. Groups that share an earlier one may not outnumber it.
    """
    remaining = {key: len(locations) for key, locations in previous.items()}
    growth = []
    # Groups that kept their body claim their own allowance first. Edited ones follow, largest
    # first, each taking the smallest allowance that fits, so none takes one a larger group needs.
    ordered = sorted(current.items(), key=lambda item: (item[0] not in previous, -len(item[1])))
    for key, locations in ordered:
        candidates = [earlier for earlier, members in previous.items()
                      if earlier == key or locations <= members]
        allowed = [earlier for earlier in candidates if remaining[earlier] >= len(locations)]
        if allowed:
            claimed = min(allowed, key=lambda earlier: (earlier != key, remaining[earlier]))
            remaining[claimed] -= len(locations)
        else:
            growth.append(min(locations))

    return growth


def compare_revision(root: Path, revision: str, current: Groups) -> None:
    """Raise ValueError when current records a copy that revision's baseline does not allow."""
    if not re.fullmatch(r"[a-fA-F0-9]{40}", revision) or not int(revision, 16):
        raise ValueError("Expected a nonzero base commit SHA")

    listing = subprocess.check_output(
        ["git", "-C", root, "ls-tree", "--name-only", revision, "--", BASELINE.as_posix()],
        text=True)
    if not listing:
        # A base revision without a baseline has nothing to compare against.
        return

    content = subprocess.check_output(
        ["git", "-C", root, "show", f"{revision}:{BASELINE.as_posix()}"], text=True)
    previous = parse_groups(content)
    growth = find_growth(previous, current)
    if growth:
        names = ", ".join(f"{location.file} {location.function}" for location in growth)
        raise ValueError(f"{BASELINE} may only shrink. New copies since {revision}: {names}")


def main() -> None:
    """Check the tree against the recorded copies, or rewrite them with --update."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--update", action="store_true", help="rewrite the baseline for review")
    parser.add_argument("--base", help="base revision for checking that the baseline only shrinks")
    arguments = parser.parse_args()
    if arguments.update and arguments.base:
        parser.error("--update cannot be combined with --base")

    root = Path(__file__).resolve().parents[1]
    baseline = root / BASELINE
    if baseline.is_symlink():
        raise ValueError(f"Refusing redirected baseline: {baseline}")

    observed, lines, count = find_copies(root / "src")
    if arguments.update:
        content = format_groups(observed)
        baseline.write_text(content, encoding="utf-8")

    recorded = parse_groups(baseline.read_text(encoding="utf-8"))
    messages = describe_differences(observed, recorded, lines)
    for message in messages:
        print(message)

    print(f"{count} functions, {len(recorded)} recorded groups of copies")
    if messages:
        raise SystemExit(
            f"{len(messages)} differences from {BASELINE}. Give a repeated function one home: "
            f"{CATALOG} lists what each component offers. After removing or moving a recorded "
            "copy, run python3 scripts/copied_functions.py --update.")

    if arguments.base:
        compare_revision(root, arguments.base, recorded)


if __name__ == "__main__":
    main()
