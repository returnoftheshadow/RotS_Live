"""Run the merged Jammy i386 fixture CLI against private, disposable account roots.

Usage: python3 tests/rotstool_fixture_smoke.py build-3f/bin/rotstool
The fixed seed values characterize the legacy glibc random stream.
"""

from __future__ import annotations

import argparse
import json
from pathlib import Path
import re
import subprocess
import tempfile
import time


# The order intentionally differs from alphabetical order for both characters and skills.
SPEC = """{
  "account": {"email": "probe@example.com", "password": "Fixture1pass"},
  "characters": [
    {"name": "Zelora", "race": "human", "sex": "female", "class": "wizard",
     "level": 10, "load_room": 1101, "skills": {"travelling": 7, "magic_missile": 5, "stealth": 2}},
    {"name": "Borin", "race": "human", "sex": "male", "class": "warrior",
     "level": 12, "load_room": 1101, "set": {"hit": 20}}
  ]
}"""
# Relative account bucket and directory used in the CLI report.
ACCOUNT = Path("accounts/P-T/probe@example.com")
# The timestamp comes from the logger rather than the command's output stream.
GENERATED_SEED = re.compile(
    r"^.{19} :: Random numbers seeded with (\d+); start with --random-seed \1 to repeat them\.$"
)


def _invoke(tool: Path, work: Path, *options: str) -> subprocess.CompletedProcess[str]:
    """Run from outside the target, with a decoy lib that must stay untouched."""
    decoy = work / "lib"
    decoy.mkdir(exist_ok=True)
    result = subprocess.run(
        [tool, "fixtures", "write", "--lib", "target", "input.json", *options],
        cwd=work,
        text=True,
        capture_output=True,
        timeout=30,
        check=False,
    )
    assert not list(decoy.iterdir()), "The default lib received files"
    assert "Fixture1pass" not in result.stdout + result.stderr, "The password reached a command stream"
    return result


def _fixture(tool: Path, work: Path, seed: str | None) -> tuple[str, list[str], list[dict]]:
    """Return the effective seed, ordered skill reports and records with only wall times removed."""
    target = work / "target"
    target.mkdir(parents=True)
    (work / "input.json").write_text(SPEC, encoding="utf-8")
    options = ["--verbose", "--verbose"]
    if seed is not None:
        options.append(f"--random-seed={seed}")
    started = time.time()
    before = int(started)
    result = _invoke(tool, work, *options)
    finished = time.time()
    after = int(finished)
    assert result.returncode == 0, result.stderr
    first_line = result.stderr.splitlines()[0]
    if seed is None:
        generated = GENERATED_SEED.fullmatch(first_line)
        assert generated, first_line
        seed = generated.group(1)
    else:
        assert first_line[19:] == f" :: Random numbers seeded with {seed} from --random-seed.", first_line

    rows = result.stdout.splitlines()
    assert len(rows) == 5 and result.stdout.endswith("\n"), rows
    characters = []
    for name, number, row in (("Zelora", 9000001, rows[0]), ("Borin", 9000002, rows[-1])):
        path = target / ACCOUNT / f"{name.lower()}.character.json"
        assert row == f"{name}\t{number}\t{path}", row
        document = path.read_bytes()
        character = json.loads(document)
        assert character["identity"]["idnum"] == number
        assert character["character_name"] == name
        timers = character["timers"]
        for field in ("birth", "last_logon"):
            assert before <= timers.pop(field) <= after, (name, field)
        assert 0 <= timers.pop("played_seconds") <= after - before, name
        characters.append(character)
    return seed, rows[1:-1], characters


def _check_failure(tool: Path, work: Path, spec: str, reason: str | re.Pattern[str]) -> None:
    """A refusal on the second character must never report the first as written."""
    target = work / "target"
    account_parent = target / ACCOUNT.parent
    account_parent.mkdir(parents=True)
    sentinel = account_parent / "sibling.txt"
    sentinel.write_bytes(b"preserve me")
    (work / "input.json").write_text(spec, encoding="utf-8")
    result = _invoke(tool, work, "--random-seed=23")
    assert result.returncode == 1 and result.stdout == ""
    diagnostic = result.stderr.splitlines()[-1]
    prefix = "rotstool fixtures write: "
    assert diagnostic.startswith(prefix), result.stderr
    message = diagnostic[len(prefix):]
    if isinstance(reason, str):
        assert message == reason, result.stderr
    else:
        assert reason.fullmatch(message), result.stderr
    assert list(account_parent.iterdir()) == [sentinel]
    assert sentinel.read_bytes() == b"preserve me"
    assert not [path for path in target.rglob("*") if path.is_file() and path != sentinel]


def main() -> None:
    """Check fixed and generated seeds, the two output streams and late rollback."""
    if not __debug__:
        raise RuntimeError("Run with Python assertions enabled")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("rotstool", type=Path)
    parser.add_argument(
        "--portable-random", action="store_true", help="omit glibc-specific rolls on other C libraries"
    )
    parser.add_argument(
        "--readback-tool", type=Path, help="test-only executable linked with rotstool_readback_failure.cpp"
    )
    arguments = parser.parse_args()
    tool = arguments.rotstool.resolve(strict=True)
    with tempfile.TemporaryDirectory(prefix="rotstool-fixture-") as directory:
        root = Path(directory).resolve()
        _, rows, characters = _fixture(tool, root / "fixed", "23")
        skills = [row.rpartition("\t") for row in rows]
        assert [skill[0] for skill in skills] == [
            "Zelora\ttravelling\t7",
            "Zelora\tmagic missile\t5",
            "Zelora\tstealth\t2",
        ], rows
        knowledge = [skill[2] for skill in skills]
        assert all(value.isdecimal() for value in knowledge), rows
        if not arguments.portable_random:
            assert knowledge == ["24", "101", "10"], rows
            assert characters[0]["abilities"]["temporary"]["hit"] == 67
        assert characters[1]["abilities"]["temporary"]["hit"] == 20

        generated = _fixture(tool, root / "clock", None)
        replay = _fixture(tool, root / "replay", generated[0])
        assert generated == replay, "The advertised seed did not reproduce both character records and skill rows"

        duplicate = SPEC.replace('"Borin"', '"zElora"')
        _check_failure(
            tool,
            root / "duplicate",
            duplicate,
            "characters[1]: 'name': 'zElora' is already the name of another character in the spec, regardless of case.",
        )
        hostile = SPEC.replace('"Borin"', r'"Bo\u001b[2J\nrin"')
        escaped = re.compile(r"characters\[1\]: 'name': .*Bo\\x1b\[2J\\x0arin.*")
        _check_failure(tool, root / "hostile", hostile, escaped)
        excessive_hit = SPEC.replace('"hit": 20', '"hit": 32767')
        maximum = r"[0-9]+" if arguments.portable_random else "166"
        refusal = re.compile(
            rf"validate \(hit\): Borin's hit 32767 is above its maximum of {maximum}\."
        )
        _check_failure(tool, root / "late", excessive_hit, refusal)

        if arguments.readback_tool is not None:
            fault_tool = arguments.readback_tool.resolve(strict=True)
            assert tool != fault_tool, "The failure probe must be a separate executable"
            _check_failure(
                fault_tool,
                root / "reopen",
                SPEC,
                "verify (character #2): Could not read back objects file.",
            )
            print("Readback rollback check passed")
    print("Fixture CLI checks passed")


if __name__ == "__main__":
    main()
