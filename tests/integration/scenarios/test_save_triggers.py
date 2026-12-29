"""What a quit, a lost link, a death and a shutdown command write to a player's saved files.

Each writes the character and the belongings separately, or one of them alone. The files are read
before a later save can hide which of them was written: while the server runs or, for a shutdown
command, once it has ended.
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
# Each command that ends the server, and whether it asks for a reboot.
SHUTDOWN_COMMANDS = [
    pytest.param("shutdown", False, id="shutdown"),
    pytest.param("shutdown reboot", True, id="shutdown-reboot"),
]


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


def assert_the_porter_is_saved_in_the_west(server: HarnessServer) -> None:
    """Check that the porter's saved files name the west room, the cap worn and the bag carried."""
    assert saved_load_room(server.lib_dir, PORTER.name) == world.ROOM_ARENA_WEST
    expected_positions = {world.OBJECT_LEATHER_CAP: HEAD_WEAR_POSITION, world.OBJECT_LEATHER_BAG: CARRIED_WEAR_POSITION}
    assert saved_wear_positions(server.lib_dir, PORTER.name) == expected_positions


def assert_the_porter_comes_back_in_the_west(server: HarnessServer) -> None:
    """Log the porter in and check that they stand in the west room with the cap on and the bag."""
    returned = server.login(PORTER.name)
    looked = returned.command("look")
    assert looked.room_name() == world.ROOM_ARENA_WEST_NAME, looked.text
    equipment = returned.command("equipment")
    assert equipment.contains(world.OBJECT_LEATHER_CAP_SHORT_DESCRIPTION), equipment.text
    inventory = returned.command("inventory")
    assert inventory.contains(world.OBJECT_LEATHER_BAG_SHORT_DESCRIPTION), inventory.text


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


@pytest.mark.schedule("affect-hours")
@pytest.mark.characters(IMPLEMENTOR, PORTER)
@pytest.mark.parametrize(("command", "reboot"), SHUTDOWN_COMMANDS)
def test_a_shutdown_command_saves_a_connected_players_room_and_gear(
    server: HarnessServer, command: str, reboot: bool
) -> None:
    """Pins that shutdown and shutdown reboot save a connected player's room, worn cap and bag.

    The porter is given a cap and a bag, walks west and stays connected as the implementor types
    the command. Until then no save holds the west room, the cap or the bag: under affect-hours no
    autosave runs. The files then hold all three, and the porter finds them after the next boot.
    The room is written twice, by the command's save and as the connection closes, so losing only
    one of the two does not show here. Nothing draws.
    """
    implementor = server.login(IMPLEMENTOR.name)
    porter = server.login(PORTER.name)
    equip_the_porter(implementor, porter)
    walked = porter.command("west")
    assert walked.room_name() == world.ROOM_ARENA_WEST_NAME, walked.text
    assert saved_load_room(server.lib_dir, PORTER.name) != world.ROOM_ARENA_WEST
    assert saved_wear_positions(server.lib_dir, PORTER.name) == {}

    implementor.send_line(command)
    server.wait_for_own_shutdown(reboot=reboot)

    assert_the_porter_is_saved_in_the_west(server)
    server.restart()
    assert_the_porter_comes_back_in_the_west(server)


@pytest.mark.schedule("affect-hours")
@pytest.mark.characters(IMPLEMENTOR, PORTER)
@pytest.mark.parametrize(("command", "reboot"), SHUTDOWN_COMMANDS)
def test_a_shutdown_command_saves_a_link_dead_players_room_and_gear(
    server: HarnessServer, command: str, reboot: bool
) -> None:
    """Pins that shutdown and shutdown reboot save a player whose link is lost, gear included.

    The autosave and a service stop save only connected players (Crash_save_all). The porter is
    given a cap and a bag and loses the connection, which saves the character alone, then is
    teleported west. No save holds the west room, the cap or the bag until the implementor types
    the command. The files then hold all three, and the porter finds them after the next boot.
    Nothing draws.
    """
    implementor = server.login(IMPLEMENTOR.name)
    porter = server.login(PORTER.name)
    equip_the_porter(implementor, porter)
    porter.close()
    wait_for_log_count(server.handle.log_path, f"Closing link to: {PORTER.name}", 1, exact=False)
    implementor.command(f"teleport {PORTER_KEYWORD} {world.ROOM_ARENA_WEST}")
    goto(implementor, world.ROOM_ARENA_WEST, world.ROOM_ARENA_WEST_NAME)
    looked = implementor.command("look")
    assert looked.contains(PORTER.name), looked.text
    # As its sockets close, the server frees the porter but leaves them in their room, and then
    # tells the rooms of the others that they lost their links: nobody may stand beside the porter.
    goto(implementor, world.ROOM_ARENA_CENTRE, world.ROOM_ARENA_CENTRE_NAME)
    assert saved_load_room(server.lib_dir, PORTER.name) != world.ROOM_ARENA_WEST
    assert saved_wear_positions(server.lib_dir, PORTER.name) == {}

    implementor.send_line(command)
    server.wait_for_own_shutdown(reboot=reboot)

    assert_the_porter_is_saved_in_the_west(server)
    server.restart()
    assert_the_porter_comes_back_in_the_west(server)
