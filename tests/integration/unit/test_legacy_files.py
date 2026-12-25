"""Unit tests for rots_harness.legacy_files: the old formats' bytes and folders."""

from __future__ import annotations

import struct
from pathlib import Path

import pytest

from rots_harness import legacy_files, world
from rots_harness.legacy_files import (
    EXPLOIT_NOTE,
    LEGACY_FILE_MTIME,
    LegacyCharacter,
    LegacyExploit,
    LegacyItem,
    letter_folder,
    obfuscated_password,
    write_legacy_character,
)
from rots_harness.saved_files import CARRIED_WEAR_POSITION

# Where the repository keeps the game's headers.
SOURCE_DIRECTORY = Path(__file__).resolve().parents[3] / "src"
# The bytes of the server's 32-bit struct rent_info.
RENT_HEADER_SIZE = 48
# The bytes of the server's 32-bit struct obj_file_elem.
OBJECT_SIZE = 56
# The bytes of the server's 32-bit struct exploit_record.
EXPLOIT_SIZE = 80
# A character with one object, one alias and one history entry.
PACKER = LegacyCharacter(
    name="Testpacker",
    password="OldPw11",
    idnum=91000,
    level=20,
    load_room=world.ROOM_INN,
    gold=500,
    experience=1000,
    title="the Packer",
    description="A packer.",
    further_lines=("alignment   350",),
    items=(LegacyItem(world.OBJECT_LEATHER_BAG, weight=30, values=(3000, 0, -1, 0, 0)),),
    aliases=(("greet", "say hail"),),
    exploits=(LegacyExploit(EXPLOIT_NOTE, "Mon Jan  1 00:00:00 2024", victim_name="packed", victim_level=20),),
)


def test_the_records_have_the_servers_sizes() -> None:
    assert struct.calcsize(legacy_files.RENT_HEADER_FORMAT) == RENT_HEADER_SIZE
    assert struct.calcsize(legacy_files.OBJECT_FORMAT) == OBJECT_SIZE
    assert struct.calcsize(legacy_files.EXPLOIT_FORMAT) == EXPLOIT_SIZE


@pytest.mark.parametrize(
    ("header", "name"),
    [
        ("structs.h", "MAX_PWD_LENGTH"),
        ("structs.h", "RENT_CRASH"),
        ("structs.h", "DEPRECATED_ID_VALUE"),
        ("structs.h", "SENTINEL_ITEM_ID_VALUE"),
        ("db.h", "SAVE_VERSION"),
        ("db.h", "EXPLOIT_LEVEL"),
        ("db.h", "EXPLOIT_MOBDEATH"),
        ("db.h", "EXPLOIT_NOTE"),
    ],
)
def test_each_constant_is_the_headers(header: str, name: str) -> None:
    header_text = (SOURCE_DIRECTORY / header).read_text(encoding="latin-1")
    value = getattr(legacy_files, name)
    assert f" {name} = {value};" in header_text


def test_the_object_save_holds_the_header_objects_board_points_and_aliases_in_order() -> None:
    saved = PACKER.object_bytes()
    assert struct.unpack_from("<4i", saved) == (PACKER.last_logon, legacy_files.RENT_CRASH, 0, PACKER.gold)
    bag = struct.unpack_from(legacy_files.OBJECT_FORMAT, saved, RENT_HEADER_SIZE)
    assert bag[:6] == (legacy_files.DEPRECATED_ID_VALUE, 3000, 0, -1, 0, 0)
    assert (bag[-3], bag[-1]) == (CARRIED_WEAR_POSITION, world.OBJECT_LEATHER_BAG)
    end = struct.unpack_from(legacy_files.OBJECT_FORMAT, saved, RENT_HEADER_SIZE + OBJECT_SIZE)
    assert end[-1] == legacy_files.SENTINEL_ITEM_ID_VALUE
    aliases = saved[RENT_HEADER_SIZE + 2 * OBJECT_SIZE + struct.calcsize(legacy_files.BOARD_POINTS_FORMAT):]
    assert aliases == b"greet".ljust(20, b"\0") + struct.pack("<i", 8) + b"say hail" + b"\0" * 20


def test_the_player_file_ends_after_the_further_lines_and_hides_the_password() -> None:
    saved = PACKER.player_bytes()
    assert saved.startswith(b"#player\nversion     1\nname        Testpacker\n")
    assert saved.endswith(b"exp         1000\nalignment   350\nend\n")
    assert PACKER.password.encode("ascii") not in saved
    assert b"\npassword    " + obfuscated_password(PACKER.password) + b"\nhost" in saved


def test_an_obfuscated_password_is_ten_printable_bytes_of_the_first_ten_characters() -> None:
    stored = obfuscated_password("abcdefghijk")
    assert len(stored) == legacy_files.MAX_PWD_LENGTH
    assert all(byte >= ord(" ") for byte in stored)
    assert stored == obfuscated_password("abcdefghij")
    # encrypt_line: ((97 * 16 + 98 / 8) & 127) + 32.
    assert stored[0] == 60


@pytest.mark.parametrize(
    ("name", "folder"), [("aldor", "A-E"), ("Eve", "A-E"), ("Testpacker", "P-T"), ("zed", "U-Z"), ("9lives", "ZZZ")]
)
def test_letter_folder_files_a_name_by_its_first_letter(name: str, folder: str) -> None:
    assert letter_folder(name) == folder


def test_write_legacy_character_files_the_three_files_with_their_date(tmp_path: Path) -> None:
    paths, contents = write_legacy_character(tmp_path, PACKER)
    assert {kind: path.relative_to(tmp_path).as_posix() for kind, path in paths.items()} == {
        "player": f"players/P-T/testpacker.20.1.91000.{PACKER.last_logon}.0",
        "object": "plrobjs/P-T/testpacker.obj",
        "exploits": "exploits/P-T/testpacker.exploits",
    }
    assert {kind: path.read_bytes() for kind, path in paths.items()} == contents
    assert {int(path.stat().st_mtime) for path in paths.values()} == {LEGACY_FILE_MTIME}
