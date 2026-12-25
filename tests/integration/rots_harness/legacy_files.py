"""Writes characters in the game's old file formats, as the server wrote them before accounts.

An old character is a text player file in players/, a binary object save in plrobjs/ and a binary
history in exploits/, each under the letter folder of its name. The layouts are the 32-bit
server's structs, little-endian.
"""

from __future__ import annotations

import os
import struct
from dataclasses import dataclass
from pathlib import Path

from rots_harness.libbuilder import BUCKETS
from rots_harness.saved_files import CARRIED_WEAR_POSITION

# The modification time write_legacy_character gives each file, so a test can tell whether a copy
# kept it.
LEGACY_FILE_MTIME = 1700001234
# The version number in a player file (SAVE_VERSION, src/db.h).
SAVE_VERSION = 1
# The bytes a player file's obfuscated password holds (MAX_PWD_LENGTH, src/structs.h).
MAX_PWD_LENGTH = 10
# The rent code of a save made while the character played, which charges no rent (RENT_CRASH,
# src/structs.h).
RENT_CRASH = 1
# The first field of an object whose number is in the record's last field (DEPRECATED_ID_VALUE,
# src/structs.h).
DEPRECATED_ID_VALUE = -255
# The item number that ends the objects (SENTINEL_ITEM_ID_VALUE, src/structs.h).
SENTINEL_ITEM_ID_VALUE = -17
# The rent header (struct rent_info, src/structs.h): time, code, cost, gold and item count, then
# eight spare numbers.
RENT_HEADER_FORMAT = "<5i3h2x5i"
# One object (struct obj_file_elem, src/structs.h): the old number, five values, extra flags,
# weight, timer, bitvector, two affects of a location and a modifier, wear position, loader and
# number.
OBJECT_FORMAT = "<h5hiiiiB3xiB3xih2xii"
# The board points after the objects (MAX_MAXBOARD numbers, src/structs.h).
BOARD_POINTS_FORMAT = "<22h"
# The bytes an alias's keyword fills; an empty keyword ends the aliases (Crash_alias_save,
# src/objsave.cpp).
ALIAS_KEYWORD_LENGTH = 20
# One history entry (struct exploit_record, src/db.h): kind, time, victim's ID, victim's name,
# victim's level, killer's level and detail.
EXPLOIT_FORMAT = "<i30sh30s2xiii"
# The kind of a history entry for gaining a level (EXPLOIT_LEVEL, src/db.h).
EXPLOIT_LEVEL = 3
# The kind of a history entry for a death to a mob (EXPLOIT_MOBDEATH, src/db.h).
EXPLOIT_MOBDEATH = 6
# The kind of a history entry an immortal writes (EXPLOIT_NOTE, src/db.h).
EXPLOIT_NOTE = 10


@dataclass(frozen=True)
class LegacyItem:
    """One object in an old object save."""

    # The object's vnum.
    vnum: int
    # The object's weight.
    weight: int
    # Where it is worn, CARRIED_WEAR_POSITION when carried, and one more for each container it is
    # in; a container comes just before its contents.
    wear_position: int = CARRIED_WEAR_POSITION
    # The object's five values.
    values: tuple[int, int, int, int, int] = (0, 0, 0, 0, 0)
    # The hours until the object decays, or -1 for never.
    timer: int = -1

    def to_bytes(self) -> bytes:
        """Return the object's record, without flags, affects or a loader."""
        return struct.pack(
            OBJECT_FORMAT,
            DEPRECATED_ID_VALUE,
            *self.values,
            0,
            self.weight,
            self.timer,
            0,
            0,
            0,
            0,
            0,
            self.wear_position,
            0,
            self.vnum,
        )


@dataclass(frozen=True)
class LegacyExploit:
    """One entry in an old exploit history."""

    # What happened, such as EXPLOIT_LEVEL.
    kind: int
    # When, as ctime() writes it without its line end.
    time_text: str
    # The victim or killer's name, or a note's text.
    victim_name: str = ""
    # The victim's level.
    victim_level: int = 0
    # The kind's own number, such as the level gained.
    detail: int = 0

    def to_bytes(self) -> bytes:
        """Return the entry's record, without a victim's ID or a killer's level."""
        encoded_time = self.time_text.encode("ascii")
        encoded_name = self.victim_name.encode("ascii")
        return struct.pack(EXPLOIT_FORMAT, self.kind, encoded_time, 0, encoded_name, self.victim_level, 0, self.detail)


@dataclass(frozen=True)
class LegacyCharacter:
    """A character as the server's old files hold it."""

    # The character's name, which names its files in lower case.
    name: str
    # The character's own password, from before accounts.
    password: str
    # The player ID, in the player file and its name.
    idnum: int
    # The level. A boot can delete a character below level 20 that has not played for long
    # (build_player_index, src/db.cpp).
    level: int
    # The vnum of the room the character enters the game in.
    load_room: int
    # Coins carried.
    gold: int
    # Experience points.
    experience: int
    # The title shown after the name.
    title: str
    # The description, one line of text.
    description: str
    # The race's number; 1 is human.
    race: int = 1
    # When the character last played, as a Unix time.
    last_logon: int = 1700000500
    # Further lines of the player file, each a field name padded to 12 columns and its value.
    further_lines: tuple[str, ...] = ()
    # The objects worn and carried, in the order the save lists them.
    items: tuple[LegacyItem, ...] = ()
    # Each alias's keyword and command.
    aliases: tuple[tuple[str, str], ...] = ()
    # The exploit history, newest first.
    exploits: tuple[LegacyExploit, ...] = ()

    def player_file_name(self) -> str:
        """Return the versioned name the server gives the player file."""
        return f"{self.name.lower()}.{self.level}.{self.race}.{self.idnum}.{self.last_logon}.0"

    def player_bytes(self) -> bytes:
        """Return the text player file (write_player_text, src/db.cpp)."""
        lines_before_password = (
            "#player",
            f"version     {SAVE_VERSION}",
            f"name        {self.name}",
            "sex         1",
            "prof        0",
            f"race        {self.race}",
            "bodytype    1",
            f"level       {self.level}",
            "language    1",
            "birth       1700000000",
            "played      3600",
            "weight      180",
            "height      70",
            f"title       {self.title}",
            "hometown    1",
            "description ",
            f"{self.description}~",
            f"last_logon  {self.last_logon}",
            "password    ",
        )
        lines_after_password = (
            "",
            "host        test-host.example",
            f"idnum       {self.idnum}",
            f"load_room   {self.load_room}",
            f"gold        {self.gold}",
            f"exp         {self.experience}",
            *self.further_lines,
            "end",
            "",
        )
        text_before = "\n".join(lines_before_password)
        text_after = "\n".join(lines_after_password)
        return text_before.encode("ascii") + obfuscated_password(self.password) + text_after.encode("ascii")

    def object_bytes(self) -> bytes:
        """Return the binary object save, which ends after the aliases, with no followers."""
        rent_header = struct.pack(RENT_HEADER_FORMAT, self.last_logon, RENT_CRASH, 0, self.gold, *([0] * 9))
        objects = b"".join(item.to_bytes() for item in self.items)
        end_of_objects = LegacyItem(SENTINEL_ITEM_ID_VALUE, weight=0, wear_position=0, timer=0).to_bytes()
        board_points = struct.pack(BOARD_POINTS_FORMAT, *([0] * 22))
        aliases = b""
        for keyword, command in self.aliases:
            encoded_command = command.encode("ascii")
            aliases += keyword.encode("ascii").ljust(ALIAS_KEYWORD_LENGTH, b"\0")
            aliases += struct.pack("<i", len(encoded_command)) + encoded_command

        end_of_aliases = b"\0" * ALIAS_KEYWORD_LENGTH
        return rent_header + objects + end_of_objects + board_points + aliases + end_of_aliases

    def exploit_bytes(self) -> bytes:
        """Return the binary exploit history."""
        return b"".join(exploit.to_bytes() for exploit in self.exploits)


def obfuscated_password(password: str) -> bytes:
    """Return password's first MAX_PWD_LENGTH characters as encrypt_line (src/utility.cpp) stores them."""
    plain = password.encode("ascii")[:MAX_PWD_LENGTH].ljust(MAX_PWD_LENGTH, b"\0")
    following = plain[1:] + plain[:1]
    return bytes(((byte * 16 + next_byte // 8) & 127) + 32 for byte, next_byte in zip(plain, following))


def letter_folder(name: str) -> str:
    """Return the letter folder the server files the character called name under, such as P-T."""
    first_letter = name[0].upper()
    for bucket in BUCKETS:
        if bucket[0] <= first_letter <= bucket[-1]:
            return bucket

    return BUCKETS[-1]


def write_legacy_character(lib_dir: Path, character: LegacyCharacter) -> tuple[dict[str, Path], dict[str, bytes]]:
    """Write the character's three old files into lib_dir, each dated LEGACY_FILE_MTIME.

    Return each file's path and its bytes, keyed "player", "object" and "exploits".
    """
    folder = letter_folder(character.name)
    file_key = character.name.lower()
    paths = {
        "player": lib_dir / "players" / folder / character.player_file_name(),
        "object": lib_dir / "plrobjs" / folder / f"{file_key}.obj",
        "exploits": lib_dir / "exploits" / folder / f"{file_key}.exploits",
    }
    contents = {
        "player": character.player_bytes(),
        "object": character.object_bytes(),
        "exploits": character.exploit_bytes(),
    }
    for kind, path in paths.items():
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(contents[kind])
        os.utime(path, (LEGACY_FILE_MTIME, LEGACY_FILE_MTIME))

    return paths, contents
