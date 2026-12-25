"""The offline player import, checked against a running server.

`rotstool players import` converts the old player files in a copy of the lib. One test plays a
character it converted and one the game converted itself, from the same files, and compares them.
The other imports a lib whose files the server has just written.
"""

from __future__ import annotations

import dataclasses
import json
import shutil
import time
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
    EXPLOIT_PK,
    FOL_TAMED,
    RENT_CRASH,
    LegacyCharacter,
    LegacyExploit,
    LegacyFollower,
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
    stored_account,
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

# Object 1610 in obj/16.obj, a brass lamp: with the flask, the kind of object whose saved values a
# login brings back.
OBJECT_BRASS_LAMP = 1610
# The wear position a saved object records for the body (WEAR_BODY, src/structs.h).
BODY_WEAR_POSITION = 5
# The body parts whose damage a player file holds (MAX_BODYPARTS, src/structs.h).
BODY_PARTS = 11
# The veteran's practices, by the name the game saves each skill under.
VETERAN_SKILLS = {"kick": 5, "rescue": 3}
# The old character both tests play, in the inn so that it can rent. Each field of its old files has
# a value of its own, unlike what a lost field reads back as. Its hit points, stamina and moves are
# full, and hunger and thirst are off, so nothing changes while it plays.
#
# These fields of the old files have no such value:
# - `prof`, `bad_pws`, `bank_gold`, `host` and `password` have no place in a character's new file;
# - `color_mask` is read but never written by the server (write_player_text, db.cpp), and one other
#   than 0 replaces the colours;
# - an object's version and enchantments came after the old format's plain record, which this one is.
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
    bodytype=1,
    language=122,
    hometown=3,
    birth=1600000001,
    played=98765,
    weight=18650,
    height=183,
    last_logon=1700000502,
    further_lines=(
        "sp_to_learn 9",
        "alignment   350",
        # PLR_SITEOK and PLR_NODELETE (structs.h).
        "act         8320",
        # PRF_COMPACT and PRF_CHAT (structs.h).
        "pref        1048578",
        "wimpy       25",
        "freeze_lvl  92",
        "conditions0 6",
        "conditions1 -1",
        "conditions2 -1",
        "mini_lvl    2510",
        "morale      5",
        "owner       91010",
        "rerolls     2",
        "max_mini_lv 2520",
        "perception  44",
        "rp_flag     3",
        "retiredon   1650000003",
        "tactics     4",
        "shooting    3",
        "casting     1",
        "twohanded   1",
        "ob          31",
        "damage      32",
        "ENE_regen   133",
        "parry       34",
        "dodge       35",
        "encumb      36",
        # Archery (player_specs, structs.h).
        "spec        15",
        # The colour of tells: yellow (3) on a true-colour background.
        "color       3 3",
        "colorfg     3 1 3 0 0 0",
        "colorbg     3 2 4 10 20 30",
        "talks       0 61",
        "talks       1 62",
        "talks       2 63",
        f"skills      12 {VETERAN_SKILLS['kick']}",
        f"skills      14 {VETERAN_SKILLS['rescue']}",
        "affect      0 89 20 1 0 0",
        # Detect hidden (SPELL_DETECT_HIDDEN, spells.h; AFF_DETECT_HIDDEN) with 3 dodge (APPLY_DODGE).
        "affect      1 41 30 3 17 1",
        *(f"bodyparts   {part} {part + 1}" for part in range(BODY_PARTS)),
        "tmpstats    17 14 12 13 16 15",
        "tmpabil     147 122 170 33",
        # Intelligence and will match tmpstats: stamina is set from the lower pair at sign-in, and a
        # shortfall would come back partly by a random draw while the character looks around.
        "permstats   18 15 12 13 17 15",
        "permabil    150 90 120 0",
        "prof_coef   1 10",
        "prof_coef   2 11",
        "prof_coef   3 40",
        "prof_coef   4 89",
        "prof_level  1 7",
        "prof_level  2 8",
        "prof_level  3 15",
        "prof_level  4 23",
        "prof_exp    1 1001",
        "prof_exp    2 1002",
        "prof_exp    3 1003",
        "prof_exp    4 1004",
    ),
    items=(
        LegacyItem(world.OBJECT_LEATHER_BAG, weight=37, values=(3000, 0, -1, 0, 0)),
        LegacyItem(
            world.OBJECT_COPPER_BEAD,
            weight=4,
            wear_position=CARRIED_WEAR_POSITION + 1,
            values=(11, 12, 13, 14, 15),
            timer=900,
            bitvector=2,
        ),
        LegacyItem(world.OBJECT_FLASK, weight=12, values=(20, 7, 1, 0, 0)),
        LegacyItem(OBJECT_BRASS_LAMP, weight=3, values=(0, 0, 17, 0, 0)),
        LegacyItem(
            world.OBJECT_CHAIN_SHIRT,
            weight=104,
            wear_position=BODY_WEAR_POSITION,
            values=(0, 5, 0, 0, 0),
            extra_flags=3,
            affects=((17, 1), (18, 2)),
            loaded_by=91011,
        ),
        LegacyItem(world.OBJECT_LEATHER_CAP, weight=45, wear_position=HEAD_WEAR_POSITION),
    ),
    rent_cost_per_hour=12,
    rent_item_count=6,
    rent_spares=(201, 202, 203, 204, 205, 206, 207, 208),
    board_points=tuple(range(1, 23)),
    aliases=(("greet", "say well met"), ("bye", "say farewell")),
    followers=(
        LegacyFollower(
            world.MOB_PORTER,
            FOL_TAMED,
            mount_vnum=world.MOB_TAWNY_WARG,
            wimpy=11,
            experience=4321,
            spares=(21, 22),
            items=(LegacyItem(world.OBJECT_LEATHER_HELM, weight=52, wear_position=HEAD_WEAR_POSITION),),
        ),
    ),
    exploits=(
        LegacyExploit(
            EXPLOIT_PK,
            "Thu Jan  4 00:00:00 2024",
            victim_name="Testrival",
            victim_level=24,
            victim_idnum=12345,
            killer_level=25,
        ),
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
        f"You are {VETERAN.name} {VETERAN.title}, a good (350) male Human.",
        f"You have reached level {VETERAN.level}.",
        "You are level 23 Warrior, 15 Ranger, 8 Mystic, and 7 Mage.",
        "You have 54 gold, 3 silver and 21 copper coins.",
        f"You have scored {VETERAN.experience} experience points, and need 63877 more to advance.",
    ),
    "practice": ("kick                       (fair)", "rescue                     (very good)"),
    "alias": ("greet               : say well met",),
    "exploits": (
        "Jan  4, 24: Killed Testrival (25,24)   Jan  3, 24: !kept the old gate",
        "Jan  2, 24: Mobdied: a cave troll      Jan  1, 24: Obtained level 25",
    ),
    "equipment": (
        "<worn on head>         a leather cap",
        "<worn on body>         a chain shirt..It has a soft glowing aura!..It emits a faint humming sound!",
    ),
    "inventory": (world.OBJECT_LEATHER_BAG_SHORT_DESCRIPTION, "a flask", "a brass lamp"),
    "look in bag": (world.OBJECT_COPPER_BEAD_SHORT_DESCRIPTION,),
    LOOK_AT_VETERAN: (f"{VETERAN.description}{VETERAN.name} looks healthy.",),
}
# An old character on the same account, of a level the server deletes at boot, by a draw, once it has
# been away for level x 7 days (build_player_index, db.cpp). The first test gives it a login one day
# old, which keeps it whatever the draw; a login of 0 counts as away for ever.
JUNIOR = LegacyCharacter(
    name="Testjunior",
    password="OldPw44",
    idnum=91004,
    level=15,
    load_room=world.ROOM_INN,
    gold=88,
    experience=350000,
    title="the Recent",
    description="Here only yesterday.",
)
# The seconds in a day.
SECONDS_PER_DAY = 86400
# The start of the game.log line for a character a boot deletes (build_player_index, db.cpp).
DELETED_AT_BOOT_LOG_START = "Mud auto-deleted char"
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
    *(
        AllowedDifference(
            ("character", "affects", slot, "time_phase"),
            "affect_to_char (handler.cpp) stamps each affect with the login's place in the game hour",
        )
        for slot in ("0", "1")
    ),
)
# The colour slots a character's file names, in the server's order (COLOR_KEYS, character_names.h).
COLOUR_SLOTS = (
    "narrate", "chat", "yell", "tell", "say", "roomname", "hit", "damage",
    "character", "object", "enemy", "description", "group", "magic", "weather", "mob",
)
# Seconds rotstool may take to import a few characters, generous for an emulated container.
IMPORT_TIMEOUT_SECONDS = 120.0
# The coins the veteran gives away in the second test.
COINS_GIVEN = 1234
# The exploit note the implementor records in the second test (wizutil note, act_wiz.cpp).
NEW_NOTE = "came back to the gate"


def list_on_the_account(server: HarnessServer, *characters: LegacyCharacter) -> GameSession:
    """List characters on the harness account, still unconverted; return the implementor who did."""
    implementor = server.login(IMPLEMENTOR.name)
    for character in characters:
        listed = implementor.command(f"account addchar {HARNESS_EMAIL} {character.name.lower()}")
        assert listed.contains(CHARACTER_LISTED_REPLY), listed.text

    return implementor


def saved_item(item: LegacyItem) -> dict:
    """Return an old save's object as a new save holds it."""
    return {
        "item_number": item.vnum,
        "values": list(item.values),
        "extra_flags": item.extra_flags,
        "weight": item.weight,
        "timer": item.timer,
        "bitvector": item.bitvector,
        "wear_pos": item.wear_position,
        "loaded_by": item.loaded_by,
        "affects": [{"location": location, "modifier": modifier} for location, modifier in item.affects],
        "version": 0,
        "enchants": [],
    }


def saved_follower(follower: LegacyFollower) -> dict:
    """Return an old save's follower as a new save holds it."""
    first_spare, second_spare = follower.spares
    return {
        "fol_vnum": follower.vnum,
        "mount_vnum": follower.mount_vnum,
        "wimpy": follower.wimpy,
        "exp": follower.experience,
        "flag_config": follower.role,
        "spare1": first_spare,
        "spare2": second_spare,
        "objects": [saved_item(item) for item in follower.items],
    }


def published_veteran(preferences: dict) -> SavedCharacter:
    """Return what an import must publish for the veteran, on an account with preferences.

    Every field of the new files is here. One the old files do not hold is 0 or empty.
    """
    colours = {
        slot: {"foreground": {"mode": "ansi16", "value": 0}, "background": {"mode": "default"}}
        for slot in COLOUR_SLOTS
    }
    colours["tell"] = {
        "foreground": {"mode": "ansi16", "value": 3},
        "background": {"mode": "truecolor", "value": 4, "r": 10, "g": 20, "b": 30},
    }
    character = {
        "schema_version": 1,
        "character_name": VETERAN.name,
        "title": VETERAN.title,
        "description": VETERAN.description,
        "identity": {
            "idnum": VETERAN.idnum, "race": VETERAN.race, "sex": VETERAN.sex, "bodytype": VETERAN.bodytype,
            "language": VETERAN.language, "hometown": VETERAN.hometown, "weight": VETERAN.weight,
            "height": VETERAN.height,
        },
        "progression": {
            "level": VETERAN.level, "alignment": 350, "mini_level": 2510, "max_mini_level": 2520,
            "spells_to_learn": 9, "rerolls": 2,
        },
        "abilities": {
            "temporary": {
                "str": 17, "lea": 14, "intel": 12, "wil": 13, "dex": 16, "con": 15,
                "hit": 147, "mana": 122, "move": 170,
            },
            "rolled": {
                "str": 18, "lea": 15, "intel": 12, "wil": 13, "dex": 17, "con": 15,
                "hit": 150, "mana": 90, "move": 120,
            },
        },
        "points": {
            "bodypart_hit": [1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11],
            "gold": VETERAN.gold, "experience": VETERAN.experience, "spirit": 33,
            "ob": 31, "damage": 32, "energy_regen": 133, "parry": 34, "dodge": 35, "encumbrance": 36,
            "health_regen": 0, "mana_regen": 0, "move_regen": 0, "willpower": 0, "spell_pen": 0, "spell_power": 0,
        },
        "professions": {
            "mage": {"level": 7, "points": 10, "coeff": 10, "experience": 1001},
            "mystic": {"level": 8, "points": 11, "coeff": 11, "experience": 1002},
            "ranger": {"level": 15, "points": 40, "coeff": 40, "experience": 1003},
            "warrior": {"level": 23, "points": 89, "coeff": 89, "experience": 1004},
        },
        "flags": {
            "player": ["siteok", "nodelete"], "preferences": ["compact", "chat"], "affected": ["detect_hidden"],
            "hide": [],
        },
        "conditions": {"drunk": 6, "full": -1, "thirst": -1},
        "color_mask": 0,
        "colors": colours,
        "timers": {
            "birth": VETERAN.birth, "last_logon": VETERAN.last_logon, "played_seconds": VETERAN.played,
            "retired_on": 1650000003,
        },
        "perception": {"raw": 0, "current": 44},
        "state": {
            "load_room": VETERAN.load_room, "wimp_level": 25, "freeze_level": 92, "morale": 5, "owner": 91010,
            "leg_encumbrance": 0, "rp_flag": 3, "will_teach": 0, "tactics": 4, "shooting": 3, "casting": 1,
            "two_handed": True, "specialization": 15,
        },
        "talks": {"animal_language": 61, "human_language": 62, "orcish_language": 63},
        "skills": VETERAN_SKILLS,
        "affects": [
            {
                "type": 89, "duration": 20, "modifier": 1, "location": 0, "flags": [],
                "time_phase": 0, "counter": 0, "effect_modifier": 0,
            },
            {
                "type": 41, "duration": 30, "modifier": 3, "location": 17, "flags": ["detect_hidden"],
                "time_phase": 0, "counter": 0, "effect_modifier": 0,
            },
        ],
    }
    rent = {
        "time": VETERAN.last_logon, "rentcode": RENT_CRASH, "net_cost_per_hour": VETERAN.rent_cost_per_hour,
        "gold": VETERAN.gold, "nitems": VETERAN.rent_item_count,
    }
    rent.update({f"spare{index}": spare for index, spare in enumerate(VETERAN.rent_spares)})
    # Version 1 makes the first login look for enchantments the old format could not name.
    objects = {
        "version": 1,
        "rent": rent,
        "objects": [saved_item(item) for item in VETERAN.items],
        "board_points": list(VETERAN.board_points),
        "aliases": [{"keyword": keyword, "command": command} for keyword, command in VETERAN.aliases],
        "followers": [saved_follower(follower) for follower in VETERAN.followers],
    }
    records = [
        {
            "type": exploit.kind, "chtime": exploit.time_text, "victim_id": exploit.victim_idnum,
            "victim_name": exploit.victim_name, "victim_level": exploit.victim_level,
            "killer_level": exploit.killer_level, "int_param": exploit.detail,
        }
        for exploit in VETERAN.exploits
    ]
    return SavedCharacter(character, objects, {"version": 1, "records": records}, preferences)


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
    """Return the vnum and wear position of each object in the save, sorted.

    A login puts each carried object at the head of the list, so the next save reverses them.
    """
    return sorted((entry["item_number"], entry["wear_pos"]) for entry in saved.objects["objects"])


def assert_played_as_published(published: SavedCharacter, played: SavedCharacter) -> None:
    """Assert a visit that changed nothing kept what the import published and a visit does not touch."""
    for section in ("character_name", "title", "description", "identity", "skills", "professions"):
        assert played.character[section] == published.character[section], section

    for field in ("gold", "experience", "spirit"):
        assert played.character["points"][field] == published.character["points"][field], field

    assert saved_gear(played) == saved_gear(published), played.objects
    assert len(played.objects["aliases"]) == len(published.objects["aliases"]), played.objects
    assert played.exploits == published.exploits, played.exploits


@pytest.mark.characters(IMPLEMENTOR)
def test_an_imported_character_plays_and_saves_as_one_the_game_converted(server: HarnessServer) -> None:
    """Pins that an import keeps every field of an old character, and it plays as one the game converts.

    The account lists the veteran, whose files are still old. The game converts one copy of the
    files as the veteran is first chosen, and rotstool imports another, whose published files are
    checked field by field before any server reads them. On each path the veteran signs in, looks at
    everything it has and rents. The server still knows the junior after booting on the imported
    files; whether a boot deletes one away too long is a draw, so it is the published login date that
    shows it was not lost. An old character no account lists is published under unclaimed/, and the
    server starts with that folder in its lib.
    """
    yesterday = int(time.time()) - SECONDS_PER_DAY
    junior = dataclasses.replace(JUNIOR, last_logon=yesterday)
    for character in (VETERAN, junior, WANDERER):
        write_legacy_character(server.lib_dir, character)

    implementor = list_on_the_account(server, VETERAN, junior)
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
    assert (summary["owned"], summary["unclaimed"], summary["staff_only"]) == ("3", "1", "0"), summary
    account = stored_account(snapshot)
    assert stored_account(published) == account
    published_save = read_saved_character(published, VETERAN.name)
    expected_save = published_veteran(account["preferences"])
    assert unexplained_differences(expected_save, published_save, ()) == []
    published_junior = read_saved_character(published, junior.name)
    assert published_junior.character["timers"]["last_logon"] == yesterday, published_junior.character

    replace_player_data(server.lib_dir, published)
    server.restart()
    imported_view, imported_save = visit_and_rent(server)
    assert not log_lines_holding(server.handle.log_path, CONVERTED_LOG_START), "the game converted the veteran again"

    for command, lines in SHOWN_LINES.items():
        missing = [line for line in lines if line not in imported_view[command]]
        assert missing == [], imported_view[command]

    assert views_that_differ(converted_view, imported_view) == {}
    assert unexplained_differences(converted_save, imported_save, ALLOWED_BETWEEN_VISITS) == []
    assert_played_as_published(published_save, imported_save)

    assert not log_lines_holding(server.handle.log_path, DELETED_AT_BOOT_LOG_START), "a boot deleted a character"
    with playing_connection(server.handle, server.run_dir, junior) as returned:
        returned.quit()

    wanderer_folder = server.lib_dir / "unclaimed" / letter_folder(WANDERER.name)
    claim_text = (wanderer_folder / f"{WANDERER.name.lower()}.claim.json").read_text(encoding="utf-8")
    assert json.loads(claim_text)["persistent_id"] == WANDERER.idnum, claim_text
    unclaimed_text = (wanderer_folder / f"{WANDERER.name.lower()}.character.json").read_text(encoding="utf-8")
    unclaimed = json.loads(unclaimed_text)
    unclaimed_values = (
        unclaimed["title"],
        unclaimed["description"],
        unclaimed["progression"]["level"],
        unclaimed["points"]["gold"],
        unclaimed["points"]["experience"],
        unclaimed["timers"]["last_logon"],
    )
    assert unclaimed_values == (
        WANDERER.title,
        WANDERER.description,
        WANDERER.level,
        WANDERER.gold,
        WANDERER.experience,
        WANDERER.last_logon,
    ), unclaimed_text


@pytest.mark.characters(IMPLEMENTOR)
def test_an_import_reads_everything_the_server_saved(server: HarnessServer) -> None:
    """Pins that an import of the server's own lib holds nobody and changes nothing it saved.

    The game converts the veteran, which gives away coins and its cap, puts on a new helm and is
    given an exploit note. Then it rents and the server stops.
    """
    write_legacy_character(server.lib_dir, VETERAN)
    implementor = list_on_the_account(server, VETERAN)
    goto(implementor, world.ROOM_INN)
    implementor_before = read_saved_character(server.lib_dir, IMPLEMENTOR.name)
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
    gear = {(item.vnum, item.wear_position) for item in VETERAN.items}
    gear.remove((world.OBJECT_LEATHER_CAP, HEAD_WEAR_POSITION))
    gear.add((world.OBJECT_LEATHER_HELM, HEAD_WEAR_POSITION))
    assert saved_gear(published_save) == sorted(gear), published_save.objects
    notes = [record["victim_name"] for record in published_save.exploits["records"]]
    assert notes[0] == NEW_NOTE, notes
    published_implementor = read_saved_character(published, IMPLEMENTOR.name)
    assert (world.OBJECT_LEATHER_CAP, CARRIED_WEAR_POSITION) in saved_gear(published_implementor), published_implementor
    gold_received = published_implementor.character["points"]["gold"] - implementor_before.character["points"]["gold"]
    assert gold_received == COINS_GIVEN, published_implementor.character

    for name in (VETERAN.name, IMPLEMENTOR.name):
        server_save = read_saved_character(server.lib_dir, name)
        published_copy = read_saved_character(published, name)
        assert unexplained_differences(server_save, published_copy, ()) == [], name

    assert stored_account(published) == stored_account(server.lib_dir)
