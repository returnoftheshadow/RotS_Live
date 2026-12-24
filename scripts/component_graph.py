"""Checks component ownership against compiler depfiles and object symbol references.

Standalone (Tier A), manifest, ownership, and object checks always fail on violations.
Legacy-to-legacy (Tier B) baseline drift and --base growth are reported as advisory by default
and fail when --strict-legacy is passed.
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
        elif kind in ("T", "B", "D", "R", "S", "G", "C", "W", "V"):
            providers[symbol].add(source)

    edges = set()
    for source, symbol in references:
        for provider in providers[symbol]:
            edges.add((source, provider, symbol))

    return edges


def check_baseline(path: Path, observed: set[str], *, update: bool) -> int:
    """Print each difference between observed and the baseline, and return how many there are.

    With update, rewrite the baseline from observed and return 0. Raise ValueError when the
    path is redirected through a symbolic link.
    """
    if path.is_symlink() or path.parent.is_symlink() or path.parent.parent.is_symlink():
        raise ValueError(f"Refusing redirected baseline: {path}")

    if update:
        path.parent.mkdir(exist_ok=True)
        edges = sorted(observed)
        content = "".join(f"{edge}\n" for edge in edges)
        path.write_text(content, encoding="utf-8")
        return 0

    lines = path.read_text(encoding="utf-8").splitlines()
    expected = set(lines)
    new_edges = sorted(observed - expected)
    for edge in new_edges:
        print(f"{path.name}: new {edge}")

    stale_edges = sorted(expected - observed)
    for edge in stale_edges:
        print(f"{path.name}: stale {edge}")

    return len(expected ^ observed)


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
         revision, "--", "src"], text=True)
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


def baseline_growth(root: Path, revision: str) -> set[str]:
    """Return the baseline edges that revision and its migrations do not account for.

    Raise ValueError when revision is invalid, a baseline or migration path is redirected through
    a symbolic link, or a migration file is malformed.
    """
    if not re.fullmatch(r"[a-fA-F0-9]{40}", revision) or not int(revision, 16):
        raise ValueError("Expected a nonzero base commit SHA")

    directory = Path("src/components/baselines")
    listing = subprocess.check_output(
        ["git", "-C", root, "ls-tree", "-r", "--name-only", revision, "--", directory], text=True)
    names = listing.splitlines()
    candidates = [Path(name) for name in names]
    paths = [path for path in candidates if path.name.endswith(".txt") and path.parent == directory]
    if not paths:
        # A base revision without baselines has nothing to compare against.
        return set()

    previous = set()
    for path in paths:
        content = subprocess.check_output(
            ["git", "-C", root, "show", f"{revision}:{path}"], text=True)
        edges = content.splitlines()
        previous.update(f"{path.stem} {edge}" for edge in edges)

    baseline_directory = root / directory
    if baseline_directory.is_symlink() or baseline_directory.parent.is_symlink():
        raise ValueError(f"Refusing redirected baseline: {baseline_directory}")

    baseline_files = baseline_directory.glob("*.txt")
    baselines = list(baseline_files)
    current = set()
    for path in baselines:
        if path.is_symlink():
            raise ValueError(f"Refusing redirected baseline: {path}")

        content = path.read_text(encoding="utf-8")
        edges = content.splitlines()
        current.update(f"{path.stem} {edge}" for edge in edges)

    old_groups = {path.stem for path in paths}
    new_groups = {path.stem for path in baselines}
    return apply_migrations(root, revision, previous, current, old_groups, new_groups)


def compare_revision(root: Path, revision: str) -> None:
    """Raise ValueError when a baseline has an edge that revision and its migrations do not."""
    added = baseline_growth(root, revision)
    if added:
        count = len(added)
        first_edge = min(added)
        raise ValueError(f"{count} new exceptions against {revision}: {first_edge}")


def check_baseline_owners(directory: Path, components: Mapping[str, Component]) -> None:
    """Raise ValueError when a baseline is redirected or belongs to an inactive legacy group."""
    if directory.is_symlink() or directory.parent.is_symlink():
        raise ValueError(f"Refusing redirected baseline: {directory}")

    active = {name for name, component in components.items() if component.tier == "B"}
    for path in directory.glob("*.txt"):
        if path.stem not in active:
            raise ValueError(f"Inactive legacy baseline: {path}")


def _check_base_revision(root: Path, revision: str, *, strict_legacy: bool) -> None:
    """Report legacy baseline growth against revision.

    Raise ValueError on growth only when strict_legacy is set.
    """
    if strict_legacy:
        compare_revision(root, revision)
        return

    added = baseline_growth(root, revision)
    if not added:
        return

    sorted_edges = sorted(added)
    for edge in sorted_edges:
        print(f"advisory: new legacy exception against {revision}: {edge}")

    print(
        f"advisory: {len(added)} new legacy exceptions against {revision} "
        "(rerun with --strict-legacy to fail)")


def _check_build(build: Path, root: Path, *, update: bool, strict_legacy: bool,
                 annotate: bool) -> None:
    """Verify build dependencies, failing on standalone errors and reporting legacy drift.

    Rewrite legacy baselines when update is set, or raise SystemExit on legacy drift when
    strict_legacy is set. With annotate, also report advisory drift as a GitHub warning.
    """
    components, owners, compiled = read_manifest(build)
    objects, directories, probes = read_objects(build, root, compiled)
    exceptions = observe_dependencies(root, components, owners, objects, directories, probes)

    check_baseline_owners(root / "components" / "baselines", components)
    failures = 0
    for name, component in components.items():
        if component.tier == "B":
            path = root / "components" / "baselines" / f"{name}.txt"
            failures += check_baseline(path, exceptions[name], update=update)

    exception_count = sum(len(edges) for edges in exceptions.values())
    print(f"{len(objects)} production objects, {exception_count} legacy exceptions")
    if failures:
        if strict_legacy:
            raise SystemExit(f"{failures} component baseline differences")

        print(
            f"advisory: {failures} legacy baseline differences "
            "(rerun with --strict-legacy to fail)")
        if annotate:
            # GitHub shows this on the pull request. The log of a passing job is rarely read.
            print(
                f"::warning title=Legacy component links::{failures} differences from "
                "src/components/baselines. This step's log lists them.")


def _parse_args(argv: Sequence[str] | None = None) -> argparse.Namespace:
    """Parse and validate command-line options for the component dependency checker."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path, nargs="?")
    parser.add_argument("--update", action="store_true", help="rewrite legacy baselines for review")
    parser.add_argument("--base", help="base revision for checking legacy baseline growth")
    parser.add_argument(
        "--strict-legacy",
        action="store_true",
        help="fail on legacy-to-legacy baseline differences or growth since --base",
    )
    parser.add_argument(
        "--annotate",
        action="store_true",
        help="also report advisory build differences as a GitHub Actions warning",
    )
    arguments = parser.parse_args(argv)
    if arguments.update and (
            arguments.base is not None or arguments.strict_legacy or arguments.build is None):
        parser.error(
            "--update requires a build tree and cannot be combined with --base or --strict-legacy")

    if arguments.build is None and arguments.base is None:
        parser.error("provide a build directory or --base")

    return arguments


def main(argv: Sequence[str] | None = None) -> None:
    """Run the requested base and build checks, enforcing standalone rules strictly."""
    arguments = _parse_args(argv)
    root = Path(__file__).resolve().parents[1] / "src"
    if arguments.base is not None:
        _check_base_revision(root.parent, arguments.base, strict_legacy=arguments.strict_legacy)

    if arguments.build is not None:
        _check_build(
            arguments.build,
            root,
            update=arguments.update,
            strict_legacy=arguments.strict_legacy,
            annotate=arguments.annotate,
        )


if __name__ == "__main__":
    main()
