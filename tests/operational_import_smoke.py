"""Exercise the real rotstool importers against disposable, synthetic Jammy snapshots."""

from __future__ import annotations

import argparse
import ctypes
import os
from collections.abc import Iterator
from contextlib import contextmanager
from pathlib import Path
import struct
import subprocess
import sys
import tempfile


# Source bytes use explicit little-endian widths, including ignored slot and pointer fields.
BOARD = (
    struct.pack("<ii", 2, 8)
    + struct.pack("<iiIiiii", 417, 2, 0x1234ABCD, 17, 100, 4, 12)
    + b"Two\0<raw>\n\r\xe9\r!\n\0"
    + struct.pack("<iiIiiii", 86, 5, 0xFEDCBA98, 31, -1, 14, 1)
    + b"Five & <more>\0\0"
)
# Explicit header and continuation layouts in 100-byte blocks.
HEADER = struct.Struct("<ii16s16si56s")
# Every data block begins with the next byte offset or a negative marker.
CONTINUATION = struct.Struct("<i96s")
# Bob's older letter links backwards to offset zero. The lower reused header is newer.
MAIL = (
    CONTINUATION.pack(-2, b"!")
    + HEADER.pack(-1, -2, b"Ada", b"bOB", 30, b"C")
    + HEADER.pack(-1, -2, b"Ada", b"Eve", 0, b"E")
    + HEADER.pack(-1, 0, b"Ada", b"Bob", -5, b"B")
    + CONTINUATION.pack(-3, b"PRIVATE_DELETED")
)
# Six historical rows with distinct levels, point changes and expiry dates. The last two store 0 for
# the killer and for the victim, which names no player.
KILL = struct.Struct("<iiiBB2xii")
# Preserve all rows in chronological order even if gameplay would expire them.
HISTORY = (
    KILL.pack(86400, 513, 42, 7, 1, 500, -100)
    + KILL.pack(0, 42, 513, 7, 1, 900, -200)
    + KILL.pack(345600, 42, 513, 0, 2, 300, -100)
    + KILL.pack(259200, 513, 42, 0, 2, 300, -100)
    + KILL.pack(345601, 0, 42, 12, 30, 480, -480)
    + KILL.pack(345602, 513, 0, 12, 30, 480, -480)
)
# Insert in reverse order on the second run to vary directory enumeration.
SOURCES = {
    "boards/general.boa": BOARD,
    "boards/general.index": b"PRIVATE_STALE",
    "boards/general.html": b"PRIVATE_STALE",
    "boards/mail.boa": b"PRIVATE_EXCLUDED",
    # Board leftovers the importer reports and skips without reading.
    "boards/mail.html": b"PRIVATE_EXCLUDED",
    "boards/mail.index": b"PRIVATE_EXCLUDED",
    "boards/immort.bak": BOARD + b"PRIVATE_BACKUP",
    "boards/mail_bugged.boa": b"PRIVATE_BUGGED",
    "boards/mail_bugged.html": b"PRIVATE_BUGGED",
    "boards/mail_bugged.index": b"PRIVATE_BUGGED",
    "misc/plrmail": MAIL,
    "misc/pklist": HISTORY,
    "misc/badsites": b"all Late 30 Ada\nnew Zebra 10 Eve\nselect Alpha 10 Bob\n",
}
# Literal expected bytes are independent of both JSON and projection implementations.
TITLE = b"<HTML>\n\r<BODY>\n\r<head>\n\r<title>News Board</title></head><br>\n\r"
# None identifies required directories, so unexpected empty directories also fail.
EXPECTED = {
    "boards": None,
    "mail": None,
    "boards/1104.json": (
        b'{"schema_version":1,"last_message":8,"entries":['
        b'{"message_number":2,"posted_at":100,"heading_hex":"54776f","body_hex":"3c7261773e0a0de90d210a","level":17},'
        b'{"message_number":5,"posted_at":-1,"heading_hex":"466976652026203c6d6f72653e","body_hex":"","level":31}]}'
    ),
    "boards/general.index": TITLE + (
        b'<A HREF="general.html#Message2">Message   2, Two</a><br>\n\r'
        b'<A HREF="general.html#Message5">Message   5, Five & <more></a><br>\n\r'
    ),
    "boards/general.html": TITLE + (
        b'<dt>News Board</dt><br><hr><br>'
        b'<b><u><A NAME="Message2">Message   2, Two</A></u></b><BR>'
        b'<raw><br>\xe9!<br><br><br>'
        b'<b><u><A NAME="Message5">Message   5, Five & <more></A></u></b><BR><br><br>'
    ),
    "mail/name-626f62.json": (
        b'{"schema_version":1,"entries":['
        b'{"sender_name_hex":"416461","recipient_name_hex":"426f62","sent_at":-5,"body_hex":"4221"},'
        b'{"sender_name_hex":"416461","recipient_name_hex":"624f42","sent_at":30,"body_hex":"43"}]}'
    ),
    "mail/name-657665.json": (
        b'{"schema_version":1,"entries":['
        b'{"sender_name_hex":"416461","recipient_name_hex":"457665","sent_at":0,"body_hex":"45"}]}'
    ),
    "pklist.json": (
        b'{"schema_version":1,"entries":['
        b'{"killer":42,"victim":513,"occurred_at":0,"killer_level":7,"victim_level":1,"killer_points":900,"victim_points":-200},'
        b'{"killer":513,"victim":42,"occurred_at":86400,"killer_level":7,"victim_level":1,"killer_points":500,"victim_points":-100},'
        b'{"killer":513,"victim":42,"occurred_at":259200,"killer_level":0,"victim_level":2,"killer_points":300,"victim_points":-100},'
        b'{"killer":42,"victim":513,"occurred_at":345600,"killer_level":0,"victim_level":2,"killer_points":300,"victim_points":-100},'
        b'{"victim":42,"occurred_at":345601,"killer_level":12,"victim_level":30,"killer_points":480,"victim_points":-480},'
        b'{"killer":513,"occurred_at":345602,"killer_level":12,"victim_level":30,"killer_points":480,"victim_points":-480}]}'
    ),
    "badsites.json": (
        b'{"schema_version":1,"entries":['
        b'{"site_hex":"5a65627261","actor_hex":"457665","level":1,"created_at":10},'
        b'{"site_hex":"416c706861","actor_hex":"426f62","level":2,"created_at":10},'
        b'{"site_hex":"4c617465","actor_hex":"416461","level":3,"created_at":30}]}'
    ),
}


def contents(root: Path) -> dict[str, bytes | None]:
    """Reopen all regular files and record every path beneath a physical root."""
    assert root.is_dir() and not root.is_symlink(), "root missing or replaced"
    result = {}
    for path in root.rglob("*"):
        assert not path.is_symlink(), "unexpected symlink"
        assert path.is_dir() or path.is_file(), "unexpected special file"
        relative = path.relative_to(root)
        result[relative.as_posix()] = None if path.is_dir() else path.read_bytes()
    return result


# Inputs the importer must never open: an unused misc file and every skipped or excluded board file.
UNREAD = (
    "misc/crimelist",
    "boards/mail.boa",
    "boards/mail.html",
    "boards/mail.index",
    "boards/immort.bak",
    "boards/mail_bugged.boa",
    "boards/mail_bugged.html",
    "boards/mail_bugged.index",
)


@contextmanager
def forbid_open(paths: list[Path]) -> Iterator[None]:
    """Verify Linux open detection with a control read of each file, then watch the importer only."""
    present = [path for path in paths if path.exists()]
    if not present:
        yield
        return

    if sys.platform != "linux":
        print("Skipping Linux inotify check for unread files")
        yield
        return

    libc = ctypes.CDLL(None, use_errno=True)
    descriptor = libc.inotify_init1(os.O_CLOEXEC | os.O_NONBLOCK)
    assert descriptor >= 0, "inotify initialization failed"
    with os.fdopen(descriptor, "rb", buffering=0) as events:
        open_mask = 0x20  # IN_OPEN
        for path in present:
            encoded = os.fsencode(path)
            watch = libc.inotify_add_watch(descriptor, encoded, open_mask)
            assert watch >= 0, "cannot watch an unread file"
            path.read_bytes()
            assert bool(events.read(4096)), "control read escaped detection"
        yield
        assert not events.read(4096), "import opened an unread file"


def invoke(tool: Path, source: Path, destination: Path, expected_exit: int) -> bytes:
    """Run a fresh process, guard both trees and check diagnostics for private data."""
    command = [tool, "operational", "import", "--producer", "jammy-i386",
               "--source", source, "--destination", destination]
    before = contents(source)
    previous = contents(destination)
    with forbid_open([source / name for name in UNREAD]):
        result = subprocess.run(command, cwd=source.parent, capture_output=True, timeout=180)

    assert contents(source) == before, "source changed"
    if expected_exit:
        assert contents(destination) == previous, "refusal changed destination"

    report = result.stdout + result.stderr
    for marker in (b"PRIVATE_", b"Zebra", b"626f62", b"657665", os.fsencode(source.parent)):
        assert marker not in report, "private data in importer report"

    assert result.returncode == expected_exit, f"expected {expected_exit}, got {result.returncode}"
    assert f"exit={expected_exit} ".encode() in result.stdout, "missing exit summary"
    if expected_exit == 0:
        assert b"publication=complete cleanup=clean verification=passed" in result.stdout
    else:
        assert b"publication=none cleanup=clean verification=not_run" in result.stdout

    return report


def mixed(tool: Path, root: Path) -> None:
    """Verify exact artifacts, fresh-root repeatability, replay refusal and bad final input."""
    entries = SOURCES.items()
    variants = (("plain", entries), ("extra", reversed(entries)))
    for label, items in variants:
        source = root / f"{label}-input"
        destination = root / f"{label}-output"
        destination.mkdir(mode=0o700)
        for name, data in items:
            path = source / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(data)

        if label == "extra":
            (source / "misc/crimelist").write_bytes(b"PRIVATE_UNUSED")

        report = invoke(tool, source, destination, 0)
        assert b"posts=2 letters=3 kills=6 bans=3" in report, "wrong record counts"
        skips = b"".join(
            b"SKIP boards file=boards/" + name + b" reason=" + reason + b"\n"
            for name, reason in (
                (b"mail.boa", b"EXCLUDED"),
                (b"mail.html", b"EXCLUDED"),
                (b"mail.index", b"EXCLUDED"),
                (b"immort.bak", b"UNCATALOGUED_BOARD_FILE"),
                (b"mail_bugged.boa", b"UNCATALOGUED_BOARD_FILE"),
                (b"mail_bugged.html", b"UNCATALOGUED_BOARD_FILE"),
                (b"mail_bugged.index", b"UNCATALOGUED_BOARD_FILE"),
            )
        )
        assert skips in report, "wrong skipped board notices"
        assert b" drafts=0 ignored_blocks=0 skipped_files=4\n" in report, "wrong skipped file count"
        assert b" kills_without_player_killer=1 kills_without_victim=1 " in report, "wrong count of absent players"
        assert report.count(b"reason=ABSENT") == 23, "wrong absent board count"
        actual = contents(destination)
        assert actual.keys() == EXPECTED.keys(), "wrong output inventory"
        for name, data in EXPECTED.items():
            assert actual[name] == data, f"wrong bytes in {name}"

        invoke(tool, source, destination, 1)
        rejected = root / f"{label}-rejected"
        rejected.mkdir(mode=0o700)
        refused_files(tool, source, rejected)
        with (source / "misc/badsites").open("ab") as bans:
            bans.write(b"bad PRIVATE_SITE 4 PRIVATE_NAME\n")

        invalid = invoke(tool, source, rejected, 1)
        assert b"group=4" in invalid and b"UNKNOWN_BAN_LEVEL" in invalid, "bad ban not located"

        # The third victim starts at byte 56. Both independent errors must survive.
        history = bytearray(HISTORY)
        struct.pack_into("<i", history, 56, -1)
        (source / "misc/pklist").write_bytes(history)
        combined = invoke(tool, source, rejected, 1)
        assert b"row=3 byte=56 field=victim reason=NEGATIVE_ID" in combined
        assert b"group=4" in combined and b"UNKNOWN_BAN_LEVEL" in combined

        (source / "misc/badsites").write_bytes(b"all " + b"x" * 51 + b" 5 Ada\n")
        oversized = invoke(tool, source, rejected, 1)
        assert b"field=site limit_bytes=50 reason=LIMIT" in oversized
        assert b"kills_errors=1 bans_errors=1" in oversized


def refused_files(tool: Path, source: Path, destination: Path) -> None:
    """Verify the report names each refused input by its escaped snapshot path and never prints its contents."""
    # No catalogued immort.boa exists here, so a case-insensitive volume cannot merge the two.
    variant = source / "boards/Immort.boa"
    variant.write_bytes(b"PRIVATE_VARIANT")
    report = invoke(tool, source, destination, 1)
    variant.unlink()
    assert b"ERROR source boards file=boards/Immort.boa reason=BOARD_NAME_CASE_MISMATCH\n" in report
    lines = report.splitlines()
    summary = next(line for line in lines if line.startswith(b"exit="))
    assert b"file=" not in summary, "summary names a file"

    if os.name != "posix":
        return

    # ESC, a space and a UTF-8 letter must not reach the terminal unescaped.
    hostile = source / os.fsdecode(b"boards/odd\x1b[2J \xc3\xa9.boa")
    hostile.write_bytes(b"PRIVATE_HOSTILE")
    report = invoke(tool, source, destination, 1)
    hostile.unlink()
    assert b"file=boards/odd\\x1b[2J\\x20\\xc3\\xa9.boa child=" in report, "hostile name not escaped"
    assert b"\x1b" not in report, "raw control byte in importer report"


def unknown_mail_block(tool: Path, root: Path) -> None:
    """Skip an unlinked block with an unknown tag, as the server does, but refuse a link to it."""
    # A deleted then last marker written big-endian by an old host, then private text.
    relic = struct.pack(">ii", -3, -2) + b"PRIVATE_RELIC".ljust(92, b"\0")
    letter = HEADER.pack(-1, -2, b"Ada", b"Bob", 42, b"Hi")
    with limit_case(root) as (source, destination):
        (source / "misc/plrmail").write_bytes(relic + letter)
        report = invoke(tool, source, destination, 0)
        assert b"letters=1 " in report and b" ignored_blocks=1 skipped_files=0\n" in report, "relic not counted"
        assert report.count(b"WARN ") == 1, "wrong warning count"
        assert b"WARN mail file=misc/plrmail block=0 reason=UNKNOWN_BLOCK_IGNORED\n" in report, "relic not located"

        linked = HEADER.pack(-1, 100, b"Ada", b"Bob", 42, b"Hi")
        (source / "misc/plrmail").write_bytes(linked + relic)
        refused = source.parent / "linked"
        refused.mkdir(mode=0o700)
        report = invoke(tool, source, refused, 1)
        assert b"ERROR validate mail file=misc/plrmail byte=0 block=100 field=mail_link reason=INVALID_VALUE" in report, "link not refused"
        assert b"WARN " not in report, "linked relic reported as skipped"


def run_with_closed_pipes(command: list[str | Path]) -> int:
    """Run a command whose output has no reader from the start, and return its exit code."""
    reader, writer = os.pipe()
    os.close(reader)
    with os.fdopen(writer, "wb") as pipe:
        return subprocess.run(command, stdout=pipe, stderr=pipe, timeout=90).returncode


def closed_pipe(tool: Path, root: Path) -> None:
    """Close both report readers before importing. The publication exit must survive."""
    if os.name != "posix":
        return

    source = root / "pipe-input"
    for name, data in SOURCES.items():
        path = source / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
    destination = root / "closed-pipe"
    destination.mkdir(mode=0o700)
    command = [tool, "operational", "import", "--producer", "jammy-i386",
               "--source", source, "--destination", destination]
    code = run_with_closed_pipes(command)
    assert code == 0, f"closed pipe changed exit to {code}"
    assert contents(destination) == EXPECTED


def closed_pipe_players(tool: Path, root: Path) -> None:
    """Close both report readers before a player import that publishes one character and holds one."""
    if os.name != "posix":
        return

    source = root / "players-pipe-input"
    for folder in ("players", "plrobjs"):
        for letters in ("A-E", "F-J", "K-O", "P-T", "U-Z"):
            (source / folder / letters).mkdir(parents=True)
    players = {
        "players/F-J/frodo.20.1.42.1700000000.0": (b"Frodo", b"42"),
        "players/A-E/bilbo.20.1.43.1700000000.0": (b"Bilbo", b"43"),
    }
    for name, (character, number) in players.items():
        path = source / name
        path.write_bytes(b"#player\nversion     1\nname        " + character
                         + b"\nlevel       20\nidnum       " + number + b"\nend\n")
    damaged = source / "plrobjs/A-E/bilbo.obj"
    damaged.write_bytes(b"damaged")
    destination = root / "players-closed-pipe"
    destination.mkdir(mode=0o700)
    command = [tool, "players", "import", "--producer", "jammy-i386",
               "--source", source, "--destination", destination,
               "--without", "accounts", "--without", "exploits", "--accept-held", "1"]
    code = run_with_closed_pipes(command)
    published = {name for name, data in contents(destination).items() if data is not None}
    assert "unclaimed/F-J/frodo.character.json" in published, f"nothing published: {published}"
    assert code == 0, f"closed pipe changed the player import's exit to {code}"


def large(tool: Path, root: Path) -> None:
    """Verify readback above the legacy file ceiling for 30,000 two-block letters."""
    source = root / "large-input"
    destination = root / "large-output"
    destination.mkdir(mode=0o700)
    (source / "boards").mkdir(parents=True)
    misc = source / "misc"
    misc.mkdir()
    (misc / "pklist").touch()
    (misc / "badsites").touch()
    continuation = CONTINUATION.pack(-2, b"a" * 95)
    with (misc / "plrmail").open("wb") as mail:
        for offset in range(100, 6_000_000, 200):
            header = HEADER.pack(-1, offset, b"Ada", b"Bob", 42, b"a" * 55)
            mail.write(header)
            mail.write(continuation)

    report = invoke(tool, source, destination, 0)
    assert b"letters=30000 " in report, "wrong large mailbox count"
    entry = (b'{"sender_name_hex":"416461","recipient_name_hex":"426f62",'
             b'"sent_at":42,"body_hex":"' + b"61" * 150 + b'"}')
    expected = b'{"schema_version":1,"entries":[' + b",".join([entry] * 30_000) + b"]}"
    assert len(expected) == 11_580_032, "wrong large fixture size"
    actual = (destination / "mail/name-626f62.json").read_bytes()
    assert actual == expected, "large mailbox did not round-trip"


@contextmanager
def limit_case(root: Path) -> Iterator[tuple[Path, Path]]:
    """Isolate each boundary case and release large files before starting the next."""
    with tempfile.TemporaryDirectory(dir=root) as folder:
        scratch = Path(folder)
        source = scratch / "input"
        destination = scratch / "exact"
        destination.mkdir(mode=0o700)
        (source / "boards").mkdir(parents=True)
        misc = source / "misc"
        misc.mkdir()
        for name in ("plrmail", "pklist", "badsites"):
            (misc / name).touch()
        yield source, destination


def refuse_excess(tool: Path, source: Path, reason: bytes) -> None:
    """Require the intended preflight refusal against a new, still-empty destination."""
    destination = source.parent / "excess"
    destination.mkdir(mode=0o700)
    report = invoke(tool, source, destination, 1)
    assert reason in report and b"scan=incomplete errors=1 " in report, reason
    assert not contents(destination)


def input_limit(tool: Path, root: Path) -> None:
    """Cross the aggregate input budget while every individual source still fits."""
    with limit_case(root) as (source, destination):
        general = struct.pack("<9i", 1, 1, 0, 1, 0, 1, 1, 1, 72) + b"\0" + b"x" * 71 + b"\0"
        assert len(general) == 109
        (source / "boards/general.boa").write_bytes(general)
        deleted = CONTINUATION.pack(-3, b"")
        (source / "misc/plrmail").write_bytes(deleted * 83_885)
        bans = source / "misc/badsites"
        bans.write_bytes(b" " * 8_388_607)
        assert sum(path.stat().st_size for path in source.rglob("*") if path.is_file()) == 16 << 20
        report = invoke(tool, source, destination, 0)
        assert b"posts=1 letters=0 kills=0 bans=0" in report
        with bans.open("ab") as output:
            output.write(b" ")

        refuse_excess(tool, source, b"operation=read_limit limit_bytes=8388607")


def record_limit(tool: Path, root: Path) -> None:
    """Add one valid letter to two full 32,768-entry collections."""
    with limit_case(root) as (source, destination):
        row = KILL.pack(1, 513, 42, 7, 1, 50, -20)
        (source / "misc/pklist").write_bytes(row * 32_768)
        (source / "misc/badsites").write_bytes(b"all Late 30 Ada\n" * 32_768)
        report = invoke(tool, source, destination, 0)
        assert b"posts=0 letters=0 kills=32768 bans=32768" in report
        letter = HEADER.pack(-1, -2, b"Ada", b"Bob", 42, b"Hi")
        (source / "misc/plrmail").write_bytes(letter)
        refuse_excess(tool, source, b"limit_records=65536 reason=TOTAL_RECORD_LIMIT")


def child_limit(tool: Path, root: Path) -> None:
    """Count unrelated files alongside the two required top-level directories."""
    with limit_case(root) as (source, destination):
        for index in range(4094):
            (source / f"extra-{index}").touch()

        invoke(tool, source, destination, 0)
        (source / "extra-last").touch()
        refuse_excess(tool, source, b"child=4097 operation=list_limit limit_children=4096")


# Each selected board accepts 100 posts. Titles and link targets contribute to export sizes.
OUTPUT_BOARDS = {
    "boa12": "Mobile board", "boa11": "Object board", "objects": "Zone assignment Board",
    "zones": "Whitie mortal Board", "mob": "Zone planning Board", "shaping": "Creepy Bug Board",
    "immort": "Immortal Board", "dim": "Dim's Board", "general": "News Board",
    "boa13": "Uruk Board", "boa14": "Flame Board", "boa15": "New World board",
    "boa16": "East board", "boa17": "Bright ideas Board", "boa18": "Prami Help Board",
    "lightic": "Light Races IC Board", "darkic": "Evil Races IC Board", "seether": "Seether's Board",
    "orcboard": "Orcish bulletin board", "cheaters": "Cheater board", "magiboard": "Magus bulletin board",
}


def board_overhead(name: str, title: str) -> int:
    """Count ASCII framing and both projections for 100 empty posts with one-digit dates."""
    prefix = f"<HTML>\n\r<BODY>\n\r<head>\n\r<title>{title}</title></head><br>\n\r"
    total = 2 * len(prefix) + len(f"<dt>{title}</dt><br><hr><br>")
    total += len('{"schema_version":1,"last_message":100,"entries":[]}') + 99
    for number in range(1, 101):
        total += len(f'{{"message_number":{number},"posted_at":1,"heading_hex":"","body_hex":"","level":1}}')
        total += len(f'<A HREF="{name}.html#Message{number}">Message {number:3}, </a><br>\n\r')
        total += len(f'<b><u><A NAME="Message{number}">Message {number:3}, </A></u></b><BR><br><br>')
    return total


def output_limit(tool: Path, root: Path) -> None:
    """Reach 48 MiB exactly, then add one sign byte to the first JSON date."""
    empty_lists = 2 * len('{"schema_version":1,"entries":[]}')
    overhead = sum(board_overhead(name, title) for name, title in OUTPUT_BOARDS.items())
    # Every body byte adds two hex digits and one HTML byte. LF expands by another three.
    body_bytes = len(OUTPUT_BOARDS) * 100 * 4096
    available = (48 << 20) - empty_lists - overhead - body_bytes * 3
    line_feeds, extra_digits = divmod(available, 3)
    assert 0 <= line_feeds <= body_bytes
    first_date = 10 ** extra_digits
    counter = struct.pack("<ii", 100, 100)
    with limit_case(root) as (source, destination):
        for name in OUTPUT_BOARDS:
            with (source / f"boards/{name}.boa").open("wb") as board:
                board.write(counter)
                for number in range(1, 101):
                    date = first_date if name == "general" and number == 1 else 1
                    count = min(line_feeds, 4096)
                    line_feeds -= count
                    header = struct.pack("<7i", 0, number, 0, 1, date, 1, 4097)
                    board.write(header + b"\0" + b"\n" * count + b"x" * (4096 - count) + b"\0")

        assert line_feeds == 0
        report = invoke(tool, source, destination, 0)
        assert b"posts=2100 letters=0 kills=0 bans=0" in report
        files = [path for path in destination.rglob("*") if path.is_file()]
        assert len(files) == 65
        assert sum(path.stat().st_size for path in files) == 48 << 20
        with (source / "boards/general.boa").open("r+b") as board:
            board.seek(8 + 16)
            negative_date = struct.pack("<i", -first_date)
            board.write(negative_date)

        refuse_excess(tool, source, b"limit_bytes=50331648 reason=TOTAL_OUTPUT_LIMIT")


def main() -> None:
    """Run the checks with only the supplied executable and fresh private directories."""
    if not __debug__:
        raise RuntimeError("Run this smoke test with Python assertions enabled")

    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("rotstool", type=Path)
    parser.add_argument("--large", action="store_true", help="also test large mail and aggregate limits")
    arguments = parser.parse_args()
    tool = arguments.rotstool.resolve(strict=True)
    with tempfile.TemporaryDirectory(prefix="rots-import-") as temporary:
        scratch = Path(temporary)
        root = scratch.resolve()
        mixed(tool, root)
        unknown_mail_block(tool, root)
        closed_pipe(tool, root)
        closed_pipe_players(tool, root)
        if arguments.large:
            input_limit(tool, root)
            record_limit(tool, root)
            child_limit(tool, root)
            output_limit(tool, root)
            large(tool, root)

    if sys.platform == "linux":
        import resource

        usage = resource.getrusage(resource.RUSAGE_CHILDREN)
        print("Peak child RSS (KiB)", usage.ru_maxrss)

    print("Operational import smoke checks passed")


if __name__ == "__main__":
    main()
