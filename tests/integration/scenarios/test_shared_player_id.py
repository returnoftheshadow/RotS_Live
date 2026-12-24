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
from rots_harness.accounts import account_connection, closes_within, playing_connection
from rots_harness.characters import HARNESS_EMAIL, HARNESS_PASSWORD, IMPLEMENTOR, Character
from rots_harness.game_log import log_lines_holding, wait_for_log_count
from rots_harness.saved_files import account_file
from rots_harness.session import (
    ACCOUNT_MENU_PLAY,
    ACCOUNT_MENU_PROMPT,
    CHARACTER_CHOICE_PROMPT,
    CHARACTER_MENU_PROMPT,
    LOGIN_PASSWORD_PROMPT,
    GameSession,
)

# Scenario group markers: the real-login account menu tests with several connections at once.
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
# What a login that joins a body another connection plays reads (reconnect_to_body_in_game,
# interpre.cpp).
TAKEOVER_REPLY = "You take over your own body, already in use!"
# What a login refused for its player ID reads last (refuse_shared_player_id, interpre.cpp).
REFUSAL_REPLY = "Please contact an immortal."
# Seconds the server is given to close a refused connection.
CLOSE_TIMEOUT_SECONDS = 5.0


def stored_player_id(server: HarnessServer, character_name: str) -> int:
    """Return the player ID in the character's saved file."""
    path = account_file(server.lib_dir, character_name, "character")
    saved_text = path.read_text(encoding="latin-1")
    saved = json.loads(saved_text)
    return saved["identity"]["idnum"]


def store_player_id(server: HarnessServer, character_name: str, player_id: int) -> None:
    """Write player_id into the character's saved file; the server reads it at its next boot."""
    path = account_file(server.lib_dir, character_name, "character")
    saved_text = path.read_text(encoding="latin-1")
    saved = json.loads(saved_text)
    saved["identity"]["idnum"] = player_id
    changed_text = json.dumps(saved)
    path.write_text(changed_text, encoding="latin-1")


def share_player_id(server: HarnessServer) -> None:
    """Give DOUBLE the player ID of VICTIM and boot the server again."""
    victims_id = stored_player_id(server, VICTIM.name)
    store_player_id(server, DOUBLE.name, victims_id)
    server.restart()


def select_character(connection: GameSession, character_name: str) -> str:
    """Sign in with the harness account, select the character and return the reply."""
    connection.send_line(HARNESS_EMAIL)
    connection.expect([LOGIN_PASSWORD_PROMPT])
    connection.send_line(HARNESS_PASSWORD)
    connection.expect([ACCOUNT_MENU_PROMPT])
    connection.send_line(ACCOUNT_MENU_PLAY)
    connection.expect([CHARACTER_CHOICE_PROMPT])
    connection.send_line(character_name)
    return connection.expect([TAKEOVER_REPLY, REFUSAL_REPLY, CHARACTER_MENU_PROMPT, CHARACTER_CHOICE_PROMPT])


@pytest.mark.xfail(strict=True, raises=AssertionError, reason="a login no longer joins a different character's body")
@pytest.mark.characters(VICTIM, DOUBLE, IMPLEMENTOR)
def test_legacy_pin_a_login_takes_over_another_character_with_the_same_player_id(server: HarnessServer) -> None:
    """Legacy pin: a login takes over another character that has the same player ID."""
    share_player_id(server)
    with playing_connection(server.handle, server.run_dir, VICTIM):
        with account_connection(server.handle, server.run_dir, "double") as connection:
            reply = select_character(connection, DOUBLE.name)
            assert TAKEOVER_REPLY in reply, reply


@pytest.mark.characters(VICTIM, DOUBLE, IMPLEMENTOR)
def test_a_login_is_refused_while_another_character_with_its_player_id_plays(server: HarnessServer) -> None:
    """Fix pin (#723): the login is refused, and the character in the game plays on.

    The game log names both characters, at boot and at the refusal.
    """
    share_player_id(server)
    wait_for_log_count(server.handle.log_path, "have the same player ID", 1)
    boot_lines = log_lines_holding(server.handle.log_path, "have the same player ID")
    boot_warning = boot_lines[0].lower()
    assert DOUBLE.name.lower() in boot_warning and VICTIM.name.lower() in boot_warning, boot_lines

    with playing_connection(server.handle, server.run_dir, VICTIM) as victim:
        with account_connection(server.handle, server.run_dir, "double") as connection:
            reply = select_character(connection, DOUBLE.name)
            assert REFUSAL_REPLY in reply, reply
            assert closes_within(connection, CLOSE_TIMEOUT_SECONDS), "the refused connection stayed open"
        looked = victim.command("look")
        assert looked.room_name() == world.ROOM_ARENA_CENTRE_NAME, looked.text
    refusals = log_lines_holding(server.handle.log_path, "with the same player ID")
    assert len(refusals) == 1, refusals
    assert DOUBLE.name in refusals[0] and VICTIM.name in refusals[0], refusals


@pytest.mark.characters(VICTIM, DOUBLE, IMPLEMENTOR)
def test_a_new_player_id_in_the_saved_file_lets_both_characters_play(server: HarnessServer) -> None:
    """Pins the repair: a new ID, written while the server is down, frees the second character."""
    share_player_id(server)
    unused_id = max(stored_player_id(server, name) for name in (VICTIM.name, DOUBLE.name, IMPLEMENTOR.name)) + 1
    store_player_id(server, DOUBLE.name, unused_id)
    server.restart()

    victim = server.login(VICTIM.name)
    double = server.login(DOUBLE.name)
    victims_view = victim.command("look")
    doubles_view = double.command("look")
    assert victims_view.room_name() == world.ROOM_ARENA_CENTRE_NAME, victims_view.text
    assert doubles_view.room_name() == world.ROOM_ARENA_WEST_NAME, doubles_view.text
    assert stored_player_id(server, DOUBLE.name) == unused_id
    assert not log_lines_holding(server.handle.log_path, "have the same player ID")
