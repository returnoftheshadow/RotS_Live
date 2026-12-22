"""Logging in with a character whose player ID another character in the game also has.

Every character should have a player ID of its own, but a few old ones share one. The scenarios
give a character another's ID in its saved file while the server is down, which is also how staff
can give one of them a new ID.
"""

from __future__ import annotations

import json
from typing import TYPE_CHECKING

import pytest

if TYPE_CHECKING:
    from conftest import HarnessServer

from rots_harness import world
from rots_harness.accounts import account_connection, playing_connection
from rots_harness.characters import HARNESS_EMAIL, HARNESS_PASSWORD, IMPLEMENTOR, Character
from rots_harness.saved_files import account_file
from rots_harness.session import (
    ACCOUNT_MENU_PLAY,
    ACCOUNT_MENU_PROMPT,
    CHARACTER_CHOICE_PROMPT,
    CHARACTER_MENU_PROMPT,
    LOGIN_PASSWORD_PROMPT,
    GameSession,
)

pytestmark = [pytest.mark.scenario, pytest.mark.account_menu, pytest.mark.account_menu_sessions, pytest.mark.real_login]

# The character already in the game, a level-20 human warrior.
VICTIM = Character(
    name="Testvictim", race="human", sex="male", level=20, load_room=world.ROOM_ARENA_CENTRE, class_name="warrior"
)
# The character that logs in with the victim's player ID, a level-15 human warrior. IMPLEMENTOR,
# which never logs in, lets the account play both at once.
DOUBLE = Character(
    name="Testdouble", race="human", sex="female", level=15, load_room=world.ROOM_ARENA_WEST, class_name="warrior"
)
# What a login that joins a body another connection plays reads (reconnect_to_body_in_game, interpre.cpp).
TAKEOVER_REPLY = "You take over your own body, already in use!"


def stored_player_id(server: HarnessServer, character_name: str) -> int:
    """Return the player ID in the character's saved file."""
    saved = json.loads(account_file(server.lib_dir, character_name, "character").read_text(encoding="latin-1"))
    return saved["identity"]["idnum"]


def store_player_id(server: HarnessServer, character_name: str, player_id: int) -> None:
    """Write player_id into the character's saved file; the server reads it at its next boot."""
    path = account_file(server.lib_dir, character_name, "character")
    saved = json.loads(path.read_text(encoding="latin-1"))
    saved["identity"]["idnum"] = player_id
    path.write_text(json.dumps(saved), encoding="latin-1")


def select_character(connection: GameSession, character_name: str) -> str:
    """Sign in with the harness account, select the character and return the reply."""
    connection.send_line(HARNESS_EMAIL)
    connection.expect([LOGIN_PASSWORD_PROMPT])
    connection.send_line(HARNESS_PASSWORD)
    connection.expect([ACCOUNT_MENU_PROMPT])
    connection.send_line(ACCOUNT_MENU_PLAY)
    connection.expect([CHARACTER_CHOICE_PROMPT])
    connection.send_line(character_name)
    return connection.expect([TAKEOVER_REPLY, CHARACTER_MENU_PROMPT, CHARACTER_CHOICE_PROMPT])


@pytest.mark.characters(VICTIM, DOUBLE, IMPLEMENTOR)
def test_legacy_pin_a_login_takes_over_another_character_with_the_same_player_id(server: HarnessServer) -> None:
    """Legacy pin: a login takes over another character that has the same player ID.

    It becomes a strict xfail when such a login is refused.
    """
    victims_id = stored_player_id(server, VICTIM.name)
    store_player_id(server, DOUBLE.name, victims_id)
    server.restart()

    with playing_connection(server.handle, server.run_dir, VICTIM):
        with account_connection(server.handle, server.run_dir, "double") as connection:
            reply = select_character(connection, DOUBLE.name)
            assert TAKEOVER_REPLY in reply, reply
