"""Chooses the scenario groups a CI run tests from the pull request's description and changed files.

`boot` always runs. A description token `@integration-test-<group>` adds that group or subgroup,
and `@integration-test-all` runs every group. A changed scenario file adds the groups it marks, and
only their subgroups for a group whose subgroups it also marks, and the groups of every scenario
file that imports it (one level). A changed group file
(tests/integration/groups/<group>.txt, or <group>/<sub>.txt for a subgroup) adds its group or
subgroup. A change to the code that loads, saves or converts players adds the groups that sign
characters in and check what is saved. These run every group:
a push, a change to the harness itself, a change to shared or standalone component build
settings, and a change to the `lib/` files the harness copies into every test's lib
(`lib/text/` and the `lib/misc` files in libbuilder.TRACKED_MISC_FILES). Only a run of every group
is split across parallel shards; a run of chosen groups is one job.

Run from tests/integration as `python3 -m rots_harness.ci_groups`; the description arrives in
the PR_BODY environment variable so it is never part of a shell command. --changed-files names a
file of NUL-separated paths, as `git diff --name-only -z --no-renames` prints them.
"""

from __future__ import annotations

import argparse
import ast
import json
import os
import re
import sys
from dataclasses import dataclass, field
from pathlib import Path
from typing import Callable, Iterable, Mapping, Optional, Sequence, TextIO

from rots_harness import groups as group_files
from rots_harness import libbuilder

# The group every CI run tests, whatever changed.
ALWAYS_RUN_GROUP = "boot"
# The group name a description token gives to run every group.
ALL_GROUPS_TOKEN = "all"
# A token in the description; the name stops at the first character a marker name cannot hold.
DESCRIPTION_TOKEN = re.compile(r"(?<![\w-])@integration-test-([A-Za-z0-9_]+)")
# HTML comments are dropped first, so a pull request template can show the syntax.
HTML_COMMENT = re.compile(r"<!--.*?-->", re.S)
# A pytest marker in a scenario file's source; group 1 is the marker's name.
SCENARIO_MARKER = re.compile(r"pytest\.mark\.([A-Za-z_][A-Za-z0-9_]*)")
# The repository-relative scenarios folder.
SCENARIO_DIRECTORY = "tests/integration/scenarios/"
# The scenario files whose changes select groups; another file in the folder is a shared helper.
SCENARIO_FILE_PATTERN = "test_*.py"
# The scenarios folder's name, as a package-qualified import names it (from scenarios import
# test_x).
SCENARIO_PACKAGE = "scenarios"
# One <group>.txt per group and <group>/<sub>.txt per subgroup; a change to one adds only its group
# or subgroup, so it is not a harness path.
GROUPS_DIRECTORY = f"tests/integration/{group_files.GROUPS_DIRECTORY_NAME}/"
# Paths whose change can affect any scenario, so every group runs.
HARNESS_PATH_PREFIXES = (
    "tests/integration/rots_harness/",
    "tests/integration/world/",
    "src/harness/",
    "src/tools/rotstool/",
)
# The per-zone fixture notes under the world: documentation the harness never copies into a lib.
WORLD_NOTES_DIRECTORY = "tests/integration/world/notes/"
# Harness modules only the ASan workflow runs; no scenario or harness module imports them
# (unit/test_asan_selection.py checks), so a change to one runs no group.
ASAN_ONLY_HARNESS_FILES = frozenset({"tests/integration/rots_harness/asan_selection.py"})
# Single files whose change can affect any scenario, so every group runs.
HARNESS_FILES = frozenset({
    "tests/integration/conftest.py",
    "tests/integration/pytest.ini",
    "tests/integration/requirements.txt",
    "Dockerfile",
    ".github/workflows/integration.yml",
    ".github/actions/dev-image/action.yml",
})
# The groups that sign characters in and check their saved files.
PLAYER_STORAGE_GROUPS = ("account_menu_store", "character_round_trip")
# The components that hold accounts, characters and their belongings, under src/.
PLAYER_STORAGE_COMPONENTS = (
    "account_domain",
    "character_repository",
    "json",
    "legacy_archive",
    "legacy_player_codec",
    "old_enchantments",
    "persistence_codec",
    "persistence_dto",
    "storage_fs",
    "storage_keys",
    "storage_ports",
)
# How the names of the server's own files that load and save players start, under src/.
PLAYER_STORAGE_FILE_PREFIXES = (
    "account_",
    "character_json",
    "exploits_json",
    "objects_json",
    "objsave",
    "player_file_finalize",
    "roster_cache",
)
# The group that uses the bank, and the file that keeps its vaults.
BANK_GROUP = "bank"
BANK_FILE_PREFIX = "src/mob_progs/banker"
# The endings of the C++ files a program is built from.
CPP_SUFFIXES = (".cpp", ".h")
# The lib folder the lib builder copies whole into every test's lib.
COPIED_LIB_TEXT_DIRECTORY = "lib/text/"
# The lib/misc files the lib builder copies into every test's lib.
COPIED_LIB_MISC_FILES = frozenset(f"lib/misc/{name}" for name in libbuilder.TRACKED_MISC_FILES)
# Separates the paths in a --changed-files file, as git's -z option writes them.
CHANGED_PATH_SEPARATOR = "\0"
# How text naming a changed path is written: a byte that is not UTF-8 arrives as a surrogate,
# which strict encoding refuses, so it is written as a backslash escape instead.
REASON_ENCODING_ERRORS = "backslashreplace"


class UnknownGroups(ValueError):
    """The description names groups no group file registers.

    The message lists the valid ones, subgroups included.
    """


@dataclass
class Selection:
    """The groups to run, None meaning every group, and one line per reason."""

    # The groups to run in order, or None to run every scenario.
    groups: Optional[list[str]]
    # Why each group or the whole suite was chosen, for the job summary.
    reasons: list[str] = field(default_factory=list)

    def expression(self) -> str:
        """Return the GROUP value for make integration; empty runs every scenario."""
        return "" if self.groups is None else " or ".join(self.groups)

    def shard_numbers(self, full_suite_shards: int) -> list[int]:
        """Return the CI shards to run.

        1 to full_suite_shards for every group, and only shard 1 otherwise, since a few groups do
        not repay building the server once per shard.
        """
        return list(range(1, full_suite_shards + 1)) if self.groups is None else [1]


def changed_group_file(path: str) -> Optional[str]:
    """Return the group or subgroup a changed path's group file names.

    None when the path is not a group or subgroup file.
    """
    if not (path.startswith(GROUPS_DIRECTORY) and path.endswith(group_files.GROUP_FILE_SUFFIX)):
        return None
    parts = path[len(GROUPS_DIRECTORY): -len(group_files.GROUP_FILE_SUFFIX)].split("/")
    if len(parts) > 2:
        return None
    return "_".join(parts)


def unknown_groups_message(
    unknown: Sequence[str], groups: Sequence[str], alternatives: Sequence[str] = (ALL_GROUPS_TOKEN,)
) -> str:
    """Return the message for description tokens naming groups no group file registers.

    It gives the unknown names, then the registered groups and subgroups, and the other token forms
    in alternatives.
    """
    return (
        f"the description names unknown integration groups: {', '.join(unknown)}; "
        f"registered groups: {', '.join(groups)} (or {', '.join(alternatives)})"
    )


def description_tokens(body: str) -> list[str]:
    """Return the group names the description's tokens give, outside HTML comments.

    The names come in order and without repeats.
    """
    names = []
    for name in DESCRIPTION_TOKEN.findall(HTML_COMMENT.sub("", body)):
        if name not in names:
            names.append(name)
    return names


def scenario_groups(
    source: str, groups: Iterable[str], subgroups: Optional[Mapping[str, Sequence[str]]] = None
) -> list[str]:
    """Return the groups and subgroups a scenario file's source marks, in order.

    A group whose subgroups the file also marks is left out.

    subgroups gives each group that has subgroups, with them. Every test of such a group marks one
    of its subgroups, so the subgroups the file marks cover the group's tests in it.
    """
    known = set(groups)
    found = []
    for name in SCENARIO_MARKER.findall(source):
        if name in known and name not in found:
            found.append(name)
    subgroup_names = subgroups or {}
    return [name for name in found if not any(subgroup in found for subgroup in subgroup_names.get(name, ()))]


def imported_module_names(source: str) -> Optional[set[str]]:
    """Return the last part of every module name a source imports, anywhere in it.

    None when the source does not parse.

    from scenarios import test_x and from . import test_x name the modules they import, so their
    imported names are given instead of the package.
    """
    try:
        tree = ast.parse(source)
    except (SyntaxError, ValueError):
        return None
    names = set()
    for node in ast.walk(tree):
        if isinstance(node, ast.Import):
            names.update(alias.name.rsplit(".", 1)[-1] for alias in node.names)
        elif isinstance(node, ast.ImportFrom):
            package = (node.module or "").rsplit(".", 1)[-1]
            if package in ("", SCENARIO_PACKAGE):
                names.update(alias.name for alias in node.names)
            else:
                names.add(package)
    return names


def importer_reasons(
    path: str, scenario_paths: Iterable[str], read_scenario: Callable[[str], Optional[str]]
) -> list[tuple[str, str]]:
    """Return each other scenario file that imports the scenario file at path.

    Each comes with why it counts, in the order given.

    A file that does not parse counts, since it may import path. Its own importers are not followed.
    """
    module = Path(path).stem
    importers = []
    for other in scenario_paths:
        if other == path:
            continue
        source = read_scenario(other)
        if source is None:
            continue
        imported = imported_module_names(source)
        if imported is None:
            importers.append((other, f"{Path(other).name} does not parse, so it may import {Path(path).name}"))
        elif module in imported:
            importers.append((other, f"{Path(other).name} imports {Path(path).name}"))
    return importers


def scenario_file_paths(repo_root: Path) -> list[str]:
    """Return the repository-relative paths of the scenario files in repo_root, sorted.

    They are the files in its scenarios folder; none when the folder is missing.
    """
    folder = repo_root / SCENARIO_DIRECTORY
    return sorted(f"{SCENARIO_DIRECTORY}{path.name}" for path in folder.glob(SCENARIO_FILE_PATTERN) if path.is_file())


def is_harness_path(path: str) -> bool:
    """Return whether a change to this repository path can affect every scenario."""
    if path.startswith(WORLD_NOTES_DIRECTORY) or path in ASAN_ONLY_HARNESS_FILES:
        return False
    if path in HARNESS_FILES or path.startswith(HARNESS_PATH_PREFIXES):
        return True
    # A scenario helper or conftest is shared by every scenario file.
    return path.startswith(SCENARIO_DIRECTORY) and not Path(path).name.startswith("test_")


def is_player_storage_path(path: str) -> bool:
    """Return whether this repository path is code that loads, saves or converts players.

    A component's own tests are not, since no scenario runs them.
    """
    if not (path.startswith("src/") and path.endswith(CPP_SUFFIXES)):
        return False
    folder, _, rest = path[len("src/"):].partition("/")
    if not rest:
        return folder.startswith(PLAYER_STORAGE_FILE_PREFIXES)
    return folder in PLAYER_STORAGE_COMPONENTS and not rest.startswith("tests/")


def is_bank_path(path: str) -> bool:
    """Return whether this repository path is the banker's code, which loads and saves the vaults."""
    return path.startswith(BANK_FILE_PREFIX) and path.endswith(CPP_SUFFIXES)


def read_build_files(repo_root: Path) -> frozenset[str]:
    """Read the same standalone components as CMake and native CI for this checkout."""
    inventory = repo_root / "src/components/standalone.txt"
    names = inventory.read_text(encoding="utf-8").splitlines()
    if not names or len(set(names)) != len(names) or any(not re.fullmatch(r"[a-z][a-z0-9_]*", name) for name in names):
        raise ValueError(f"Empty, duplicate or invalid component in {inventory}")
    return frozenset({"src/CMakeLists.txt", *(f"src/{name}/CMakeLists.txt" for name in names)})


def every_group_reason(path: str, build_files: frozenset[str]) -> Optional[str]:
    """Return why a change to this repository path runs every group, or None when it does not."""
    if is_harness_path(path):
        return f"every group: harness file {path} changed"
    if (path in build_files or path.startswith(("src/components/", "src/cmake/"))
            or (path.startswith("src/") and path.endswith("/component.mk"))):
        return f"every group: {path} changed, and its compile settings reach every program"
    if path.startswith(COPIED_LIB_TEXT_DIRECTORY) or path in COPIED_LIB_MISC_FILES:
        return f"every group: {path} changed, and the harness copies it into every test's lib"
    return None


def read_changed_paths(listing: str) -> list[str]:
    """Return the paths in a NUL-separated listing, each kept whole; an empty listing holds none."""
    return [path for path in listing.split(CHANGED_PATH_SEPARATOR) if path]


def escape_unencodable_output(stream: TextIO) -> None:
    """Make stream write a character its encoding cannot hold as a backslash escape.

    The escape replaces the error the stream would raise.

    A stream without reconfigure, such as one a caller substituted, is left as it is.
    """
    reconfigure = getattr(stream, "reconfigure", None)
    if reconfigure is not None:
        reconfigure(errors=REASON_ENCODING_ERRORS)


def select_groups(
    event: str,
    body: str,
    changed_paths: Iterable[str],
    read_scenario: Callable[[str], Optional[str]],
    groups: list[str],
    subgroups: Optional[Mapping[str, Sequence[str]]] = None,
    scenario_paths: Iterable[str] = (),
    *,
    build_files: Optional[frozenset[str]] = None,
) -> Selection:
    """Return the groups a CI run tests.

    read_scenario returns a scenario file's source, or None when the file is not in the checkout.
    groups lists the registered groups and subgroups; a changed group file adds its group only
    while it is one. subgroups gives each group that has subgroups, with them (scenario_groups).
    scenario_paths lists every scenario file in the checkout (scenario_file_paths); a changed
    scenario file, even a deleted one, also adds the groups of those that import it.
    Raises UnknownGroups when the description names a group no group file registers.
    """
    if event == "push":
        return Selection(None, ["every group: a push runs the whole suite"])
    tokens = description_tokens(body)
    unknown = [name for name in tokens if name != ALL_GROUPS_TOKEN and name not in groups]
    if unknown:
        raise UnknownGroups(unknown_groups_message(unknown, groups))
    if ALL_GROUPS_TOKEN in tokens:
        return Selection(None, [f"every group: the description has @integration-test-{ALL_GROUPS_TOKEN}"])
    changed = list(changed_paths)
    all_scenarios = list(scenario_paths)
    if build_files is None:
        build_files = read_build_files(Path(__file__).resolve().parents[3])
    for path in changed:
        reason = every_group_reason(path, build_files)
        if reason is not None:
            return Selection(None, [reason])
    selected = [ALWAYS_RUN_GROUP]
    reasons = [f"{ALWAYS_RUN_GROUP}: always runs"]
    for name in tokens:
        if name not in selected:
            selected.append(name)
            reasons.append(f"{name}: named in the description")
    for path in changed:
        group_name = changed_group_file(path)
        if group_name is not None:
            if group_name in groups and group_name not in selected:
                selected.append(group_name)
                reasons.append(f"{group_name}: its group file {path[len(GROUPS_DIRECTORY):]} changed")
            continue
        if is_bank_path(path) and BANK_GROUP in groups and BANK_GROUP not in selected:
            selected.append(BANK_GROUP)
            reasons.append(f"{BANK_GROUP}: {path} changed, which loads and saves the vaults")
        if is_player_storage_path(path):
            for name in PLAYER_STORAGE_GROUPS:
                if name in groups and name not in selected:
                    selected.append(name)
                    reasons.append(f"{name}: {path} changed, which loads, saves or converts players")
            continue
        if not (path.startswith(SCENARIO_DIRECTORY) and path.endswith(".py")):
            continue
        source = read_scenario(path)
        if source is not None:
            for name in scenario_groups(source, groups, subgroups):
                if name not in selected:
                    selected.append(name)
                    reasons.append(f"{name}: {Path(path).name} changed")
        # An importer's tests run the changed file's code, though it marks none of their groups.
        for importer, why in importer_reasons(path, all_scenarios, read_scenario):
            for name in scenario_groups(read_scenario(importer) or "", groups, subgroups):
                if name not in selected:
                    selected.append(name)
                    reasons.append(f"{name}: {why}")
    return Selection(selected, reasons)


def summary_markdown(selection: Selection, shard_count: int = 1) -> str:
    """Return the job summary: what runs, why, and across how many shards."""
    ran = "every group" if selection.groups is None else ", ".join(f"`{name}`" for name in selection.groups)
    lines = [f"### Integration groups: {ran}", ""]
    lines.extend(f"- {reason}" for reason in selection.reasons)
    if shard_count > 1:
        lines.extend(["", f"Split across {shard_count} parallel shards."])
    return "\n".join(lines) + "\n"


def main(argv: Optional[list[str]] = None) -> int:
    """Write `group=<expression>` and `shards=<JSON list>` to --output and the summary to --summary.

    Returns 2 when the description names an unknown group or the group or component inventory is invalid.
    """
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--event", required=True, help="the GitHub event name: pull_request or push")
    parser.add_argument(
        "--changed-files",
        type=Path,
        help="a file of NUL-separated changed paths, as git diff --name-only -z prints them",
    )
    parser.add_argument("--repo-root", type=Path, default=Path("../.."), help="the repository root")
    parser.add_argument("--output", type=Path, required=True, help="the file that receives group=<expression>")
    parser.add_argument("--summary", type=Path, help="the file that receives the markdown summary")
    parser.add_argument("--full-suite-shards", type=int, default=1, help="how many shards a run of every group uses")
    arguments = parser.parse_args(argv)
    if arguments.full_suite_shards < 1:
        parser.error("--full-suite-shards must be at least 1")
    repo_root = arguments.repo_root
    try:
        group_list = group_files.read_groups(repo_root / GROUPS_DIRECTORY)
    except (group_files.GroupFileError, OSError) as error:
        print(f"error: cannot read the scenario groups: {error}", file=sys.stderr)
        return 2
    groups = [group.name for group in group_list]
    subgroups = group_files.subgroups_by_parent(group_list)
    try:
        build_files = read_build_files(repo_root)
    except (OSError, ValueError) as error:
        print(f"error: cannot read standalone.txt: {error}", file=sys.stderr)
        return 2
    changed = []
    if arguments.changed_files is not None:
        # surrogateescape keeps the bytes of a file name that is not valid UTF-8, so the name still
        # reaches read_scenario as listed; the reasons that quote it are written escaped below.
        changed = read_changed_paths(arguments.changed_files.read_text(encoding="utf-8", errors="surrogateescape"))

    def read_scenario(path: str) -> Optional[str]:
        scenario_path = repo_root / path
        return scenario_path.read_text(encoding="utf-8") if scenario_path.is_file() else None

    try:
        selection = select_groups(
            arguments.event,
            os.environ.get("PR_BODY", ""),
            changed,
            read_scenario,
            groups,
            subgroups,
            scenario_file_paths(repo_root),
            build_files=build_files,
        )
    except UnknownGroups as unknown:
        print(f"error: {unknown}", file=sys.stderr)
        return 2
    shards = selection.shard_numbers(arguments.full_suite_shards)
    with arguments.output.open("a", encoding="utf-8") as output:
        output.write(f"group={selection.expression()}\n")
        output.write(f"shards={json.dumps(shards)}\n")
    summary = summary_markdown(selection, len(shards))
    if arguments.summary is not None:
        with arguments.summary.open("a", encoding="utf-8", errors=REASON_ENCODING_ERRORS) as summary_file:
            summary_file.write(summary)
    escape_unencodable_output(sys.stdout)
    print(summary, end="")
    return 0


if __name__ == "__main__":
    sys.exit(main())
