"""Known account-menu and account-tool bugs, each pinned as a strict xfail of the correct behaviour.

Each pin turns into a failure (XPASS) the day its bug is fixed.
"""

from __future__ import annotations

import pytest

from rots_harness import world
from rots_harness.accounts import closes_within, playing_connection
from rots_harness.characters import IMPLEMENTOR, Character
from rots_harness.immortal_commands import load_mob

pytestmark = [pytest.mark.scenario, pytest.mark.account_menu, pytest.mark.real_login]

# A level-20 human warrior whose name is also a keyword of mob 1132, the bystander orc; it plays
# in Arena West, away from the implementor.
BYSTANDER = Character(
    name="Bystander", race="human", sex="male", level=20, load_room=world.ROOM_ARENA_WEST, class_name="warrior"
)
# The bystander orc's line in a room.
BYSTANDER_ORC_IN_ROOM = "A bystander orc loiters here, involved in nothing."
# The password do_delete requires after the character's name (act_wiz.cpp).
DELETE_PASSWORD = "rots"
# Seconds the server is given to close the deleted player's connection.
CLOSE_TIMEOUT_SECONDS = 5.0


@pytest.mark.account_menu_store
@pytest.mark.xfail(
    strict=True,
    raises=AssertionError,
    reason="`delete <player> rots` should delete and disconnect that player; it extracts a mob answering to "
    "the name in the implementor's room instead and leaves the player connected",
)
@pytest.mark.characters(IMPLEMENTOR, BYSTANDER)
def test_delete_disconnects_the_named_player_and_leaves_a_mob_of_the_same_keyword(server) -> None:
    """Bug: delete extracts a mob of the player's keyword and leaves the player connected.

    do_delete finds the character to disconnect with get_char_vis (act_wiz.cpp:3199-3208), which
    looks in the implementor's room first and matches mob keywords, where `wizset player` uses
    get_player_vis. With the bystander orc in the implementor's room, `delete bystander rots`
    extracts the orc, leaves the player Bystander connected, and still deletes Bystander's records;
    its next save prints `Error: you are not being saved.  Please contact an immortal.` (save_char,
    db.cpp:3487-3496). Correct: the player is disconnected and the orc stays.
    """
    implementor = server.login(IMPLEMENTOR.name)
    with playing_connection(server.handle, server.run_dir, BYSTANDER) as bystander:
        load_mob(implementor, world.MOB_BYSTANDER_ORC, world.MOB_BYSTANDER_ORC_SHORT_DESCRIPTION)
        before = implementor.command("look")
        assert BYSTANDER_ORC_IN_ROOM in before.text, before.text

        implementor.command(f"delete {BYSTANDER.name.lower()} {DELETE_PASSWORD}")

        after = implementor.command("look")
        assert BYSTANDER_ORC_IN_ROOM in after.text, after.text
        assert closes_within(bystander, CLOSE_TIMEOUT_SECONDS), "the deleted player's connection stayed open"
