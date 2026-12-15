"""Check component ownership against compiler depfiles and object symbol references."""

import argparse
import json
import re
import shlex
import subprocess
from collections import defaultdict
from dataclasses import dataclass
from functools import lru_cache
from graphlib import TopologicalSorter
from pathlib import Path


@dataclass(frozen=True)
class Component:
    """Describe a declared module boundary in the server build."""

    # Lower layers cannot depend on higher ones.
    layer: int
    # Only transitional modules may have baselines.
    tier: str
    # Same-layer edges also need a declaration.
    dependencies: frozenset[str]
    # Headers inherited by consumers, including transitive public requirements.
    exports: frozenset[str] = frozenset()


def read_manifest(build: Path) -> tuple[dict[str, Component], dict[str, str], set[str]]:
    """Read the generated map, rejecting ambiguous ownership and cyclic declarations."""
    components = {}
    owners = {}
    compiled = set()
    records = (build / "components.txt").read_text(encoding="utf-8").splitlines()
    for line in records:
        # Older build directories have six columns and only private dependencies.
        name, layer, tier, files, dependencies, headers, *visibility = line.split("|")
        if len(visibility) > 1 or not re.fullmatch(r"[0-5]", layer):
            raise ValueError(f"Invalid component record: {line}")
        if name in components or not re.fullmatch(r"[a-z][a-z0-9_]*", name) or tier not in ("A", "B"):
            raise ValueError(f"Invalid or duplicate component {name!r} ({tier})")
        compiled.update(filter(None, files.split(",")))
        required = frozenset(filter(None, dependencies.split(",")))
        exports = frozenset(filter(None, visibility[0].split(","))) if visibility else frozenset()
        if not exports.issubset(required):
            raise ValueError(f"Undeclared public dependencies for {name}: {exports - required}")
        components[name] = Component(int(layer), tier, required, exports)
        for source in filter(None, (files + "," + headers).split(",")):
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


def read_objects(build: Path, root: Path, expected: set[str]) -> tuple[dict[Path, str], dict[Path, Path], dict[Path, str]]:
    """Select current production objects only. Stale objects in incremental trees are ignored."""
    database = (build / "compile_commands.json").read_text(encoding="utf-8")
    objects = {}
    directories = {}
    probes = {}
    for entry in json.loads(database):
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
        relative = str(source.relative_to(root))
        if relative not in expected or "-DTESTING" in command:
            continue
        directories[output] = directory
        objects[output] = relative

    if expected != set(objects.values()) or len(objects) != len(expected):
        raise ValueError(f"Missing or duplicate production objects: {expected - set(objects.values())}")
    return objects, directories, probes


def includes(output: Path, root: Path, directory: Path) -> set[str]:
    """Resolve Make-escaped compiler prerequisites relative to the compilation directory."""
    depfile = output.with_suffix(".o.d")
    content = depfile.read_text(encoding="utf-8").replace("\\\n", " ")
    paths = shlex.split(content.splitlines()[0].split(":", 1)[1])
    dependencies = set()
    for path in paths:
        header = (directory / path).resolve()
        if header.is_relative_to(root):
            dependencies.add(str(header.relative_to(root)))
    return dependencies


def symbol_edges(objects: dict[Path, str]) -> set[tuple[str, str, str]]:
    """Join external references to their in-project definitions using mangled names."""
    providers = defaultdict(set)
    references = []
    listing = subprocess.check_output(["nm", "-A", "-g", "-P", *objects], text=True)
    for line in listing.splitlines():
        filename, fields = line.split(": ", 1)
        source = objects[Path(filename)]
        symbol, kind, *_ = fields.split()
        if kind in ("U", "w", "v"):
            references.append((source, symbol))
        elif kind in ("T", "B", "D", "R", "S", "G", "C", "W", "V"):
            providers[symbol].add(source)

    return {(source, provider, symbol) for source, symbol in references
            for provider in providers[symbol]}


def check_baseline(path: Path, observed: set[str], *, update: bool) -> int:
    """Require explicit review of new edges and removal of obsolete allowances."""
    if path.is_symlink() or path.parent.is_symlink() or path.parent.parent.is_symlink():
        raise ValueError(f"Refusing redirected baseline: {path}")
    if update:
        path.parent.mkdir(exist_ok=True)
        path.write_text("".join(f"{item}\n" for item in sorted(observed)), encoding="utf-8")
        return 0

    expected = set(path.read_text(encoding="utf-8").splitlines())
    for item in sorted(observed - expected):
        print(f"{path.name}: new {item}")
    for item in sorted(expected - observed):
        print(f"{path.name}: stale {item}")
    return len(expected ^ observed)


def observe_dependencies(root: Path, components: dict[str, Component], owners: dict[str, str],
                         objects: dict[Path, str], directories: dict[Path, Path],
                         probes: dict[Path, str]) -> dict[str, set[str]]:
    """Check direct and transitively included files plus object references."""
    exceptions = defaultdict(set)
    owners = owners.copy()

    @lru_cache(maxsize=None)
    def public_headers(name: str) -> frozenset[str]:
        """The manifest has already been checked for cycles."""
        exports = components[name].exports
        return exports.union(*(public_headers(dependency) for dependency in exports))

    def observe(source: str, target: str, detail: str, *, probe: bool = False) -> None:
        """Reject undeclared standalone edges even during baseline generation."""
        name = owners[source]
        provider = owners.get(target, target.split("/")[0])
        component = components[name]
        if provider == name:
            return
        # Depfiles include nested headers. Public probes have only the exported
        # edges available to consumers. Symbols always need a direct edge.
        dependencies = component.exports if probe else component.dependencies
        if detail.startswith("include ") and provider in components and components[provider].tier == "A":
            if target.startswith(f"{provider}/include/rots/{provider}/") and (
                    provider in dependencies or any(provider in public_headers(item) for item in dependencies)):
                return
        elif provider in dependencies:
            return
        edge = f"{source} -> {provider} {detail}"
        if provider not in components or component.tier == "A" or components[provider].tier == "A":
            raise ValueError(f"Undeclared dependency: {edge}")
        exceptions[name].add(edge)

    for output, name in probes.items():
        owners[output.name] = name
        for header in includes(output, root, directories[output]):
            observe(output.name, header, f"include {header}", probe=True)

    for output, source in objects.items():
        for header in includes(output, root, directories[output]):
            observe(source, header, f"include {header}")

    for source, target, symbol in symbol_edges(objects):
        observe(source, target, f"symbol {symbol}")

    return exceptions


def renamed_files(root: Path, revision: str) -> set[tuple[str, str]]:
    """Use Git's rename evidence for source and header moves under src."""
    listing = subprocess.check_output(
        ["git", "-C", root, "diff", "--find-renames", "--diff-filter=R", "--name-status", "-z",
         revision, "--", "src"], text=True)
    fields = listing.split("\0")
    return set(zip(fields[1::3], fields[2::3]))


def same_function(before: str, after: str) -> bool:
    """Allow changed parameters only when both symbols name the same C++ function."""
    if not all(re.fullmatch(r"_Z[a-zA-Z0-9_]+", name) for name in (before, after)):
        return False
    symbols = f"{before}\n{after}\n"
    names = subprocess.check_output(["c++filt", "-n", "-p"], text=True, input=symbols).splitlines()
    if len(names) != 2 or names[0] != names[1]:
        return False
    # A static data member has the same stripped name as a method.
    signatures = subprocess.check_output(["c++filt", "-n"], text=True, input=symbols).splitlines()
    return len(signatures) == 2 and all(item.startswith(names[0] + "(") for item in signatures)


def apply_migrations(root: Path, revision: str, previous: set[str], current: set[str],
                     old_groups: set[str], new_groups: set[str]) -> set[str]:
    """Consume each removed exception at most once and return any unaccounted additions."""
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
    for line in path.read_text(encoding="utf-8").splitlines():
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


def compare_revision(root: Path, revision: str) -> None:
    """Reject new legacy edges, including those hidden by unrelated deletions."""
    if not re.fullmatch(r"[a-fA-F0-9]{40}", revision) or not int(revision, 16):
        raise ValueError("Expected a nonzero base commit SHA")
    directory = Path("src/components/baselines")
    listing = subprocess.check_output(
        ["git", "-C", root, "ls-tree", "-r", "--name-only", revision, "--", directory], text=True)
    paths = [Path(name) for name in listing.splitlines()
             if name.endswith(".txt") and Path(name).parent == directory]
    if not paths:
        # The first migration commit establishes the starting inventory.
        return
    previous = set()
    for path in paths:
        content = subprocess.check_output(["git", "-C", root, "show", f"{revision}:{path}"], text=True)
        previous.update(f"{path.stem} {edge}" for edge in content.splitlines())
    baselines = list((root / directory).glob("*.txt"))
    current = set()
    for path in baselines:
        if path.is_symlink() or path.parent.is_symlink() or path.parent.parent.is_symlink():
            raise ValueError(f"Refusing redirected baseline: {path}")
        content = path.read_text(encoding="utf-8")
        current.update(f"{path.stem} {edge}" for edge in content.splitlines())
    added = apply_migrations(root, revision, previous, current,
                             {path.stem for path in paths}, {path.stem for path in baselines})
    if added:
        raise ValueError(f"{len(added)} new exceptions against {revision}: {min(added)}")


def check_baseline_owners(directory: Path, components: dict[str, Component]) -> None:
    """Retired and standalone components may not carry unused allowances forward."""
    active = {name for name, component in components.items() if component.tier == "B"}
    for path in directory.glob("*.txt"):
        if path.stem not in active:
            raise ValueError(f"Inactive legacy baseline: {path}")


def main() -> None:
    """Enforce standalone boundaries and ratchet the remaining legacy exceptions."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path, nargs="?")
    parser.add_argument("--update", action="store_true", help="rewrite legacy baselines for review")
    parser.add_argument("--base", help="base revision for checking that allowances only shrink")
    arguments = parser.parse_args()
    root = Path(__file__).resolve().parents[1] / "src"
    if arguments.update and (arguments.base or not arguments.build):
        parser.error("--update requires a build tree and cannot be combined with --base")
    if arguments.base:
        compare_revision(root.parent, arguments.base)
    if not arguments.build:
        if not arguments.base:
            parser.error("provide a build directory or --base")
        return
    components, owners, compiled = read_manifest(arguments.build)
    objects, directories, probes = read_objects(arguments.build, root, compiled)
    exceptions = observe_dependencies(root, components, owners, objects, directories, probes)

    check_baseline_owners(root / "components" / "baselines", components)
    failures = 0
    for name, component in components.items():
        if component.tier == "B":
            path = root / "components" / "baselines" / f"{name}.txt"
            failures += check_baseline(path, exceptions[name], update=arguments.update)
    print(f"{len(objects)} production objects, {sum(map(len, exceptions.values()))} legacy exceptions")
    if failures:
        raise SystemExit(f"{failures} component baseline differences")


if __name__ == "__main__":
    main()
