"""What a quit, a lost link and a death write to a player's saved files.

Each writes the character and the belongings separately, or one of them alone. The files are read
while the server runs, before a later save can hide which of them was written.
"""

from __future__ import annotations

from typing import TYPE_CHECKING

import pytest

from rots_harness import world
from rots_harness.characters import IMPLEMENTOR, Character
from rots_harness.game_log import wait_for_log_count
from rots_harness.game_text import NEW_BODY_MESSAGE
from rots_harness.immortal_commands import give_new_object, goto, load_object
from rots_harness.legacy_files import RENT_CRASH
from rots_harness.saved_files import (
    CARRIED_WEAR_POSITION,
    HEAD_WEAR_POSITION,
    read_saved_character,
    saved_load_room,
    saved_wear_positions,
)

if TYPE_CHECKING:
    from pathlib import Path

    from conftest import HarnessServer
    from rots_harness.session import GameSession

pytestmark = [pytest.mark.scenario, pytest.mark.save_triggers]

# A mortal who starts in the middle of the arena.
PORTER = Character(
    name="Testporter", race="human", sex="male", level=10, load_room=world.ROOM_ARENA_CENTRE, class_name="warrior"
)
# The keyword the implementor gives the porter things by, and slays them by.
PORTER_KEYWORD = PORTER.name.lower()
# The rent code of an immortal's quit (RENT_QUIT, src/structs.h).
RENT_QUIT = 6


def saved_rent_code(lib_dir: Path, name: str) -> int:
    """Return how the character's belongings file says it was saved."""
    return read_saved_character(lib_dir, name).objects["rent"]["rentcode"]


def equip_the_porter(implementor: GameSession, porter: GameSession) -> None:
    """Give the porter a cap, which they wear, and a bag, which they carry."""
    goto(implementor, world.ROOM_ARENA_CENTRE, world.ROOM_ARENA_CENTRE_NAME)
    give_new_object(implementor, world.OBJECT_LEATHER_CAP, "cap", PORTER_KEYWORD, shown_recipient=PORTER.name)
    give_new_object(implementor, world.OBJECT_LEATHER_BAG, "bag", PORTER_KEYWORD, shown_recipient=PORTER.name)
    worn = porter.command("wear cap")
    assert worn.contains(world.OBJECT_LEATHER_CAP_SHORT_DESCRIPTION), worn.text


@pytest.mark.schedule("affect-hours")
@pytest.mark.characters(IMPLEMENTOR)
def test_a_quitting_immortals_gear_is_saved_before_it_is_taken_off(server: HarnessServer) -> None:
    """Pins that an immortal's quit stores what they wear and carry, as a quit, and gives it back.

    The gear is saved, then destroyed, then the character is saved. A gear save after the
    destruction would store nothing. Nothing draws.
    """
    implementor = server.login(IMPLEMENTOR.name)
    keyword = IMPLEMENTOR.name.lower()
    goto(implementor, world.ROOM_ARENA_WEST, world.ROOM_ARENA_WEST_NAME)
    for vnum in (world.OBJECT_LEATHER_CAP, world.OBJECT_LEATHER_BAG):
        load_object(implementor, vnum)
    worn = implementor.command("wear cap")
    assert worn.contains(world.OBJECT_LEATHER_CAP_SHORT_DESCRIPTION), worn.text

    implementor.quit()

    expected_positions = {world.OBJECT_LEATHER_CAP: HEAD_WEAR_POSITION, world.OBJECT_LEATHER_BAG: CARRIED_WEAR_POSITION}
    assert saved_rent_code(server.lib_dir, keyword) == RENT_QUIT
    assert saved_wear_positions(server.lib_dir, keyword) == expected_positions
    assert saved_load_room(server.lib_dir, keyword) == world.ROOM_ARENA_WEST
    equipment = server.login(IMPLEMENTOR.name).command("equipment")
    assert equipment.contains(world.OBJECT_LEATHER_CAP_SHORT_DESCRIPTION), equipment.text


@pytest.mark.schedule("affect-hours")
@pytest.mark.characters(IMPLEMENTOR, PORTER)
def test_a_lost_link_saves_the_character_and_not_the_belongings(server: HarnessServer) -> None:
    """Pins that losing the link writes the character file alone.

    The porter is given a cap and a bag, walks west and loses the connection. The character's
    file then names the west room, while the belongings file still lacks the cap and bag: under
    affect-hours no autosave runs. Nothing draws.
    """
    implementor = server.login(IMPLEMENTOR.name)
    porter = server.login(PORTER.name)
    equip_the_porter(implementor, porter)
    walked = porter.command("west")
    assert walked.room_name() == world.ROOM_ARENA_WEST_NAME, walked.text
    assert saved_load_room(server.lib_dir, PORTER.name) != world.ROOM_ARENA_WEST

    porter.close()
    wait_for_log_count(server.handle.log_path, f"Closing link to: {PORTER.name}", 1, exact=False)

    assert saved_load_room(server.lib_dir, PORTER.name) == world.ROOM_ARENA_WEST
    belongings = saved_wear_positions(server.lib_dir, PORTER.name)
    assert world.OBJECT_LEATHER_CAP not in belongings and world.OBJECT_LEATHER_BAG not in belongings, belongings


@pytest.mark.schedule("affect-hours")
@pytest.mark.characters(IMPLEMENTOR, PORTER)
def test_a_death_saves_belongings_without_the_gear_the_corpse_took(server: HarnessServer) -> None:
    """Pins that a death saves the player at once, after the corpse has taken their gear.

    A service stop saves the porter with a cap and a bag; after the restart they enter with
    both and the implementor slays them. The belongings file is then empty and the corpse holds
    the cap. slay draws nothing that decides this.
    """
    implementor = server.login(IMPLEMENTOR.name)
    porter = server.login(PORTER.name)
    equip_the_porter(implementor, porter)
    server.restart()
    held = {world.OBJECT_LEATHER_CAP, world.OBJECT_LEATHER_BAG}
    assert set(saved_wear_positions(server.lib_dir, PORTER.name)) == held

    implementor = server.login(IMPLEMENTOR.name)
    porter = server.login(PORTER.name)
    goto(implementor, world.ROOM_ARENA_CENTRE, world.ROOM_ARENA_CENTRE_NAME)
    slain = implementor.command(f"slay {PORTER_KEYWORD}").text
    assert "to pieces" in slain, slain
    porter.expect([NEW_BODY_MESSAGE])

    assert saved_wear_positions(server.lib_dir, PORTER.name) == {}
    assert saved_rent_code(server.lib_dir, PORTER.name) == RENT_CRASH
    in_corpse = implementor.command("look in corpse")
    assert in_corpse.contains(world.OBJECT_LEATHER_CAP_SHORT_DESCRIPTION), in_corpse.text
