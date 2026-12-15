"""Check component ownership against compiler depfiles and object symbol references."""

import argparse
import json
import re
import shlex
import subprocess
from collections import defaultdict
from dataclasses import dataclass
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


def read_manifest(build: Path) -> tuple[dict[str, Component], dict[str, str], set[str]]:
    """Read the generated map, rejecting ambiguous ownership and cyclic declarations."""
    components = {}
    owners = {}
    compiled = set()
    records = (build / "components.txt").read_text(encoding="utf-8").splitlines()
    for line in records:
        name, layer, tier, files, dependencies, headers = line.split("|")
        if name in components or not re.fullmatch(r"[a-z][a-z0-9_]*", name) or tier not in ("A", "B"):
            raise ValueError(f"Invalid or duplicate component {name!r} ({tier})")
        compiled.update(filter(None, files.split(",")))
        required = frozenset(filter(None, dependencies.split(",")))
        components[name] = Component(int(layer), tier, required)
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

    def observe(source: str, target: str, detail: str) -> None:
        """Reject undeclared standalone edges even during baseline generation."""
        name = owners[source]
        provider = owners.get(target, target.split("/")[0])
        component = components[name]
        if provider == name or provider in component.dependencies:
            return
        edge = f"{source} -> {provider} {detail}"
        if provider not in components or component.tier == "A" or components[provider].tier == "A":
            raise ValueError(f"Undeclared dependency: {edge}")
        exceptions[name].add(edge)

    for output, name in probes.items():
        owners[output.name] = name
        for header in includes(output, root, directories[output]):
            observe(output.name, header, f"include {header}")

    for output, source in objects.items():
        for header in includes(output, root, directories[output]):
            observe(source, header, f"include {header}")

    for source, target, symbol in symbol_edges(objects):
        observe(source, target, f"symbol {symbol}")

    return exceptions


def compare_revision(root: Path, revision: str) -> None:
    """Reject baseline growth even if the candidate also regenerated its allowances."""
    if not re.fullmatch(r"[a-fA-F0-9]{40}", revision) or not int(revision, 16):
        raise ValueError("Expected a nonzero base commit SHA")
    directory = Path("src/components/baselines")
    listing = subprocess.check_output(
        ["git", "-C", root, "ls-tree", "-r", "--name-only", revision, "--", directory], text=True)
    if not listing.strip():
        # The first migration commit establishes the starting inventory.
        return
    existing = set(listing.splitlines())
    for baseline in (root / directory).glob("*.txt"):
        relative = baseline.relative_to(root)
        previous = ""
        if str(relative) in existing:
            previous = subprocess.check_output(
                ["git", "-C", root, "show", f"{revision}:{relative}"], text=True)
        added = set(baseline.read_text(encoding="utf-8").splitlines()).difference(previous.splitlines())
        if added:
            raise ValueError(f"{relative}: {len(added)} new exceptions against {revision}: {min(added)}")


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
