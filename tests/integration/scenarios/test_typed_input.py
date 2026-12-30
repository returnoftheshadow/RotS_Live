"""Typed input: how many commands may wait, and what happens when too many do."""

from __future__ import annotations

import re

import pytest

from rots_harness import world
from rots_harness.characters import IMPLEMENTOR, custom_mage
from rots_harness.immortal_commands import load_mob
from rots_harness.replies import reply_to

pytestmark = [pytest.mark.scenario, pytest.mark.typed_input]

# A mage with a custom profession split, logging in to the arena.
MAGE = custom_mage(level=30, load_room=world.ROOM_ARENA_CENTRE)

# Commands sent at once: more than the 300 that may wait (MAX_LINES_WAITING_IN_GAME, comm.h).
BURST_COMMAND_COUNT = 350

# What the player is told when the waiting commands are cleared (process_input, comm.cpp).
COMMANDS_CLEARED_NOTICE = "More than 300 commands waiting: most cleared. Pause before typing more."

# Time for the two kept commands to run, and for any command that should not run to show itself. Also
# more than enough for the server to read a paste.
AFTER_CLEAR_SECONDS = 2.0

# The end of the character menu, shown when a character leaves the game (interpre.cpp).
CHARACTER_MENU_PROMPT = "Make your choice:"

# More commands behind a quit than may wait outside the game (MAX_LINES_WAITING_BEFORE_GAME,
# comm.h), and enough that too many would still wait seconds after the quit.
COMMANDS_BEHIND_A_QUIT = 100

# What a player outside the game is told as the connection closes (process_input, comm.cpp).
TOO_MANY_LINES_NOTICE = "Too many lines waiting. Closing the connection."

# A mob with the NOBASH flag (the banker, zone 13).
NOBASH_MOB = 1301
NOBASH_MOB_KEYWORD = "banker"

# A paste of ordinary lines, sent at once: more than the 8,191 characters the server holds of an
# unfinished line (MAX_STRING_LENGTH, structs.h), and far fewer lines than may wait.
PASTED_ROW_COUNT = 60
PASTED_ROW_LENGTH = 200

# Time for every pasted row to run, at four commands a second, with some to spare.
PASTE_SECONDS = 25.0

# Characters sent with no Enter: more than the server holds.
ENDLESS_LINE_LENGTH = 9000

# What a player is told about a line that is too long (take_typed_line, comm.cpp).
LINE_TOO_LONG_NOTICE = "Line too long."


def steps_said(text: str) -> list[int]:
    """Return the numbers of the burst's commands that ran in text, in order."""
    return [int(number) for number in re.findall(r"You say 'step (\d+)'", text)]


@pytest.mark.characters(MAGE)
@pytest.mark.schedule("affect-hours")
def test_too_many_waiting_commands_are_cleared_and_control_returns(server):
    """Pins that a burst past the limit runs only the next two commands once it is cleared.

    The rest of the burst is ignored rather than run from the wrong place, the player stays in the
    game, and what they type once the burst has ended runs again. The server may read the burst in several
    parts and run a few commands before the limit is reached.
    """
    mage = server.login(MAGE.name)
    burst = "".join(f"say step {number}\n" for number in range(1, BURST_COMMAND_COUNT + 1))

    mage.send_bytes(burst.encode("ascii"))
    burst_text = mage.expect([COMMANDS_CLEARED_NOTICE]) + mage.drain(AFTER_CLEAR_SECONDS)

    assert burst_text.count(COMMANDS_CLEARED_NOTICE) == 1, burst_text
    before_notice, after_notice = burst_text.split(COMMANDS_CLEARED_NOTICE)
    run_before = steps_said(before_notice)
    first_kept_step = len(run_before) + 1
    assert run_before == list(range(1, first_kept_step)), burst_text
    assert steps_said(after_notice) == [first_kept_step, first_kept_step + 1], burst_text

    after_text = reply_to(mage, "say after the burst", ["You say 'after the burst'"])
    assert "'step" not in after_text, after_text


@pytest.mark.characters(MAGE)
@pytest.mark.schedule("affect-hours")
def test_quitting_with_many_commands_waiting_leaves_a_working_menu(server):
    """Pins that commands left behind a quit do not close the connection at the character menu.

    More may wait in the game than outside it, so the rest are cleared as the character leaves.
    """
    mage = server.login(MAGE.name)

    mage.send_bytes(b"quit\n" + b"look\n" * COMMANDS_BEHIND_A_QUIT)
    mage.expect([CHARACTER_MENU_PROMPT])
    menu_text = reply_to(mage, "1", [world.ROOM_ARENA_CENTRE_NAME, TOO_MANY_LINES_NOTICE])

    assert TOO_MANY_LINES_NOTICE not in menu_text, menu_text


@pytest.mark.characters(MAGE)
@pytest.mark.schedule("affect-hours")
def test_a_menu_choice_sent_with_a_quit_still_counts(server):
    """Pins that a client can send a quit and its next menu choice together."""
    mage = server.login(MAGE.name)

    mage.send_bytes(b"quit\n1\nsay back again\n")
    text = mage.expect(["You say 'back again'"])

    assert CHARACTER_MENU_PROMPT in text, text


@pytest.mark.characters(MAGE)
@pytest.mark.schedule("affect-hours")
def test_every_line_of_a_big_paste_runs(server):
    """Pins that a paste bigger than the input buffer runs whole and in order."""
    mage = server.login(MAGE.name)
    rows = [f"say row {number} ".ljust(PASTED_ROW_LENGTH, "x") for number in range(1, PASTED_ROW_COUNT + 1)]

    mage.send_bytes("".join(f"{row}\n" for row in rows).encode("ascii"))
    paste_text = mage.drain(AFTER_CLEAR_SECONDS)
    mage.send_bytes(b"\nsay after the paste\n")
    text = paste_text + mage.expect(["You say 'after the paste'"], timeout=PASTE_SECONDS)

    rows_said = [int(number) for number in re.findall(r"You say 'row (\d+) ", text)]
    assert rows_said == list(range(1, PASTED_ROW_COUNT + 1)), text


@pytest.mark.characters(MAGE)
@pytest.mark.schedule("affect-hours")
def test_the_game_hears_a_player_again_after_an_endless_line(server):
    """Pins that a line that fills the input buffer is cut, and the player can go on typing."""
    mage = server.login(MAGE.name)

    mage.send_bytes(b"say " + b"b" * ENDLESS_LINE_LENGTH)
    # The notice comes first, and both can arrive at once.
    cut_line = mage.expect(["You say 'bbb"])
    assert LINE_TOO_LONG_NOTICE in cut_line, cut_line
    mage.send_bytes(b"say the end of the same line\n")
    text = reply_to(mage, "say still here", ["You say 'still here'"])

    assert "the end of the same line" not in text, text


@pytest.mark.characters(IMPLEMENTOR)
@pytest.mark.schedule("affect-hours")
def test_an_immortal_inside_a_mob_that_cannot_be_bashed_can_return(server):
    """Pins that commands run inside a mob with the NOBASH flag, as inside any other.

    The flag has the number of a player's "is writing" flag, and every command, return included,
    was taken for a line of a text.
    """
    implementor = server.login(IMPLEMENTOR.name)
    load_mob(implementor, NOBASH_MOB)

    reply_to(implementor, f"switch {NOBASH_MOB_KEYWORD}", ["Ok."])
    reply_to(implementor, "look", [world.ROOM_IMMORTAL_START_NAME])
    reply_to(implementor, "return", ["You return to your original body."])
    reply_to(implementor, "say outside", ["You say 'outside'"])
