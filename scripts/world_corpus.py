"""Record byte fingerprints of a world directory, or check one against a saved inventory."""

from __future__ import annotations

import argparse
import hashlib
import json
import re
import sys
from pathlib import Path

# The world formats. Each name is both a folder under the world and its files' extension.
FORMATS = ("wld", "mob", "obj", "zon", "shp", "scr", "mdl")
# The repository's tests folder.
TESTS = Path(__file__).resolve().parents[1] / "tests"
# Synthetic world checked when no --world is given.
TEST_WORLD = TESTS / "fixtures/persistence/world"
# Reviewed inventory of TEST_WORLD.
FIXTURE_MANIFEST = TEST_WORLD.parent / "world-v1.json"

# Each relative filename maps to a byte fingerprint and its index membership.
Inventory = dict[str, dict[str, object]]


def read_bytes(path: Path) -> bytes:
    """Return path's bytes. Raise ValueError when it is missing, a symbolic link or empty."""
    if path.is_symlink() or not path.is_file():
        raise ValueError(f"Expected a regular file: {path!r}")

    content = path.read_bytes()
    if not content:
        raise ValueError(f"Empty world file: {path!r}")

    return content


def fingerprint(content: bytes, *, indexed: bool) -> dict[str, object]:
    """Return content's length, SHA-256 digest and index membership."""
    digest = hashlib.sha256(content).hexdigest()
    return {"bytes": len(content), "sha256": digest, "indexed": indexed}


def inventory(root: Path) -> Inventory:
    """Return a fingerprint for each index and each record beside it, listed or not.

    Raise ValueError for a missing or redirected path, an empty file or a malformed index.
    """
    if root.is_symlink() or not root.is_dir():
        raise ValueError(f"Expected a world directory: {root!r}")

    result = {}
    for extension in FORMATS:
        folder = root / extension
        if folder.is_symlink() or not folder.is_dir():
            raise ValueError(f"Expected a format directory: {folder!r}")

        index = read_bytes(folder / "index")
        result[f"{extension}/index"] = fingerprint(index, indexed=True)
        tokens = index.decode("ascii").split()
        if not tokens or tokens[-1] != "$":
            raise ValueError(f"Missing final $ in {extension}/index")

        names = set(tokens[:-1])
        if len(names) != len(tokens) - 1:
            raise ValueError(f"Duplicate entry in {extension}/index")

        for name in names:
            if not re.fullmatch(r"[a-zA-Z0-9_-]+\." + extension, name):
                raise ValueError(f"Invalid filename in {extension}/index: {name!r}")

        if not names:
            raise ValueError(f"Empty index for {extension}")

        present = (path.name for path in folder.iterdir())
        records = names.union(name for name in present if name.endswith(f".{extension}"))
        record_names = sorted(records)
        for name in record_names:
            content = read_bytes(folder / name)
            result[f"{extension}/{name}"] = fingerprint(content, indexed=name in names)

    return result


def render(records: Inventory) -> str:
    """Return records as JSON, sorted, with one line per file."""
    names = sorted(records)
    lines = [f"  {json.dumps(name)}: {json.dumps(records[name], sort_keys=True)}" for name in names]
    return "{\n" + ",\n".join(lines) + "\n}\n"


def verify(records: Inventory, manifest: Path) -> None:
    """Raise ValueError naming each file that was added, removed or changed since manifest."""
    content = read_bytes(manifest)
    expected = json.loads(content)
    if not isinstance(expected, dict):
        raise ValueError("Expected a world inventory object")

    changed = sorted(name for name in records.keys() | expected.keys()
                     if name not in records or records[name] != expected.get(name))
    if changed:
        names = ", ".join(json.dumps(name) for name in changed)
        raise ValueError("World inputs changed: " + names)


def main() -> int:
    """Print an inventory or verify one, and return the exit status: 1 for a bad input."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--world", type=Path, default=TEST_WORLD,
                        help="offline world directory (defaults to public fixtures)")
    parser.add_argument("--verify", type=Path,
                        help="compare against this inventory instead of printing JSON")
    arguments = parser.parse_args()
    try:
        records = inventory(arguments.world)
        if arguments.verify is None:
            content = render(records)
            sys.stdout.write(content)
        else:
            verify(records, arguments.verify)
            unlisted = sum(not record["indexed"] for record in records.values())
            print(f"Verified {len(records) - len(FORMATS)} records and {len(FORMATS)} indexes "
                  f"(outside the indexes: {unlisted})")
    except (OSError, ValueError) as error:
        print(error, file=sys.stderr)
        return 1

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
