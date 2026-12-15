"""Fingerprint local world inputs without rewriting or decoding the records."""

from __future__ import annotations

import argparse
import hashlib
import json
import re
import sys
from pathlib import Path

# Indexes consumed by the legacy boot loaders.
FORMATS = ("wld", "mob", "obj", "zon", "shp", "scr", "mdl")
# Public test data, kept separate from the operator's private world.
TESTS = Path(__file__).resolve().parents[1] / "tests"
TEST_WORLD = TESTS / "integration/world"
SHOP_SAMPLE = TESTS / "fixtures/persistence/sample.shp"
FIXTURE_MANIFEST = TESTS / "fixtures/persistence/world-v1.json"

# Each relative filename maps to a byte fingerprint and its index membership.
Inventory = dict[str, dict[str, object]]


def read_bytes(path: Path) -> bytes:
    """Reject missing, redirected and empty inputs before reading a fingerprint."""
    if path.is_symlink() or not path.is_file():
        raise ValueError(f"Expected a regular file: {path!r}")
    content = path.read_bytes()
    if not content:
        raise ValueError(f"Empty world file: {path!r}")
    return content


def fingerprint(content: bytes, *, indexed: bool) -> dict[str, object]:
    """Include original line endings, trailing spaces and non-UTF-8 bytes."""
    return {"bytes": len(content), "sha256": hashlib.sha256(content).hexdigest(), "indexed": indexed}


def inventory(root: Path, *, supplement: Path | None = None) -> Inventory:
    """Record all seven indexes and their sibling records, including unlisted ones."""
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
        if not names and not (extension == "shp" and supplement is not None):
            raise ValueError(f"Empty index for {extension}")
        records = names.union(path.name for path in folder.iterdir() if path.name.endswith(f".{extension}"))
        for name in sorted(records):
            result[f"{extension}/{name}"] = fingerprint(read_bytes(folder / name), indexed=name in names)

    # The test world's shop index intentionally has no entries. Never inject a
    # sample into its boot sequence or into a private world's inventory.
    if supplement is not None:
        result["fixtures/sample.shp"] = fingerprint(read_bytes(supplement), indexed=False)
    return result


def render(records: Inventory) -> str:
    """Write stable JSON with one reviewable line per file."""
    lines = [f"  {json.dumps(name)}: {json.dumps(records[name], sort_keys=True)}" for name in sorted(records)]
    return "{\n" + ",\n".join(lines) + "\n}\n"


def verify(records: Inventory, manifest: Path) -> None:
    """Reject additions, removals, changed bytes and changed index membership."""
    expected = json.loads(read_bytes(manifest))
    if not isinstance(expected, dict):
        raise ValueError("Expected a world inventory object")
    changed = sorted(name for name in records.keys() | expected.keys()
                     if name not in records or records[name] != expected.get(name))
    if changed:
        raise ValueError("World inputs changed: " + ", ".join(json.dumps(name) for name in changed))


def main() -> int:
    """Print an inventory to stdout or verify one against an existing snapshot."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--world", type=Path, help="offline world directory (defaults to public fixtures)")
    parser.add_argument("--verify", type=Path, help="compare against this inventory instead of printing JSON")
    args = parser.parse_args()
    try:
        if args.world is None:
            records = inventory(TEST_WORLD, supplement=SHOP_SAMPLE)
        else:
            records = inventory(args.world)
        if args.verify is None:
            sys.stdout.write(render(records))
        else:
            verify(records, args.verify)
            unlisted = sum(not record["indexed"] for record in records.values())
            print(f"Verified {len(records) - len(FORMATS)} records and {len(FORMATS)} indexes "
                  f"(outside the indexes: {unlisted})")
    except (OSError, ValueError) as error:
        print(error, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
