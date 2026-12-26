"""Checks component ownership against compiler depfiles and object symbol references.

An undeclared link between two legacy (Tier B) groups must be recorded in
src/components/baselines, one per line, with a short reason:

    act_comm.cpp -> legacy_session_and_transport include comm.h # reason

The build check fails on a link that is not recorded, and warns about a recorded link that is
gone or recorded twice. The --base check fails on a line without a reason, unless the base
revision has the same link without one. Undeclared links to or from standalone (Tier A)
components always fail.
"""

import argparse
import json
import re
import shlex
import subprocess
from collections import defaultdict
from collections.abc import Mapping, Sequence
from dataclasses import dataclass
from functools import lru_cache
from graphlib import TopologicalSorter
from pathlib import Path

# Where the recorded links are, from the repository root. Each legacy group has one file.
BASELINE_DIRECTORY = Path("src/components/baselines")

# Stands in for the reason in the lines the checks print. It is not accepted as a reason.
REASON_PLACEHOLDER = "<reason>"

# One recorded link, which the part before " # " identifies, and its optional reason.
BASELINE_LINE = re.compile(
    r"(?P<link>[^\s#]+ -> [^\s#]+ (?:include|symbol) [^\s#]+)(?: # (?P<reason>.*))?")


@dataclass(frozen=True)
class Component:
    """A component declared in the server build: its layer, tier and dependencies."""

    # Position from 0 (lowest) to 5. A dependency may not be on a higher layer.
    layer: int
    # "A" for a standalone library, "B" for a legacy group. Only "B" may have a baseline.
    tier: str
    # Every directly declared dependency, public and private, same-layer ones included.
    dependencies: frozenset[str]
    # The direct dependencies whose headers this component's consumers also see.
    exports: frozenset[str] = frozenset()


def split_names(field: str) -> list[str]:
    """Return the nonempty comma-separated names in field."""
    names = field.split(",")
    return [name for name in names if name]


def read_manifest(build: Path) -> tuple[dict[str, Component], dict[str, str], set[str]]:
    """Return the components by name, the owner of each file, and the compiled sources.

    Raise ValueError when the map is empty, malformed, cyclic, gives a file two owners, or
    declares a dependency the layer and tier rules forbid.
    """
    components = {}
    owners = {}
    compiled = set()
    records = (build / "components.txt").read_text(encoding="utf-8").splitlines()
    for line in records:
        # The seventh column, the public dependencies, is optional.
        name, layer, tier, files, dependencies, headers, *visibility = line.split("|")
        if len(visibility) > 1 or not re.fullmatch(r"[0-5]", layer):
            raise ValueError(f"Invalid component record: {line}")

        valid_name = re.fullmatch(r"[a-z][a-z0-9_]*", name)
        if name in components or not valid_name or tier not in ("A", "B"):
            raise ValueError(f"Invalid or duplicate component {name!r} ({tier})")

        sources = split_names(files)
        compiled.update(sources)
        dependency_names = split_names(dependencies)
        required = frozenset(dependency_names)
        public_names = []
        if visibility:
            public_names = split_names(visibility[0])

        exports = frozenset(public_names)
        if not exports.issubset(required):
            raise ValueError(f"Undeclared public dependencies for {name}: {exports - required}")

        components[name] = Component(int(layer), tier, required, exports)
        header_names = split_names(headers)
        for source in sources + header_names:
            if source in owners:
                raise ValueError(f"Duplicate owner for {source}")

            owners[source] = name

    if not components:
        raise ValueError("Empty component map")

    graph = TopologicalSorter()
    for name, component in components.items():
        for dependency in component.dependencies:
            if dependency not in components:
                raise ValueError(f"Unknown dependency {name} -> {dependency}")

            if component.tier == "A" and components[dependency].tier != "A":
                raise ValueError(f"Standalone dependency on legacy code: {name} -> {dependency}")

            if components[dependency].layer > component.layer:
                raise ValueError(f"Upward declaration {name} -> {dependency}")

        graph.add(name, *component.dependencies)
    graph.prepare()
    return components, owners, compiled


def read_objects(
    build: Path, root: Path, expected: set[str]
) -> tuple[dict[Path, str], dict[Path, Path], dict[Path, str]]:
    """Return production sources by object, compile directories by object, and probes' components.

    Objects are chosen from compile_commands.json, so stale files in the tree do not count.
    Raise ValueError unless each expected source has exactly one object.
    """
    database = (build / "compile_commands.json").read_text(encoding="utf-8")
    objects = {}
    directories = {}
    probes = {}
    entries = json.loads(database)
    for entry in entries:
        directory = Path(entry["directory"])
        source = (directory / entry["file"]).resolve()
        command = shlex.split(entry["command"])
        output = directory / command[command.index("-o") + 1]
        if source.parent == build.resolve() / "header_checks":
            probes[output] = source.name.split("-")[0]
            directories[output] = directory
            continue

        if not source.is_relative_to(root):
            continue

        relative_path = source.relative_to(root)
        relative = str(relative_path)
        if relative not in expected or "-DTESTING" in command:
            continue

        directories[output] = directory
        objects[output] = relative

    selected = set(objects.values())
    if expected != selected or len(objects) != len(expected):
        raise ValueError(f"Missing or duplicate production objects: {expected - selected}")

    return objects, directories, probes


def includes(output: Path, root: Path, directory: Path) -> set[str]:
    """Return the files under root that output's depfile lists, relative to root."""
    depfile = output.with_suffix(".o.d")
    content = depfile.read_text(encoding="utf-8").replace("\\\n", " ")
    # Depfile paths are Make-escaped and relative to the compile directory.
    rule = content.splitlines()[0]
    _, prerequisites = rule.split(":", 1)
    paths = shlex.split(prerequisites)
    dependencies = set()
    for path in paths:
        header = (directory / path).resolve()
        if header.is_relative_to(root):
            relative_header = header.relative_to(root)
            dependencies.add(str(relative_header))

    return dependencies


def symbol_edges(objects: Mapping[Path, str]) -> set[tuple[str, str, str]]:
    """Return (referring source, defining source, mangled symbol) for each in-project reference."""
    providers = defaultdict(set)
    references = []
    listing = subprocess.check_output(["nm", "-A", "-g", "-P", *objects], text=True)
    lines = listing.splitlines()
    for line in lines:
        filename, fields = line.split(": ", 1)
        source = objects[Path(filename)]
        symbol, kind, *_ = fields.split()
        if kind in ("U", "w", "v"):
            references.append((source, symbol))
        elif kind in ("T", "B", "D", "R", "S", "G", "C", "W", "V", "u"):
            providers[symbol].add(source)

    edges = set()
    for source, symbol in references:
        for provider in providers[symbol]:
            edges.add((source, provider, symbol))

    return edges


def is_valid_reason(reason: str) -> bool:
    """Return whether reason is one line of text other than the placeholder."""
    return reason.splitlines() == [reason] and reason.strip() not in ("", REASON_PLACEHOLDER)


def nonblank_lines(content: str) -> dict[int, str]:
    """Return content's lines by number from 1, without blank lines and trailing spaces."""
    lines = content.splitlines()
    return {number: line.rstrip() for number, line in enumerate(lines, start=1) if line.strip()}


def read_baseline(path: Path) -> str:
    """Return the text of the baseline at path. Raise SystemExit when it is not UTF-8."""
    try:
        return path.read_text(encoding="utf-8")
    except UnicodeDecodeError:
        name = BASELINE_DIRECTORY / path.name
        raise SystemExit(f"{name}: the file is not UTF-8. Save it as UTF-8.") from None


def parse_baseline(path: Path, content: str, base_content: str = "") -> dict[str, str]:
    """Return the reason for each link recorded in content, the text of the baseline at path.

    The reason is empty for a link recorded without one. A link recorded twice has its first
    nonempty reason. Raise SystemExit, naming each faulty line, when a line is malformed or still
    has the placeholder. A faulty line that base_content, the file's text in the base revision,
    already has is passed over.
    """
    lines = nonblank_lines(content)
    base_lines = nonblank_lines(base_content)
    known_lines = set(base_lines.values())
    reasons = {}
    faults = []
    for number, line in lines.items():
        place = f"{BASELINE_DIRECTORY / path.name}:{number}: {line}"
        match = BASELINE_LINE.fullmatch(line)
        if match is None:
            if line not in known_lines:
                faults.append(
                    f"{place}\n  Write the line as: file.cpp -> group include header.h # reason\n"
                    "  or: file.cpp -> group symbol name # reason")

            continue

        link = match["link"]
        reason = (match["reason"] or "").strip()
        if reason == REASON_PLACEHOLDER:
            if line not in known_lines:
                faults.append(f"{place}\n  Replace {REASON_PLACEHOLDER} with a short reason.")

            reason = ""

        reasons[link] = reasons.get(link) or reason

    if faults:
        raise SystemExit("\n".join(faults))

    return reasons


def print_repeated_links(path: Path, content: str) -> int:
    """Print each line of the baseline at path that records an earlier line's link again.

    Return how many there are. The content must have passed parse_baseline.
    """
    first_numbers = {}
    repeated_count = 0
    lines = nonblank_lines(content)
    for number, line in lines.items():
        link, _, _ = line.partition(" # ")
        first_number = first_numbers.setdefault(link, number)
        if first_number != number:
            repeated_count += 1
            print(
                f"{BASELINE_DIRECTORY / path.name}:{number}: {line}\n"
                f"  Line {first_number} records the same link. Delete one of the two lines.")

    return repeated_count


def read_base_reasons(content: str) -> dict[str, str]:
    """Return the reason for each link in a base revision's baseline, whatever faults it has.

    A change must be able to repair a fault that is already in the base, so nothing is rejected.
    """
    reasons = {}
    lines = nonblank_lines(content)
    for line in lines.values():
        link, _, comment = line.partition("#")
        link = link.strip()
        reason = comment.strip()
        if reason == REASON_PLACEHOLDER:
            reason = ""

        reasons[link] = reasons.get(link) or reason

    return reasons


def format_baseline_line(link: str, reason: str) -> str:
    """Return the baseline line that records link, with reason unless it is empty."""
    if not reason:
        return link

    return f"{link} # {reason}"


def refuse_redirected_baseline(path: Path) -> None:
    """Raise ValueError when the baseline file at path is reached through a symbolic link."""
    if path.is_symlink() or path.parent.is_symlink() or path.parent.parent.is_symlink():
        raise ValueError(f"Refusing redirected baseline: {path}")


def print_lines_to_record(links_by_group: Mapping[str, set[str]]) -> None:
    """Print the line that records each link, under the baseline file it belongs in."""
    groups = sorted(links_by_group)
    for group in groups:
        print(f"\n{BASELINE_DIRECTORY / group}.txt:")
        links = sorted(links_by_group[group])
        for link in links:
            line = format_baseline_line(link, REASON_PLACEHOLDER)
            print(line)

    print()


def update_baselines(directory: Path, observed: Mapping[str, set[str]], reason: str | None) -> None:
    """Rewrite each group's baseline in directory to record exactly its observed links.

    Recorded links keep their reasons and new links get reason. Raise SystemExit, before writing
    anything, when a baseline is faulty, or there are new links and reason is None. Raise
    ValueError when a baseline is redirected through a symbolic link.
    """
    recorded = {}
    unrecorded = {}
    for group, links in observed.items():
        path = directory / f"{group}.txt"
        refuse_redirected_baseline(path)
        recorded[group] = {}
        if path.exists():
            content = read_baseline(path)
            recorded[group] = parse_baseline(path, content)

        new_links = links - recorded[group].keys()
        if new_links:
            unrecorded[group] = new_links

    if unrecorded and reason is None:
        print_lines_to_record(unrecorded)
        raise SystemExit("--update found the new links above. Pass --reason to record them.")

    directory.mkdir(exist_ok=True)
    for group, links in observed.items():
        lines = [
            format_baseline_line(link, recorded[group].get(link, reason)) for link in sorted(links)]
        content = "".join(f"{line}\n" for line in lines)
        (directory / f"{group}.txt").write_text(content, encoding="utf-8")


def check_baselines(directory: Path, observed: Mapping[str, set[str]], *, annotate: bool) -> None:
    """Compare each group's observed links with its baseline in directory.

    Warn about recorded links that are gone and links recorded twice. Raise SystemExit when an
    observed link is not recorded, after printing the lines to add, or when a baseline is faulty.
    With annotate, also report surplus lines and unrecorded links to GitHub. Raise ValueError when
    a baseline is redirected through a symbolic link.
    """
    unrecorded = {}
    unrecorded_count = 0
    surplus_count = 0
    for group, links in observed.items():
        path = directory / f"{group}.txt"
        refuse_redirected_baseline(path)
        content = read_baseline(path)
        recorded = parse_baseline(path, content)
        new_links = links - recorded.keys()
        if new_links:
            unrecorded[group] = new_links
            unrecorded_count += len(new_links)

        stale_links = sorted(recorded.keys() - links)
        surplus_count += len(stale_links)
        for link in stale_links:
            print(f"{path.name}: stale {link}")

        surplus_count += print_repeated_links(path, content)

    if surplus_count:
        print(
            f"warning: {surplus_count} lines above can be deleted. "
            "Their links are gone or recorded twice.")
        if annotate:
            # GitHub shows this on the pull request. The log of a passing job is rarely read.
            print(
                f"::warning title=Legacy component links::{surplus_count} lines in "
                f"{BASELINE_DIRECTORY} can be deleted. Their links are gone or recorded twice. "
                "This step's log lists them.")

    if not unrecorded:
        return

    print_lines_to_record(unrecorded)
    print(
        "Insert each line above in the file named over it, in sorted order, with a short reason in "
        f"place of {REASON_PLACEHOLDER}.\n"
        "Or, with a build from the development image, record them all with one reason:\n"
        f"python3 scripts/component_graph.py build --update --reason \"{REASON_PLACEHOLDER}\"")
    if annotate:
        print(
            f"::error title=Legacy component links::{unrecorded_count} new links are not recorded "
            f"in {BASELINE_DIRECTORY}. This step's log has the lines to add.")

    raise SystemExit(f"{unrecorded_count} new legacy links are not recorded")


def observe_dependencies(root: Path, components: Mapping[str, Component], owners: Mapping[str, str],
                         objects: Mapping[Path, str], directories: Mapping[Path, Path],
                         probes: Mapping[Path, str]) -> dict[str, set[str]]:
    """Return the undeclared legacy-to-legacy edges by component, from includes and symbols.

    Raise ValueError for an undeclared edge to or from a standalone component, or to a file that
    no component owns.
    """
    exceptions = defaultdict(set)
    owners = dict(owners)

    @lru_cache(maxsize=None)
    def public_headers(name: str) -> frozenset[str]:
        """Return every component whose headers name's public dependencies expose."""
        # The recursion ends because read_manifest rejects cycles.
        exports = components[name].exports
        return exports.union(*(public_headers(dependency) for dependency in exports))

    def observe(source: str, target: str, detail: str, *, probe: bool = False) -> None:
        """Record an undeclared use of target. Raise if a side is standalone or target is unowned."""
        name = owners[source]
        top_folder = target.split("/")[0]
        provider = owners.get(target, top_folder)
        component = components[name]
        if provider == name:
            return

        # Depfiles include nested headers. Public probes have only the exported
        # edges available to consumers. Symbols always need a direct edge.
        dependencies = component.dependencies
        if probe:
            dependencies = component.exports

        standalone_provider = provider in components and components[provider].tier == "A"
        if detail.startswith("include ") and standalone_provider:
            if target.startswith(f"{provider}/include/rots/{provider}/") and (
                    provider in dependencies
                    or any(provider in public_headers(item) for item in dependencies)):
                return
        elif provider in dependencies:
            return

        edge = f"{source} -> {provider} {detail}"
        if provider not in components or component.tier == "A" or standalone_provider:
            raise ValueError(f"Undeclared dependency: {edge}")

        exceptions[name].add(edge)

    for output, name in probes.items():
        owners[output.name] = name
        headers = includes(output, root, directories[output])
        for header in headers:
            observe(output.name, header, f"include {header}", probe=True)

    for output, source in objects.items():
        headers = includes(output, root, directories[output])
        for header in headers:
            observe(source, header, f"include {header}")

    edges = symbol_edges(objects)
    for source, target, symbol in edges:
        observe(source, target, f"symbol {symbol}")

    return exceptions


def renamed_files(root: Path, revision: str) -> set[tuple[str, str]]:
    """Return the (old, new) path of each file under src that Git reports renamed since revision."""
    listing = subprocess.check_output(
        ["git", "-C", root, "diff", "--find-renames", "--diff-filter=R", "--name-status", "-z",
         revision, "--", "src"], encoding="utf-8")
    fields = listing.split("\0")
    renames = zip(fields[1::3], fields[2::3])
    return set(renames)


def same_function(before: str, after: str) -> bool:
    """Return whether both mangled names are the same C++ function, ignoring its parameters."""
    if not all(re.fullmatch(r"_Z[a-zA-Z0-9_]+", name) for name in (before, after)):
        return False

    symbols = f"{before}\n{after}\n"
    name_listing = subprocess.check_output(["c++filt", "-n", "-p"], text=True, input=symbols)
    names = name_listing.splitlines()
    if len(names) != 2 or names[0] != names[1]:
        return False

    # A static data member has the same stripped name as a method.
    signature_listing = subprocess.check_output(["c++filt", "-n"], text=True, input=symbols)
    signatures = signature_listing.splitlines()
    return len(signatures) == 2 and all(item.startswith(names[0] + "(") for item in signatures)


def apply_migrations(root: Path, revision: str, previous: set[str], current: set[str],
                     old_groups: set[str], new_groups: set[str]) -> set[str]:
    """Return the added exceptions that revision's migration file does not account for.

    Each line of the file must pair one removed exception with one added one. Raise ValueError
    when a pair is reused, malformed or not an equivalent dependency.
    """
    removed = previous - current
    added = current - previous
    folder = root / "src/components/migrations"
    path = folder / f"{revision}.txt"
    if folder.is_symlink() or path.is_symlink():
        raise ValueError(f"Refusing redirected migration: {path}")

    if not path.exists():
        return added

    renames = renamed_files(root, revision)
    parents = {}
    split_groups = new_groups - old_groups
    lines = path.read_text(encoding="utf-8").splitlines()
    for line in lines:
        before, separator, after = line.partition(" => ")
        if not separator or before not in removed or after not in added:
            raise ValueError(f"Expected a unique removed and added exception: {line}")

        owner, source, arrow, provider, kind, detail = before.split()
        target, moved, new_arrow, dependency, category, replacement = after.split()
        if arrow != "->" or new_arrow != arrow or kind != category:
            raise ValueError(f"Changed dependency kind: {line}")

        for original, candidate in ((owner, target), (provider, dependency)):
            if original == candidate:
                continue

            if (original not in old_groups or candidate not in split_groups
                    or parents.setdefault(candidate, original) != original):
                raise ValueError(f"Expected a split into a new legacy group: {line}")

        if source != moved and (f"src/{source}", f"src/{moved}") not in renames:
            raise ValueError(f"Missing source rename: {line}")

        if detail != replacement:
            if kind == "include":
                equivalent = (f"src/{detail}", f"src/{replacement}") in renames
            else:
                equivalent = kind == "symbol" and same_function(detail, replacement)

            if not equivalent:
                raise ValueError(f"Unrelated dependency: {line}")

        removed.remove(before)
        added.remove(after)
    return added


def baseline_growth(root: Path, revision: str) -> dict[str, set[str]]:
    """Return, by group, the links without a reason that are new or had one in revision.

    Links that revision's migration file accounts for are left out. Raise SystemExit when a
    baseline has a fault that revision does not. Raise ValueError when revision is invalid, a
    baseline or migration path is redirected through a symbolic link, or a migration file is
    malformed.
    """
    if not re.fullmatch(r"[a-fA-F0-9]{40}", revision) or not int(revision, 16):
        raise ValueError("Expected a nonzero base commit SHA")

    directory = BASELINE_DIRECTORY
    listing = subprocess.check_output(
        ["git", "-C", root, "ls-tree", "-r", "--name-only", revision, "--", directory],
        encoding="utf-8")
    names = listing.splitlines()
    candidates = [Path(name) for name in names]
    paths = [path for path in candidates if path.name.endswith(".txt") and path.parent == directory]
    if not paths:
        # A base revision without baselines has nothing to compare against.
        return {}

    previous = {}
    base_contents = {}
    for path in paths:
        content = subprocess.check_output(
            ["git", "-C", root, "show", f"{revision}:{path}"], encoding="utf-8", errors="replace")
        base_contents[path.name] = content
        base_reasons = read_base_reasons(content)
        for link, reason in base_reasons.items():
            previous[f"{path.stem} {link}"] = reason

    baseline_directory = root / directory
    if baseline_directory.is_symlink() or baseline_directory.parent.is_symlink():
        raise ValueError(f"Refusing redirected baseline: {baseline_directory}")

    baseline_files = baseline_directory.glob("*.txt")
    baselines = list(baseline_files)
    current = {}
    for path in baselines:
        if path.is_symlink():
            raise ValueError(f"Refusing redirected baseline: {path}")

        content = read_baseline(path)
        reasons = parse_baseline(path, content, base_contents.get(path.name, ""))
        for link, reason in reasons.items():
            current[f"{path.stem} {link}"] = reason

    old_groups = {path.stem for path in paths}
    new_groups = {path.stem for path in baselines}
    added = apply_migrations(root, revision, set(previous), set(current), old_groups, new_groups)
    growth = defaultdict(set)
    for exception, reason in current.items():
        # A link that had no reason in the base may stay without one.
        if not reason and (exception in added or previous.get(exception)):
            group, link = exception.split(" ", 1)
            growth[group].add(link)

    return dict(growth)


def compare_revision(root: Path, revision: str) -> None:
    """Raise SystemExit, after printing the lines to correct, when baseline_growth finds any."""
    growth = baseline_growth(root, revision)
    if not growth:
        return

    print_lines_to_record(growth)
    print(
        "The lines above have no reason: they are new, or their reason was deleted. In the file "
        f"named over each one, give it a short reason in place of {REASON_PLACEHOLDER}.")
    count = sum(len(links) for links in growth.values())
    raise SystemExit(f"{count} legacy links need a reason, compared with {revision}")


def check_baseline_owners(directory: Path, components: Mapping[str, Component]) -> None:
    """Raise ValueError when a baseline is redirected or belongs to an inactive legacy group."""
    if directory.is_symlink() or directory.parent.is_symlink():
        raise ValueError(f"Refusing redirected baseline: {directory}")

    active = {name for name, component in components.items() if component.tier == "B"}
    for path in directory.glob("*.txt"):
        if path.stem not in active:
            raise ValueError(f"Inactive legacy baseline: {path}")


def _check_build(build: Path, root: Path, *, update: bool, reason: str | None,
                 annotate: bool) -> None:
    """Verify the build's dependencies, then check or update the legacy baselines.

    Raise ValueError on a standalone, manifest, ownership or object error. See check_baselines for
    annotate and update_baselines for reason.
    """
    components, owners, compiled = read_manifest(build)
    objects, directories, probes = read_objects(build, root, compiled)
    exceptions = observe_dependencies(root, components, owners, objects, directories, probes)

    directory = root / "components" / "baselines"
    check_baseline_owners(directory, components)
    observed = {
        name: exceptions[name] for name, component in components.items() if component.tier == "B"}
    exception_count = sum(len(links) for links in observed.values())
    print(f"{len(objects)} production objects, {exception_count} legacy exceptions")
    if update:
        update_baselines(directory, observed, reason)
    else:
        check_baselines(directory, observed, annotate=annotate)


def _parse_args(argv: Sequence[str] | None = None) -> argparse.Namespace:
    """Parse and validate command-line options for the component dependency checker."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path, nargs="?")
    parser.add_argument(
        "--update",
        action="store_true",
        help="rewrite the legacy baselines for review, keeping existing reasons",
    )
    parser.add_argument("--reason", help="the reason --update writes on each new link")
    parser.add_argument(
        "--base",
        help="base revision; fail on links recorded since then without a reason",
    )
    parser.add_argument(
        "--annotate",
        action="store_true",
        help="also report build differences as a GitHub Actions error or warning",
    )
    arguments = parser.parse_args(argv)
    if arguments.update and (arguments.base is not None or arguments.build is None):
        parser.error("--update requires a build tree and cannot be combined with --base")

    if arguments.reason is not None:
        if not arguments.update:
            parser.error("--reason requires --update")

        if not is_valid_reason(arguments.reason):
            parser.error("--reason must be one line of text that says why the link is needed")

        arguments.reason = arguments.reason.strip()

    if arguments.build is None and arguments.base is None:
        parser.error("provide a build directory or --base")

    return arguments


def main(argv: Sequence[str] | None = None) -> None:
    """Run the requested base and build checks."""
    arguments = _parse_args(argv)
    root = Path(__file__).resolve().parents[1] / "src"
    if arguments.base is not None:
        compare_revision(root.parent, arguments.base)

    if arguments.build is not None:
        _check_build(
            arguments.build,
            root,
            update=arguments.update,
            reason=arguments.reason,
            annotate=arguments.annotate,
        )


if __name__ == "__main__":
    main()
