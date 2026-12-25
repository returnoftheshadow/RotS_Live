"""The offline player import, checked against a running server.

`rotstool players import` converts the old player files in a copy of the lib. One test plays a
character it converted and one the game converted itself, from the same files, and compares them.
The other imports a lib whose files the server has just written.
"""

from __future__ import annotations

import json
import shutil
from pathlib import Path
from typing import TYPE_CHECKING

import pytest

if TYPE_CHECKING:
    from conftest import HarnessServer

from rots_harness import world
from rots_harness.accounts import playing_connection
from rots_harness.characters import HARNESS_EMAIL, IMPLEMENTOR
from rots_harness.game_log import log_lines_holding
from rots_harness.game_text import STOP_USING_FORMAT, WEAR_HEAD_FORMAT
from rots_harness.immortal_commands import GIVEN_FORMAT, GIVEN_START, give_new_object, goto
from rots_harness.inn import rent
from rots_harness.legacy_files import (
    EXPLOIT_LEVEL,
    EXPLOIT_MOBDEATH,
    EXPLOIT_NOTE,
    LegacyCharacter,
    LegacyExploit,
    LegacyItem,
    letter_folder,
    write_legacy_character,
)
from rots_harness.libbuilder import BUCKETS, ROTSTOOL_RELATIVE
from rots_harness.player_views import lines_shown, views_that_differ
from rots_harness.replies import reply_to
from rots_harness.saved_files import (
    ALLOWED_ON_EVERY_PATH,
    CARRIED_WEAR_POSITION,
    HEAD_WEAR_POSITION,
    AllowedDifference,
    SavedCharacter,
    read_saved_character,
    unexplained_differences,
)
from rots_harness.session import GameSession

# The account store's group: both tests sign in through the account menu.
pytestmark = [
    pytest.mark.scenario,
    pytest.mark.account_menu,
    pytest.mark.account_menu_store,
    pytest.mark.real_login,
]

# The veteran's alignment, high enough to be good.
VETERAN_ALIGNMENT = 350
# The hit points below which the veteran flees.
VETERAN_WIMPY = 25
# The veteran's spirit.
VETERAN_SPIRIT = 33
# The veteran's practices of kick (skill 12) and rescue (skill 14).
VETERAN_SKILLS = {"kick": 5, "rescue": 3}
# The type of the affect the protection spell leaves (SPELL_PROTECTION, spells.h).
SPELL_PROTECTION = 89
# The hours the veteran's protection has left.
PROTECTION_HOURS = 20
# The old character both tests play, in the inn so that it can rent. Each value the tests check
# differs from a new character's. Its hit points, stamina and moves are full, and hunger and thirst
# are off, so nothing changes while it plays.
VETERAN = LegacyCharacter(
    name="Testveteran",
    password="OldPw22",
    idnum=91002,
    level=25,
    load_room=world.ROOM_INN,
    gold=54321,
    experience=950123,
    title="the Seasoned Veteran",
    description="A scarred veteran of many campaigns.",
    further_lines=(
        f"alignment   {VETERAN_ALIGNMENT}",
        f"wimpy       {VETERAN_WIMPY}",
        "conditions0 0",
        "conditions1 -1",
        "conditions2 -1",
        f"skills      12 {VETERAN_SKILLS['kick']}",
        f"skills      14 {VETERAN_SKILLS['rescue']}",
        f"affect      0 {SPELL_PROTECTION} {PROTECTION_HOURS} 1 0 0",
        "tmpstats    17 14 12 13 16 15",
        f"tmpabil     147 122 170 {VETERAN_SPIRIT}",
        "permstats   17 14 12 13 16 15",
        "permabil    150 90 120 0",
        "prof_coef   1 10",
        "prof_coef   2 10",
        "prof_coef   3 40",
        "prof_coef   4 90",
        "prof_level  1 7",
        "prof_level  2 8",
        "prof_level  3 15",
        "prof_level  4 23",
    ),
    items=(
        LegacyItem(world.OBJECT_LEATHER_BAG, weight=31, values=(3000, 0, -1, 0, 0)),
        LegacyItem(world.OBJECT_COPPER_BEAD, weight=1, wear_position=CARRIED_WEAR_POSITION + 1),
        LegacyItem(world.OBJECT_LEATHER_CAP, weight=45, wear_position=HEAD_WEAR_POSITION),
    ),
    aliases=(("greet", "say well met"),),
    exploits=(
        LegacyExploit(EXPLOIT_NOTE, "Wed Jan  3 00:00:00 2024", victim_name="kept the old gate"),
        LegacyExploit(EXPLOIT_MOBDEATH, "Tue Jan  2 00:00:00 2024", victim_name="a cave troll", victim_level=25),
        LegacyExploit(EXPLOIT_LEVEL, "Mon Jan  1 00:00:00 2024", detail=25),
    ),
)
# The veteran's name in its files and in the implementor's commands.
VETERAN_KEYWORD = VETERAN.name.lower()
# The command that shows the veteran its own description.
LOOK_AT_VETERAN = f"look {VETERAN_KEYWORD}"
# Lines each command shows the veteran, from its old files (do_info and do_equipment, act_info.cpp;
# do_practice, spec_pro.cpp; print_exploits, act_info.cpp). A command shows more than these.
SHOWN_LINES = {
    "info": (
        f"You are {VETERAN.name} {VETERAN.title}, a good ({VETERAN_ALIGNMENT}) male Human.",
        f"You have reached level {VETERAN.level}.",
        "You are level 23 Warrior, 15 Ranger, 8 Mystic, and 7 Mage.",
        "You have 54 gold, 3 silver and 21 copper coins.",
        f"You have scored {VETERAN.experience} experience points, and need 63877 more to advance.",
    ),
    "practice": ("kick                       (fair)", "rescue                     (very good)"),
    "alias": ("greet               : say well met",),
    "exploits": (
        "Jan  3, 24: !kept the old gate         Jan  2, 24: Mobdied: a cave troll",
        "Jan  1, 24: Obtained level 25",
    ),
    "equipment": ("<worn on head>         a leather cap",),
    "inventory": (world.OBJECT_LEATHER_BAG_SHORT_DESCRIPTION,),
    "look in bag": (world.OBJECT_COPPER_BEAD_SHORT_DESCRIPTION,),
    LOOK_AT_VETERAN: (f"{VETERAN.description}{VETERAN.name} looks healthy.",),
}
# An old character no account lists.
WANDERER = LegacyCharacter(
    name="Testwanderer",
    password="OldPw33",
    idnum=91003,
    level=21,
    load_room=world.ROOM_INN,
    gold=77,
    experience=700000,
    title="the Unclaimed",
    description="Nobody has come for this one.",
)
# What `account addchar` answers once it has listed a character (do_account, act_wiz.cpp).
CHARACTER_LISTED_REPLY = "Character linked to account."
# The start of the game.log line for a character the game converts as it is first chosen
# (select_account_character, interpre.cpp).
CONVERTED_LOG_START = f"Migrated legacy character {VETERAN_KEYWORD} into account"
# The lib folders that hold player data, each with a folder per letter range. The import reads them.
PLAYER_DATA_FOLDERS = ("accounts", "players", "plrobjs", "exploits")
# Where the game keeps the old files of the characters it converted.
ARCHIVE_FOLDER = "legacy_archive"
# Saved fields that may differ between two visits after the same start.
ALLOWED_BETWEEN_VISITS = (
    *ALLOWED_ON_EVERY_PATH,
    AllowedDifference(
        ("character", "affects", "0", "time_phase"),
        "affect_to_char (handler.cpp) stamps each affect with the login's place in the game hour",
    ),
)
# Seconds rotstool may take to import a few characters, generous for an emulated container.
IMPORT_TIMEOUT_SECONDS = 120.0
# The coins the veteran gives away in the second test.
COINS_GIVEN = 1234
# The exploit note the implementor records in the second test (wizutil note, act_wiz.cpp).
NEW_NOTE = "came back to the gate"


def list_veteran_on_the_account(server: HarnessServer) -> GameSession:
    """List the veteran on the harness account without converting it; return the implementor who did."""
    implementor = server.login(IMPLEMENTOR.name)
    listed = implementor.command(f"account addchar {HARNESS_EMAIL} {VETERAN_KEYWORD}")
    assert listed.contains(CHARACTER_LISTED_REPLY), listed.text
    return implementor


def import_players(server: HarnessServer, source: Path, destination: Path) -> dict[str, str]:
    """Import source into destination, a new private folder, as an operator does.

    Assert the import held no character and return the fields of its summary.
    """
    destination.mkdir(mode=0o700)
    source_path = server.launcher.program_path(source)
    destination_path = server.launcher.program_path(destination)
    arguments = ["players", "import", "--source", source_path, "--destination", destination_path]
    arguments += ["--producer", "jammy-i386"]
    result = server.launcher.run_to_completion(ROTSTOOL_RELATIVE, arguments, server.run_dir, IMPORT_TIMEOUT_SECONDS)
    assert result.exit_status == 0, result.output
    words = result.output.split()
    summary = dict(word.split("=", 1) for word in words if "=" in word)
    assert (summary["verification"], summary["errors"], summary["held"]) == ("passed", "0", "0"), result.output
    return summary


def replace_player_data(lib_dir: Path, published: Path) -> None:
    """Replace the stopped server's player data with what an import published."""
    shutil.rmtree(lib_dir / ARCHIVE_FOLDER)
    for folder in PLAYER_DATA_FOLDERS:
        shutil.rmtree(lib_dir / folder)
        for bucket in BUCKETS:
            (lib_dir / folder / bucket).mkdir(parents=True)

    shutil.copytree(published, lib_dir, dirs_exist_ok=True)


def visit_and_rent(server: HarnessServer) -> tuple[dict[str, list[str]], SavedCharacter]:
    """Sign the veteran in and rent; return the lines each command showed it, and its save."""
    with playing_connection(server.handle, server.run_dir, VETERAN) as veteran:
        seen = {command: lines_shown(veteran, command) for command in ("score", *SHOWN_LINES)}
        rent(veteran)

    return seen, read_saved_character(server.lib_dir, VETERAN.name)


def saved_gear(saved: SavedCharacter) -> list[tuple[int, int]]:
    """Return the vnum and wear position of each object in the save, in its order."""
    return [(entry["item_number"], entry["wear_pos"]) for entry in saved.objects["objects"]]


def assert_saved_as_written(saved: SavedCharacter) -> None:
    """Assert the save holds the values of the veteran's old files."""
    character = saved.character
    assert (character["character_name"], character["title"]) == (VETERAN.name, VETERAN.title), character
    assert character["description"].strip() == VETERAN.description, character["description"]
    identity = character["identity"]
    assert (identity["idnum"], identity["race"]) == (VETERAN.idnum, VETERAN.race), identity
    progression = character["progression"]
    assert (progression["level"], progression["alignment"]) == (VETERAN.level, VETERAN_ALIGNMENT), progression
    points = character["points"]
    saved_points = (points["gold"], points["experience"], points["spirit"])
    assert saved_points == (VETERAN.gold, VETERAN.experience, VETERAN_SPIRIT), points
    assert character["state"]["wimp_level"] == VETERAN_WIMPY, character["state"]
    assert character["skills"] == VETERAN_SKILLS, character["skills"]
    saved_affects = [(affect["type"], affect["duration"]) for affect in character["affects"]]
    assert saved_affects == [(SPELL_PROTECTION, PROTECTION_HOURS)], character["affects"]
    assert saved_gear(saved) == [(item.vnum, item.wear_position) for item in VETERAN.items], saved.objects
    saved_aliases = tuple((alias["keyword"], alias["command"]) for alias in saved.objects["aliases"])
    assert saved_aliases == VETERAN.aliases, saved_aliases
    saved_exploits = [(record["type"], record["victim_name"]) for record in saved.exploits["records"]]
    assert saved_exploits == [(exploit.kind, exploit.victim_name) for exploit in VETERAN.exploits], saved.exploits


@pytest.mark.characters(IMPLEMENTOR)
def test_an_imported_character_plays_and_saves_as_one_the_game_converted(server: HarnessServer) -> None:
    """Pins that an imported old character plays and saves as one the game converts itself.

    The account lists the veteran, whose files are still old. The game converts one copy of the
    files as the veteran is first chosen, and rotstool imports another. After each, the veteran
    signs in, looks at everything it has and rents. An old character no account lists is published
    under unclaimed/, and the server starts with that folder in its lib.
    """
    write_legacy_character(server.lib_dir, VETERAN)
    write_legacy_character(server.lib_dir, WANDERER)
    implementor = list_veteran_on_the_account(server)
    implementor.quit()
    server.stop()
    snapshot = server.run_dir / "snapshot"
    for folder in PLAYER_DATA_FOLDERS:
        shutil.copytree(server.lib_dir / folder, snapshot / folder)

    server.restart()
    converted_view, converted_save = visit_and_rent(server)
    assert log_lines_holding(server.handle.log_path, CONVERTED_LOG_START), "the game did not convert the veteran"

    server.stop()
    published = server.run_dir / "published"
    summary = import_players(server, snapshot, published)
    assert (summary["owned"], summary["unclaimed"], summary["staff_only"]) == ("2", "1", "0"), summary
    replace_player_data(server.lib_dir, published)
    server.restart()
    imported_view, imported_save = visit_and_rent(server)
    assert not log_lines_holding(server.handle.log_path, CONVERTED_LOG_START), "the game converted the veteran again"

    for command, lines in SHOWN_LINES.items():
        missing = [line for line in lines if line not in imported_view[command]]
        assert missing == [], imported_view[command]

    assert_saved_as_written(imported_save)
    assert views_that_differ(converted_view, imported_view) == {}
    assert unexplained_differences(converted_save, imported_save, ALLOWED_BETWEEN_VISITS) == []

    wanderer_folder = server.lib_dir / "unclaimed" / letter_folder(WANDERER.name)
    claim_text = (wanderer_folder / f"{WANDERER.name.lower()}.claim.json").read_text(encoding="utf-8")
    assert json.loads(claim_text)["persistent_id"] == WANDERER.idnum, claim_text


@pytest.mark.characters(IMPLEMENTOR)
def test_an_import_reads_everything_the_server_saved(server: HarnessServer) -> None:
    """Pins that an import of the server's own lib holds nobody and changes nothing it saved.

    The game converts the veteran, which gives away coins and its cap, puts on a new helm and is
    given an exploit note. Then it rents and the server stops.
    """
    write_legacy_character(server.lib_dir, VETERAN)
    implementor = list_veteran_on_the_account(server)
    goto(implementor, world.ROOM_INN)
    with playing_connection(server.handle, server.run_dir, VETERAN) as veteran:
        cap = world.OBJECT_LEATHER_CAP_SHORT_DESCRIPTION
        helm = world.OBJECT_LEATHER_HELM_SHORT_DESCRIPTION
        give_new_object(
            implementor, world.OBJECT_LEATHER_HELM, "helm", VETERAN_KEYWORD, shown_recipient=VETERAN.name
        )
        changes = (
            ("remove cap", STOP_USING_FORMAT.format(cap)),
            ("wear helm", WEAR_HEAD_FORMAT.format(helm)),
            (f"give cap {IMPLEMENTOR.name}", GIVEN_FORMAT.format(cap, IMPLEMENTOR.name)),
            (f"give {COINS_GIVEN} coins {IMPLEMENTOR.name}", GIVEN_START),
        )
        for line, expected_reply in changes:
            reply = reply_to(veteran, line, [expected_reply])
            assert expected_reply in reply, reply

        noted = implementor.command(f"wizutil note {VETERAN_KEYWORD} {NEW_NOTE}")
        assert noted.contains("OK."), noted.text
        rent(veteran)

    implementor.quit()
    server.stop()
    published = server.run_dir / "published"
    summary = import_players(server, server.lib_dir, published)
    assert (summary["owned"], summary["unclaimed"]) == ("2", "0"), summary

    published_save = read_saved_character(published, VETERAN.name)
    assert published_save.character["points"]["gold"] == VETERAN.gold - COINS_GIVEN, published_save.character
    gear = saved_gear(published_save)
    assert sorted(gear) == [
        (world.OBJECT_LEATHER_BAG, CARRIED_WEAR_POSITION),
        (world.OBJECT_COPPER_BEAD, CARRIED_WEAR_POSITION + 1),
        (world.OBJECT_LEATHER_HELM, HEAD_WEAR_POSITION),
    ], gear
    notes = [record["victim_name"] for record in published_save.exploits["records"]]
    assert notes[0] == NEW_NOTE, notes
    server_save = read_saved_character(server.lib_dir, VETERAN.name)
    assert unexplained_differences(server_save, published_save, ()) == []
