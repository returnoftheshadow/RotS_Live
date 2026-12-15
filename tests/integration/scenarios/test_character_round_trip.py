"""A character's round trip: each save path brings back everything the character saved.

Every test gives one orc warrior a value away from its default in each saved field it can reach,
then takes it through one save path twice, logging in between. The first save must hold each value
the test set. The second must match the first field for field, except for the clock stamps and
the rent fields the saves leave unset. What the player sees after the login must match what it saw
before the first save. See test_character_round_trip_known_bugs.py for fields a known bug loses.
"""

from __future__ import annotations

import dataclasses
import json
import re
from collections.abc import Iterable, Mapping, Sequence
from pathlib import Path
from typing import NamedTuple

import pytest

from rots_harness import world
from rots_harness.accounts import playing_connection
from rots_harness.casting import cast_until_it_lands
from rots_harness.characters import IMPLEMENTOR, Character, StoredValues
from rots_harness.game_text import (
    EDITOR_OPENED,
    INNKEEPER_TELLS_START,
    ORDER_DONE_REPLY,
    QUIT_DROP_REPLY,
    RENTED_REPLY,
    PUT_FORMAT,
    TEXT_EDITOR_PROMPT,
    WEAR_HEAD_FORMAT,
)
from rots_harness.immortal_commands import give_new_object, goto, load_mob, load_object, wizset
from rots_harness.replies import SETTLE_SECONDS, reply_to
from rots_harness.saved_files import HARNESS_ACCOUNT_FILE, account_file
from rots_harness.session import CHARACTER_MENU_PROMPT, GameSession
from rots_harness.shaping import EDITOR_SETTLE_SECONDS
from rots_harness.stat_reading import read_stat
from rots_harness.text_lines import capitalised
from rots_harness.world_resets import MobReset

# Marks every test as a scenario of the character_round_trip group.
pytestmark = [pytest.mark.scenario, pytest.mark.character_round_trip]

# The inn of zone 27, where the traveller starts, is given everything and rents.
ROOM_WARBAND_INN = 2700
# ROOM_WARBAND_INN's name.
ROOM_WARBAND_INN_NAME = "Warband Inn"

# A level-48 orc warrior in the inn: an orc can recruit the zone-27 orcs, and level 48 can recruit a
# level-16 one. Its stored values are all away from rotstool's defaults; hunger and thirst are off
# so no hunger line interrupts a reply. Protection lets it give itself a timed affect.
TRAVELLER = Character(
    name="Roundtrip",
    race="orc",
    sex="female",
    level=48,
    load_room=ROOM_WARBAND_INN,
    class_name="warrior",
    skills=(("kick", 3), ("rescue", 2), ("protection", 10)),
    stored=StoredValues(gold=12345, spirit=77, alignment=-420, hunger=-1, thirst=-1, drunk=6, str=17, lea=15),
)
# The traveller's name as the implementor's lookups take it: the implementor's race is god, so
# names match across sides.
TRAVELLER_KEYWORD = TRAVELLER.name.lower()
# The name the rename test gives the traveller.
RENAMED_NAME = "Tripround"
# What `wizset player <name> name <new>` prints on success (do_wizset, act_wiz.cpp; rename_char,
# db.cpp).
RENAME_DONE_REPLY = "You changed their name successfully."

# The aliases the traveller defines, in the order it defines them: the longest keyword do_alias
# takes, the characters the save's JSON escapes, accented Latin-1 letters and a long command.
ALIASES = (
    ("nineteen_characters", "kill orc"),
    ("q", 'say "hi" \\ there; tell bob $1'),
    ("accented", "say caf\u00e9 se\u00f1or"),
    ("long", "say " + "x" * 200),
)
# ALIASES as the game holds them: reading a typed line doubles each `$` (process_input, comm.cpp),
# and do_alias keeps the command as it arrives.
TYPED_ALIASES = tuple((keyword, command.replace("$", "$$")) for keyword, command in ALIASES)
# What do_alias answers as it adds an alias (act_comm.cpp).
ALIAS_ADDED_FORMAT = "You added the alias '{}'."
# The title the traveller gives itself.
TITLE = "the Round Tripper"
# The hit points below which the traveller sets itself to flee.
WIMPY_HIT_POINTS = 40
# What the traveller sets with `set`, and how the game confirms each (do_set, act_othe.cpp). Each
# flips a default rotstool gives.
SETTINGS = (
    ("set tactics aggressive", "You are now employing aggressive tactics."),
    (f"set wimpy {WIMPY_HIT_POINTS}", f"OK, you'll flee if you drop below {WIMPY_HIT_POINTS} hit points."),
    (f"set title {TITLE}", f"OK, you're now {TRAVELLER.name} {TITLE}."),
    ("set brief on", "Brief mode now on."),
    ("set compact on", "Compact mode now on."),
    ("set notell on", "You are now deaf to tells."),
    ("set latin1 on", "You will now use the latin-1 character set."),
    ("set spinner off", "You will no longer see a spinner during skill and spell delays."),
    ("colour on", "Colours turned on."),
    ("colour say fg ansi red", "You set say foreground to red."),
    ("colour tell fg rgb 10 200 30", "You set tell foreground to #0AC81E."),
    ("colour chat bg hex #102030", "You set chat background to #102030."),
)
# The arcane specialization (player_specs, structs.h), which the traveller takes to set its casting
# speed.
SPECIALIZATION_ARCANE = 17
# The archery specialization, which the traveller then takes to set its shooting speed, and keeps.
SPECIALIZATION_ARCHERY = 15
# The tactics SETTINGS picks, as the character file stores them (TACTICS_AGGRESSIVE, utils.h).
TACTICS_AGGRESSIVE = 4
# The shooting speed SPEED_SETTINGS picks, as the character file stores it (SHOOTING_FAST, utils.h).
SHOOTING_FAST = 3
# The casting speed SPEED_SETTINGS picks, as the character file stores it (CASTING_FAST, utils.h).
CASTING_FAST = 3
# The speed settings each specialization allows, with their replies (do_casting, do_shooting).
SPEED_SETTINGS = (
    (SPECIALIZATION_ARCANE, "set casting fast", "You are now using fast casting."),
    (SPECIALIZATION_ARCHERY, "set shooting fast", "You are now using fast shooting."),
)
# The description the traveller types in the editor, line by line.
DESCRIPTION_LINES = ("A squat orc with a ledger under one arm.", "She counts everything twice.")
# Values the implementor sets with wizset, each away from rotstool's value.
WIZSET_VALUES = (("height", 120), ("weight", 7300), ("exp", 1400000), ("rp_flag", 3))
# The exploit note the implementor records (wizutil note, act_wiz.cpp).
EXPLOIT_NOTE = "met the round tripper"
# What the traveller reads as its protection from fire lands (mystic.cpp).
PROTECTED_REPLY = "You feel resistant to fire!"
# The type the character file stores for protection's affect (SPELL_PROTECTION, spells.h).
SPELL_PROTECTION = 89
# The modifier protection from fire gives that affect (RESIST_FIRE, structs.h).
RESIST_FIRE = 1
# The protection spell's other outcomes for the traveller.
PROTECTION_REFUSALS = ["You are already", "You can't", "Nobody", "You don't have"]

# The leather bags: the outer one carried, the inner one in it, the bead in the inner one.
BAG_KEYWORD = "bag"
# The zone-27 orc the traveller recruits (mob/27.mob).
RECRUIT_VNUM = 2700
# The keyword the traveller's recruit and order commands name the recruit by.
RECRUIT_KEYWORD = "gashface"
# The recruit's short description, as give and load print it.
RECRUIT_SHORT_DESCRIPTION = "a gash-faced recruit"
# The armour the recruit wears (obj/27.obj): an iron ring, a bone ring and a tooth necklace.
RECRUIT_ARMOUR_VNUMS = (2700, 2701, 2702)
# The warg the traveller leads (mob/27.mob).
WARG_VNUM = 2706
# The keyword the traveller's lead command names the warg by.
WARG_KEYWORD = "tawny"
# What the traveller reads as the recruit joins it (do_recruit, act_othe.cpp).
JOINS_COMPANY_REPLY = f"{capitalised(RECRUIT_SHORT_DESCRIPTION)} joins the company of {TRAVELLER.name}."
# What the traveller reads as it leads the warg (do_lead, act_move.cpp).
LEADS_WARG_REPLY = "You grab a tawny warg and start leading her."

# The commands whose replies are the traveller's own view of itself.
PLAYER_COMMANDS = (
    "score",
    "info",
    "practice",
    "alias",
    "set",
    "colour",
    "exploits",
    "equipment",
    "inventory",
    "affections",
    f"look in {BAG_KEYWORD}",
    "look self",
)
# The start of what the innkeeper's random action shows the room: receptionist (objsave.cpp) acts
# on about one command in 31 in its room, so its lines are not part of any reply.
INNKEEPER_ACTION_START = "The harness innkeeper "
# What an orc reads in `info` and `affections` while the sun is up where it stands (SUN_PENALTY,
# utils.h; act_info.cpp). A boot takes the time of day from the wall clock (reset_time, db.cpp), so
# across a service stop this line can come or go whatever was saved.
SUN_PENALTY_REPLY = "You feel weak under the intensity of light."
# Lines of `stat player` that change with the clock, whatever was saved.
CLOCK_STAT_PATTERN = re.compile(r"^(Created: |Default position: |Delay command:)")
# The `stat player` flags line; group 1 holds the flag names.
PLAYER_FLAGS_STAT_PATTERN = re.compile(r"^PLR: +(.*?)\.?$")
# PLR_CRASH's name in that line (player_bits, consts.cpp): a marker any change to what the
# character carries sets and its next object save clears (Crash_crashsave, objsave.cpp), not a
# saved value.
CRASH_FLAG_NAME = "CSH"
# The `stat player` line naming the followers (do_stat_character, act_wiz.cpp).
FOLLOWERS_STAT_PATTERN = re.compile(r"^(Master is: .*, Followers are: )(.*)$")
# The prompt the traveller's replies end with.
PROMPT_PATTERN = re.compile(r"^\S*:\S*>")


class SavedCharacter(NamedTuple):
    """One character's saved files and its account's preferences, parsed, as one save left them."""

    # <name>.character.json.
    character: dict
    # <name>.objects.json.
    objects: dict
    # <name>.exploits.json.
    exploits: dict
    # The preferences account.json holds for the account (ppc_read_from_character).
    preferences: dict


class AllowedDifference(NamedTuple):
    """A saved field that may differ between two saves of an unchanged character, and why."""

    # The SavedCharacter field, then the keys down to the value, such as ("character", "timers").
    path: tuple[str, ...]
    # The code that changes it, so a reader can check the allowance.
    reason: str


# Fields every save writes from the clock, so two saves of an unchanged character differ in them.
ALLOWED_ON_EVERY_PATH = (
    AllowedDifference(("character", "timers", "last_logon"), "char_to_store (db.cpp) stamps every save"),
    AllowedDifference(("character", "timers", "played_seconds"), "char_to_store adds the time since login"),
    AllowedDifference(("objects", "rent", "time"), "Crash_crashsave and Crash_rentsave (objsave.cpp) stamp it"),
)
# Bug: every object save writes these rent fields without setting them (Crash_rentsave and
# Crash_crashsave, objsave.cpp), so they hold whatever was on the stack. Nothing reads them.
UNSET_ON_EVERY_SAVE = tuple(
    AllowedDifference(("objects", "rent", field), "Bug: written unset by every object save")
    for field in ("nitems", "spare0", "spare1", "spare2", "spare3", "spare4", "spare5", "spare6", "spare7")
)
# Bug: Crash_crashsave (a service stop, a mortal's quit) also leaves these unset. A login charges
# no rent for its saves, so the garbage cost is never read.
UNSET_ON_A_CRASH_SAVE = tuple(
    AllowedDifference(("objects", "rent", field), "Bug: written unset by Crash_crashsave")
    for field in ("net_cost_per_hour", "gold")
)
# What may differ between two rent saves.
ALLOWED_ACROSS_RENTS = ALLOWED_ON_EVERY_PATH + UNSET_ON_EVERY_SAVE
# What may differ between two Crash_crashsave saves.
ALLOWED_ACROSS_CRASH_SAVES = ALLOWED_ACROSS_RENTS + UNSET_ON_A_CRASH_SAVE


def read_saved_character(lib_dir: Path, name: str) -> SavedCharacter:
    """Return the character's three saved files and its account's preferences, parsed."""
    files = {}
    for kind in ("character", "objects", "exploits"):
        # The game writes an accented letter as the one Latin-1 byte the player typed
        # (escape_json_string, json_utils.cpp), which is not valid UTF-8.
        saved_text = account_file(lib_dir, name, kind).read_text(encoding="latin-1")
        files[kind] = json.loads(saved_text)

    account_text = (lib_dir / HARNESS_ACCOUNT_FILE).read_text(encoding="utf-8")
    preferences = json.loads(account_text)["preferences"]
    # Each login adds the saved followers in file order at the head of the list (add_follower,
    # handler.cpp), so the next save lists them reversed: only which followers there are counts.
    files["objects"]["followers"].sort(key=json.dumps)
    return SavedCharacter(files["character"], files["objects"], files["exploits"], preferences)


def flattened(value: object, path: tuple[str, ...] = ()) -> dict[tuple[str, ...], object]:
    """Return every leaf of a parsed JSON value keyed by its path; list positions become keys."""
    if isinstance(value, dict):
        children = value.items()
    elif isinstance(value, (list, tuple)):
        children = ((str(index), child) for index, child in enumerate(value))
    else:
        return {path: value}

    leaves: dict[tuple[str, ...], object] = {}
    for key, child in children:
        child_leaves = flattened(child, (*path, key))
        leaves.update(child_leaves)

    return leaves


def unexplained_differences(
    first: SavedCharacter, second: SavedCharacter, allowed: Iterable[AllowedDifference]
) -> list[str]:
    """Return 'path: first -> second' for each leaf that differs and no allowance covers."""
    allowed_paths = {difference.path for difference in allowed}
    first_fields = first._asdict()
    second_fields = second._asdict()
    first_leaves = flattened(first_fields)
    second_leaves = flattened(second_fields)
    differing = sorted(
        path
        for path in first_leaves.keys() | second_leaves.keys()
        if first_leaves.get(path) != second_leaves.get(path)
    )
    return [
        f"{'.'.join(path)}: {first_leaves.get(path)!r} -> {second_leaves.get(path)!r}"
        for path in differing
        if path not in allowed_paths
    ]


def checked_command(session: GameSession, line: str, reply: str) -> None:
    """Send line and assert the session read reply."""
    answered = reply_to(session, line, [reply])
    assert reply in answered, answered


def give_gear(implementor: GameSession, traveller: GameSession) -> None:
    """Give the traveller a cap to wear and a bag holding a bag holding a bead."""
    give_new_object(implementor, world.OBJECT_LEATHER_CAP, "cap", TRAVELLER_KEYWORD, shown_recipient=TRAVELLER.name)
    for _ in range(2):
        give_new_object(
            implementor, world.OBJECT_LEATHER_BAG, BAG_KEYWORD, TRAVELLER_KEYWORD, shown_recipient=TRAVELLER.name
        )

    give_new_object(implementor, world.OBJECT_COPPER_BEAD, "bead", TRAVELLER_KEYWORD, shown_recipient=TRAVELLER.name)
    cap_worn = WEAR_HEAD_FORMAT.format(world.OBJECT_LEATHER_CAP_SHORT_DESCRIPTION)
    checked_command(traveller, "wear cap", cap_worn)
    bead_put = PUT_FORMAT.format(world.OBJECT_COPPER_BEAD_SHORT_DESCRIPTION, world.OBJECT_LEATHER_BAG_SHORT_DESCRIPTION)
    checked_command(traveller, f"put bead {BAG_KEYWORD}", bead_put)
    bag_put = PUT_FORMAT.format(world.OBJECT_LEATHER_BAG_SHORT_DESCRIPTION, world.OBJECT_LEATHER_BAG_SHORT_DESCRIPTION)
    checked_command(traveller, f"put {BAG_KEYWORD} 2.{BAG_KEYWORD}", bag_put)


def gather_followers(implementor: GameSession, traveller: GameSession) -> None:
    """Have the traveller recruit an orc wearing three pieces of armour and lead a warg."""
    load_mob(implementor, RECRUIT_VNUM, RECRUIT_SHORT_DESCRIPTION)
    load_mob(implementor, WARG_VNUM)
    checked_command(traveller, f"recruit {RECRUIT_KEYWORD}", JOINS_COMPANY_REPLY)
    checked_command(traveller, f"lead {WARG_KEYWORD}", LEADS_WARG_REPLY)
    for vnum in RECRUIT_ARMOUR_VNUMS:
        load_object(implementor, vnum)

    given = implementor.command(f"give all {RECRUIT_KEYWORD}")
    assert given.text.count(f"to {RECRUIT_SHORT_DESCRIPTION}.") == len(RECRUIT_ARMOUR_VNUMS), given.text
    checked_command(traveller, f"order {RECRUIT_KEYWORD} wear all", ORDER_DONE_REPLY)


def write_description(traveller: GameSession) -> None:
    """Type DESCRIPTION_LINES as the traveller's description in the editor and save it."""
    opened = reply_to(traveller, "set description", [EDITOR_OPENED], settle=EDITOR_SETTLE_SECONDS)
    assert EDITOR_OPENED in opened, opened
    for line in DESCRIPTION_LINES:
        typed = reply_to(traveller, line, [TEXT_EDITOR_PROMPT], settle=EDITOR_SETTLE_SECONDS)
        assert TEXT_EDITOR_PROMPT in typed, typed

    traveller.command("%e")


def set_every_saved_field(implementor: GameSession, traveller: GameSession) -> None:
    """Give the traveller a value away from its default in each saved field a command can set.

    The implementor must stand in the traveller's room.
    """
    for keyword, command in ALIASES:
        added_reply = ALIAS_ADDED_FORMAT.format(keyword)
        checked_command(traveller, f"alias {keyword} {command}", added_reply)

    for line, reply in SETTINGS:
        checked_command(traveller, line, reply)

    write_description(traveller)

    for specialization, line, reply in SPEED_SETTINGS:
        wizset(implementor, TRAVELLER_KEYWORD, "specialization", specialization, shown_name=TRAVELLER.name)
        checked_command(traveller, line, reply)

    for field, value in WIZSET_VALUES:
        wizset(implementor, TRAVELLER_KEYWORD, field, value, shown_name=TRAVELLER.name)

    noted = implementor.command(f"wizutil note {TRAVELLER_KEYWORD} {EXPLOIT_NOTE}")
    assert noted.contains("OK."), noted.text
    protected = cast_until_it_lands(traveller, "cast 'protection' fire", [PROTECTED_REPLY, *PROTECTION_REFUSALS])
    assert PROTECTED_REPLY in protected, protected
    give_gear(implementor, traveller)
    gather_followers(implementor, traveller)


def assert_saved_every_set_value(saved: SavedCharacter, *, with_gear: bool) -> None:
    """Assert the save holds each value set_every_saved_field set; the gear and followers too if with_gear."""
    character = saved.character
    stored = TRAVELLER.stored
    wizset_values = dict(WIZSET_VALUES)
    assert character["title"] == TITLE, character["title"]
    assert character["description"].split() == " ".join(DESCRIPTION_LINES).split(), character["description"]
    identity = character["identity"]
    assert (identity["height"], identity["weight"]) == (wizset_values["height"], wizset_values["weight"]), identity
    assert character["progression"]["alignment"] == stored.alignment, character["progression"]
    points = character["points"]
    assert (points["gold"], points["experience"]) == (stored.gold, wizset_values["exp"]), points
    assert points["spirit"] < stored.spirit, points
    conditions = {"drunk": stored.drunk, "full": stored.hunger, "thirst": stored.thirst}
    assert character["conditions"] == conditions, character["conditions"]
    state = character["state"]
    saved_settings = (state["wimp_level"], state["rp_flag"], state["specialization"])
    assert saved_settings == (WIMPY_HIT_POINTS, wizset_values["rp_flag"], SPECIALIZATION_ARCHERY), state
    saved_modes = (state["tactics"], state["shooting"], state["casting"])
    assert saved_modes == (TACTICS_AGGRESSIVE, SHOOTING_FAST, CASTING_FAST), state
    preferences = set(character["flags"]["preferences"])
    assert {"brief", "compact", "notell", "latin1", "color"} <= preferences, preferences
    assert "spinner" not in preferences, preferences
    assert character["skills"] == dict(TRAVELLER.skills), character["skills"]
    saved_affects = [(affect["type"], affect["modifier"]) for affect in character["affects"]]
    assert saved_affects == [(SPELL_PROTECTION, RESIST_FIRE)], character["affects"]
    assert {"say", "tell", "chat"} <= character["colors"].keys(), character["colors"]
    saved_aliases = [(alias["keyword"], alias["command"]) for alias in saved.objects["aliases"]]
    assert saved_aliases == list(reversed(TYPED_ALIASES)), saved_aliases
    assert EXPLOIT_NOTE in [record["victim_name"] for record in saved.exploits["records"]], saved.exploits
    assert {"say", "tell", "chat"} <= saved.preferences["colors"].keys(), saved.preferences
    if with_gear:
        saved_vnums = sorted(entry["item_number"] for entry in saved.objects["objects"])
        expected_vnums = sorted(
            [world.OBJECT_LEATHER_CAP, world.OBJECT_LEATHER_BAG, world.OBJECT_LEATHER_BAG, world.OBJECT_COPPER_BEAD]
        )
        assert saved_vnums == expected_vnums, saved.objects["objects"]
        followers = {follower["fol_vnum"]: follower for follower in saved.objects["followers"]}
        assert sorted(followers) == [RECRUIT_VNUM, WARG_VNUM], saved.objects["followers"]
        recruit_gear = sorted(entry["item_number"] for entry in followers[RECRUIT_VNUM]["objects"])
        assert recruit_gear == list(RECRUIT_ARMOUR_VNUMS), followers[RECRUIT_VNUM]


def reply_lines(session: GameSession, line: str) -> list[str]:
    """Return the lines of session's reply to line, without the prompt, blanks or the innkeeper's actions."""
    reply = session.command(line)
    reply_text_lines = reply.text.splitlines()
    return [
        text_line.rstrip()
        for text_line in reply_text_lines
        if text_line.strip()
        and not text_line.startswith(INNKEEPER_ACTION_START)
        and text_line.strip() != SUN_PENALTY_REPLY
        and not PROMPT_PATTERN.match(text_line)
    ]


def without_crash_flag(stat_line: str) -> str:
    """Return a `stat` line with PLR_CRASH left out of its player flags; any other line unchanged."""
    match = PLAYER_FLAGS_STAT_PATTERN.match(stat_line)
    if match is None:
        return stat_line

    flags_text = match.group(1)
    flag_names = flags_text.split()
    flags = [flag for flag in flag_names if flag not in (CRASH_FLAG_NAME, "<NONE>")]
    return "PLR: " + (" ".join(flags) or "<NONE>")


def followers_sorted(stat_line: str) -> str:
    """Return a `stat` line with its followers in name order, as read_saved_character orders the saved ones.

    Any other line comes back unchanged.
    """
    match = FOLLOWERS_STAT_PATTERN.match(stat_line)
    if match is None:
        return stat_line

    follower_text = match.group(2)
    unsorted_names = follower_text.split(", ")
    names = sorted(unsorted_names)
    label = match.group(1)
    joined_names = ", ".join(names)
    return label + joined_names


def comparable_stat_line(text_line: str) -> str:
    """Return a `stat` line without trailing space, PLR_CRASH or follower order."""
    trimmed = text_line.rstrip()
    without_crash = without_crash_flag(trimmed)
    return followers_sorted(without_crash)


def seen_by_the_player(
    implementor: GameSession, traveller: GameSession, name: str = TRAVELLER.name
) -> dict[str, list[str]]:
    """Return what the traveller's own commands show it, and the implementor's stat of it by name."""
    traveller.drain(SETTLE_SECONDS)
    implementor.drain(SETTLE_SECONDS)
    seen = {command: reply_lines(traveller, command) for command in PLAYER_COMMANDS}
    stat_name = name.lower()
    stat_text = read_stat(implementor, f"player {stat_name}")
    stat_lines = stat_text.splitlines()
    seen["stat"] = [
        comparable_stat_line(text_line)
        for text_line in stat_lines
        if text_line.strip()
        and not text_line.startswith(INNKEEPER_ACTION_START)
        and not CLOCK_STAT_PATTERN.match(text_line.lstrip())
        and not PROMPT_PATTERN.match(text_line)
    ]
    return seen


def views_that_differ(
    before: Mapping[str, Sequence[str]], after: Mapping[str, Sequence[str]]
) -> dict[str, tuple[Sequence[str], Sequence[str]]]:
    """Return each command whose lines differ between two views, with both views' lines."""
    return {
        command: (before.get(command, []), after.get(command, []))
        for command in before.keys() | after.keys()
        if before.get(command) != after.get(command)
    }


def rent(traveller: GameSession) -> None:
    """Rent at the harness innkeeper and assert the rent ended the traveller's play."""
    rented = reply_to(traveller, "rent", [CHARACTER_MENU_PROMPT, INNKEEPER_TELLS_START])
    assert RENTED_REPLY in rented and CHARACTER_MENU_PROMPT in rented, rented
    traveller.close()


def set_up_traveller(server) -> tuple[GameSession, GameSession]:
    """Log in the implementor and the traveller, set every field, and return both sessions."""
    implementor = server.login(IMPLEMENTOR.name)
    traveller = server.login(TRAVELLER.name)
    goto(implementor, ROOM_WARBAND_INN, ROOM_WARBAND_INN_NAME, exact=False)
    set_every_saved_field(implementor, traveller)
    return implementor, traveller


@pytest.mark.schedule("affect-hours")
@pytest.mark.characters(IMPLEMENTOR, TRAVELLER)
@pytest.mark.world_resets(MobReset(world.MOB_INNKEEPER, ROOM_WARBAND_INN))
def test_a_rent_and_return_brings_back_everything_the_character_saved(server) -> None:
    """Pins that a rent and a login bring back every saved field, and the player sees the same.

    The traveller also carries gear nested two bags deep, a recruit in armour and a led warg. No hour
    passes, so rent costs nothing and nothing regenerates or wears off; the protection cast is
    repeated past a lost concentration.
    """
    implementor, traveller = set_up_traveller(server)
    seen_before = seen_by_the_player(implementor, traveller)

    rent(traveller)
    first = read_saved_character(server.lib_dir, TRAVELLER.name)
    assert_saved_every_set_value(first, with_gear=True)

    traveller = server.login(TRAVELLER.name)
    seen_after = seen_by_the_player(implementor, traveller)
    assert views_that_differ(seen_before, seen_after) == {}
    rent(traveller)
    second = read_saved_character(server.lib_dir, TRAVELLER.name)
    assert unexplained_differences(first, second, ALLOWED_ACROSS_RENTS) == []


# What the gear views show after a mortal's quit and login: it dropped everything it carried, so
# the bag it looks in is the one on the floor.
GEAR_VIEWS_AFTER_A_QUIT = {
    "equipment": ["You are using:", " Nothing."],
    "inventory": ["You are carrying:"],
    f"look in {BAG_KEYWORD}": ["bag (here) :", world.OBJECT_LEATHER_BAG_SHORT_DESCRIPTION],
}
# The lines of `info` and `stat` a quit changes: the weight carried, the counts of items, and the
# followers, who stay behind.
QUIT_CHANGED_LINE_PATTERN = re.compile(r"carrying [\d.]+lb\.$|^Carried: weight|^Master is: ")
# The exploit record rename_char (db.cpp) adds, naming the old and new names.
RENAME_EXPLOIT_FORMAT = "Name: {}->{}"


@pytest.mark.schedule("affect-hours")
@pytest.mark.characters(IMPLEMENTOR, TRAVELLER)
@pytest.mark.world_resets(MobReset(world.MOB_INNKEEPER, ROOM_WARBAND_INN))
def test_a_service_stop_brings_back_everything_the_character_saved(server) -> None:
    """Pins that a service stop and a login bring back every saved field, and the player sees the same.

    As the rent test, but the server is stopped with the traveller still playing, as a service stop
    stops it, and booted again on the same lib; then once more after the login. The stops save it
    through save_players_before_shutdown (comm.cpp).
    """
    implementor, traveller = set_up_traveller(server)
    seen_before = seen_by_the_player(implementor, traveller)

    server.restart()
    first = read_saved_character(server.lib_dir, TRAVELLER.name)
    assert_saved_every_set_value(first, with_gear=True)

    implementor = server.login(IMPLEMENTOR.name)
    traveller = server.login(TRAVELLER.name)
    goto(implementor, ROOM_WARBAND_INN, ROOM_WARBAND_INN_NAME, exact=False)
    seen_after = seen_by_the_player(implementor, traveller)
    assert views_that_differ(seen_before, seen_after) == {}
    server.restart()
    second = read_saved_character(server.lib_dir, TRAVELLER.name)
    assert unexplained_differences(first, second, ALLOWED_ACROSS_CRASH_SAVES) == []


@pytest.mark.schedule("affect-hours")
@pytest.mark.characters(IMPLEMENTOR, TRAVELLER)
@pytest.mark.world_resets(MobReset(world.MOB_INNKEEPER, ROOM_WARBAND_INN))
def test_a_mortals_quit_and_login_bring_back_everything_but_what_it_carried(server) -> None:
    """Pins what a mortal's quit keeps: everything saved but its gear and followers.

    do_quit (act_othe.cpp) takes a mortal out of the game before it saves it, so its gear falls
    to the floor, its followers stay behind and the save holds neither. Only the views of what it
    carried differ after the login.
    """
    implementor, traveller = set_up_traveller(server)
    seen_before = seen_by_the_player(implementor, traveller)

    quitting = reply_to(traveller, "quit", [QUIT_DROP_REPLY])
    assert QUIT_DROP_REPLY in quitting, quitting
    traveller.close()
    first = read_saved_character(server.lib_dir, TRAVELLER.name)
    assert_saved_every_set_value(first, with_gear=False)
    assert first.objects["objects"] == [] and first.objects["followers"] == [], first.objects

    traveller = server.login(TRAVELLER.name)
    seen_after = seen_by_the_player(implementor, traveller)
    for view, lines in GEAR_VIEWS_AFTER_A_QUIT.items():
        assert seen_after[view] == lines, seen_after[view]

    for view in ("info", "stat"):
        before_lines = seen_before.pop(view)
        after_lines = seen_after.pop(view)
        assert len(before_lines) == len(after_lines), (before_lines, after_lines)
        changed = [pair for pair in zip(before_lines, after_lines) if pair[0] != pair[1]]
        assert all(QUIT_CHANGED_LINE_PATTERN.search(line) for pair in changed for line in pair), changed

    differing = views_that_differ(seen_before, seen_after)
    assert sorted(differing) == sorted(GEAR_VIEWS_AFTER_A_QUIT), differing
    quitting = reply_to(traveller, "quit", [QUIT_DROP_REPLY])
    assert QUIT_DROP_REPLY in quitting, quitting
    traveller.close()
    second = read_saved_character(server.lib_dir, TRAVELLER.name)
    assert unexplained_differences(first, second, ALLOWED_ACROSS_CRASH_SAVES) == []


@pytest.mark.schedule("affect-hours")
@pytest.mark.characters(IMPLEMENTOR, TRAVELLER)
@pytest.mark.world_resets(MobReset(world.MOB_INNKEEPER, ROOM_WARBAND_INN))
def test_a_renamed_character_keeps_everything_it_saved_through_a_rent_and_return(server) -> None:
    """Pins that a rename keeps every saved field with the character, under its new name.

    The implementor renames the traveller while it plays, and it rents. The save under the new name
    keeps the idnum and records the rename as an exploit; no file under the old name remains. It
    logs in under the new name through the account dialogue.
    """
    implementor, traveller = set_up_traveller(server)
    idnum = read_saved_character(server.lib_dir, TRAVELLER.name).character["identity"]["idnum"]
    renamed = implementor.command(f"wizset player {TRAVELLER_KEYWORD} name {RENAMED_NAME}")
    assert RENAME_DONE_REPLY in renamed.text, renamed.text
    seen_before = seen_by_the_player(implementor, traveller, RENAMED_NAME)

    rent(traveller)
    first = read_saved_character(server.lib_dir, RENAMED_NAME)
    assert_saved_every_set_value(first, with_gear=True)
    assert first.character["character_name"] == RENAMED_NAME, first.character["character_name"]
    assert first.character["identity"]["idnum"] == idnum, first.character["identity"]
    rename_record = RENAME_EXPLOIT_FORMAT.format(TRAVELLER.name, RENAMED_NAME)
    assert rename_record in [record["victim_name"] for record in first.exploits["records"]], first.exploits
    old_file_matches = (server.lib_dir / "accounts").glob(f"*/*/{TRAVELLER_KEYWORD}.*")
    old_files = sorted(old_file_matches)
    assert old_files == [], old_files

    renamed_character = dataclasses.replace(TRAVELLER, name=RENAMED_NAME)
    with playing_connection(server.handle, server.run_dir, renamed_character) as returned:
        seen_after = seen_by_the_player(implementor, returned, RENAMED_NAME)
        assert views_that_differ(seen_before, seen_after) == {}
        rent(returned)

    second = read_saved_character(server.lib_dir, RENAMED_NAME)
    assert unexplained_differences(first, second, ALLOWED_ACROSS_RENTS) == []
