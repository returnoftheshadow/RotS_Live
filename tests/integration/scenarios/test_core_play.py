"""Signing in, arriving, walking, looking, talking and quitting: what every play session rests on.

The scenarios run on whichever server ROTS_IT_BINARY names. They use nothing but the account
menus, `look`, `say`, `quit` and the six directions, in a zone without mobs or objects.
"""

from __future__ import annotations

import pytest

from rots_harness.accounts import (
    INVALID_CREDENTIALS_REPLY,
    WRONG_PASSWORD,
    account_connection,
    choose_character,
    enter_from_character_menu,
    open_account_menu,
    playing_connection,
)
from rots_harness.characters import HARNESS_EMAIL, HARNESS_PASSWORD, IMPLEMENTOR, Character
from rots_harness.game_text import QUIT_DROP_REPLY, UNRECOGNIZED_COMMAND_REPLY
from rots_harness.session import (
    ACCOUNT_MENU_PROMPT,
    CHARACTER_MENU_PROMPT,
    ENTER_GAME_REPLY,
    LOGIN_PASSWORD_PROMPT,
    GameSession,
)
from rots_harness.telnet import OPTION_ECHO, WILL, WONT, TelnetText
from rots_harness.telnet_record import TelnetDirection
from rots_harness.text_lines import assert_in_order, assert_lines, raw_lines, stripped_lines

pytestmark = [pytest.mark.scenario, pytest.mark.core_play, pytest.mark.real_login]

# The room with an open exit in every direction.
ROOM_CROSSROADS = 2800
ROOM_CROSSROADS_NAME = "Quiet Crossroads"
# What `look` shows of the crossroads: its name with its exits, then its description.
CROSSROADS_VIEW = (
    f"{ROOM_CROSSROADS_NAME}    Exits are: N E S W U D",
    "Lanes lead off to every side of a weathered post. A ladder climbs to a",
    "platform and a hatch opens on a cellar.",
)
# The room whose exits are all shut.
ROOM_GATEHOUSE = 2810
ROOM_GATEHOUSE_NAME = "Shut Gatehouse"
# The gatehouse's first line: the closed door in brackets, and no sign of the hidden one.
GATEHOUSE_FIRST_LINE = f"{ROOM_GATEHOUSE_NAME}    Exits are: (N)"

# The character who acts in every scenario, a level-20 human warrior. Where a test also declares
# IMPLEMENTOR, who never logs in, owning it lets the account play two characters at once.
WALKER = Character(
    name="Testwalker", race="human", sex="male", level=20, load_room=ROOM_CROSSROADS, class_name="warrior"
)
# WALKER, saved in the gatehouse instead.
SHUT_IN_WALKER = Character(
    name="Testwalker", race="human", sex="male", level=20, load_room=ROOM_GATEHOUSE, class_name="warrior"
)
# The character who watches and listens at the crossroads.
WATCHER = Character(
    name="Testwatcher", race="human", sex="female", level=20, load_room=ROOM_CROSSROADS, class_name="warrior"
)

# For each direction out of the crossroads: the room it leads to, the direction back, and how
# the crossroads describes where someone coming back arrives from.
WAYS_OUT = (
    ("north", "North Lane", "south", "the north"),
    ("east", "East Lane", "west", "the east"),
    ("south", "South Lane", "north", "the south"),
    ("west", "West Lane", "east", "the west"),
    ("up", "Lookout Platform", "down", "above"),
    ("down", "Root Cellar", "up", "below"),
)
# What the others in a room read as someone walks out of it, and into it (do_move, act_move.cpp).
LEAVES_FORMAT = "{} leaves {}."
ENTERS_FORMAT = "{} enters from {}."
# What walking towards no exit answers, and towards a hidden closed door (do_move).
NO_WAY_REPLY = "You cannot go that way."
# What walking into the gatehouse's gate answers, naming it by its first keyword (do_move).
GATE_CLOSED_REPLY = "The gate seems to be closed."

# What the others in a room read as someone enters the game and quits it.
ENTERED_GAME_FORMAT = "{} has entered the game."
LEFT_GAME_FORMAT = "{} has left the game."
# The line a room shows for a human who stands in it, with the title every fixture character has.
STANDING_FORMAT = "{} the Human is standing here."

# Words said aloud, with capitals and punctuation to survive the trip.
SAID_WORDS = "Well met, traveller. Which way to Bree?"
# What the speaker reads of them, and what a listener reads.
SPOKEN_FORMAT = "You say '{}'"
HEARD_FORMAT = "{} says '{}'"
# What `say` with nothing to say answers (do_say, act_comm.cpp).
EMPTY_SAY_REPLY = "Yes, but WHAT do you want to say?"
# A word that names no command and no social.
UNKNOWN_WORD = "xyzzy"
# What a shortened `quit` answers (do_quit, act_othe.cpp).
QUIT_IN_FULL_REPLY = "You have to type quit - no less - to quit!"


def assert_typing_hidden_until_the_password(connection: GameSession) -> None:
    """Assert the server hid the typing before the password was sent and showed it only after.

    Call it once the password has been answered.
    """
    hidden = connection.expect_negotiation(WILL, OPTION_ECHO)
    shown = connection.expect_negotiation(WONT, OPTION_ECHO)
    password_line = TelnetText(f"{HARNESS_PASSWORD}\n".encode())
    sent = [
        recorded
        for recorded in connection.telnet_events
        if recorded.direction is TelnetDirection.SENT and recorded.event == password_line
    ]
    assert len(sent) == 1, connection.telnet_events
    assert hidden.sequence < sent[0].sequence < shown.sequence, (hidden, sent[0], shown)


def assert_next_message(observer: GameSession, line: str) -> None:
    """Assert the next thing observer is shown, up to its prompt, is line and nothing else.

    Text observer has already received but not read counts, so nothing shown to it is missed.
    """
    shown = observer.wait_for_prompt(after=f"waiting to read {line!r}")
    # The prompt is the last line, whatever it holds.
    message_lines = stripped_lines(shown.text)[:-1]
    assert message_lines == [line], shown.text


@pytest.mark.characters(WALKER)
def test_signing_in_hides_the_password_and_leads_to_the_saved_room(server) -> None:
    """Pins the way in: email, hidden password, account menu, character menu, saved room.

    The server asks the client to stop showing what is typed before the password, and to show it
    again after it.
    """
    with account_connection(server.handle, server.run_dir, "signingin") as connection:
        connection.send_line(HARNESS_EMAIL)
        connection.expect([LOGIN_PASSWORD_PROMPT])
        connection.send_line(HARNESS_PASSWORD)
        account_menu = connection.expect([ACCOUNT_MENU_PROMPT, LOGIN_PASSWORD_PROMPT])
        assert ACCOUNT_MENU_PROMPT in account_menu and HARNESS_EMAIL in account_menu, account_menu
        assert_typing_hidden_until_the_password(connection)
        assert HARNESS_PASSWORD not in connection.everything, connection.everything

        choose_character(connection, WALKER.name)
        arrival = enter_from_character_menu(connection)
        arrival_lines = [ENTER_GAME_REPLY, *CROSSROADS_VIEW]
        assert_in_order(arrival, arrival_lines)


@pytest.mark.characters(WALKER)
def test_a_wrong_password_is_refused_and_the_right_one_then_signs_in(server) -> None:
    """Pins a wrong password: it is refused, asked for again, and the right one still works.

    The second try is hidden as it is typed, like the first.
    """
    with account_connection(server.handle, server.run_dir, "wrongpassword") as connection:
        connection.send_line(HARNESS_EMAIL)
        connection.expect([LOGIN_PASSWORD_PROMPT])
        connection.send_line(WRONG_PASSWORD)
        refusal = connection.expect([LOGIN_PASSWORD_PROMPT, ACCOUNT_MENU_PROMPT])
        assert INVALID_CREDENTIALS_REPLY in refusal and ACCOUNT_MENU_PROMPT not in refusal, refusal
        # The first try's pair, so the check below reads the second's.
        connection.expect_negotiation(WILL, OPTION_ECHO)
        connection.expect_negotiation(WONT, OPTION_ECHO)
        connection.send_line(HARNESS_PASSWORD)
        account_menu = connection.expect([ACCOUNT_MENU_PROMPT, LOGIN_PASSWORD_PROMPT])
        assert ACCOUNT_MENU_PROMPT in account_menu, account_menu
        assert_typing_hidden_until_the_password(connection)


@pytest.mark.characters(WALKER, WATCHER, IMPLEMENTOR)
def test_an_arrival_is_announced_to_the_room_and_shows_who_is_there(server) -> None:
    """Pins an arrival: those in the room read of it, and the newcomer sees them."""
    watcher = server.login(WATCHER.name)
    with account_connection(server.handle, server.run_dir, "arriving") as connection:
        open_account_menu(connection, HARNESS_EMAIL, HARNESS_PASSWORD)
        choose_character(connection, WALKER.name)
        arrival = enter_from_character_menu(connection)
        assert STANDING_FORMAT.format(WATCHER.name) in raw_lines(arrival), arrival
        assert_next_message(watcher, ENTERED_GAME_FORMAT.format(WALKER.name))


@pytest.mark.characters(WALKER, WATCHER, IMPLEMENTOR)
def test_look_shows_the_room_and_the_others_in_it(server) -> None:
    """Pins `look`: the room's name, exits and description, then the others but not the looker."""
    server.login(WATCHER.name)
    walker = server.login(WALKER.name)
    looked = walker.command("look")
    watcher_line = STANDING_FORMAT.format(WATCHER.name)
    assert_lines(looked, [*CROSSROADS_VIEW, watcher_line])
    assert WALKER.name not in looked.text, looked.text


@pytest.mark.characters(WALKER, WATCHER, IMPLEMENTOR)
def test_walking_moves_between_rooms_in_all_six_directions_before_witnesses(server) -> None:
    """Pins walking: each direction leads to its room and back, and the room left behind reads both.

    The walker is shown each room it walks into, with whoever is there.
    """
    watcher = server.login(WATCHER.name)
    walker = server.login(WALKER.name)
    assert_next_message(watcher, ENTERED_GAME_FORMAT.format(WALKER.name))
    for direction, room_name, direction_back, origin in WAYS_OUT:
        walked_out = walker.command(direction)
        assert walked_out.room_name() == room_name, walked_out.text
        assert_next_message(watcher, LEAVES_FORMAT.format(WALKER.name, direction))

        walked_back = walker.command(direction_back)
        assert_lines(walked_back, [*CROSSROADS_VIEW, STANDING_FORMAT.format(WATCHER.name)])
        assert_next_message(watcher, ENTERS_FORMAT.format(WALKER.name, origin))


@pytest.mark.characters(SHUT_IN_WALKER)
def test_look_brackets_a_closed_door_and_leaves_out_a_hidden_one(server) -> None:
    """Pins the exits line: a closed door is in brackets, and a hidden closed door is not listed."""
    walker = server.login(SHUT_IN_WALKER.name)
    looked = walker.command("look")
    assert GATEHOUSE_FIRST_LINE in raw_lines(looked.text), looked.text


@pytest.mark.parametrize(
    ("direction", "refusal"),
    [
        pytest.param("north", GATE_CLOSED_REPLY, id="closed-door"),
        pytest.param("south", NO_WAY_REPLY, id="hidden-door"),
        pytest.param("west", NO_WAY_REPLY, id="no-exit"),
    ],
)
@pytest.mark.characters(SHUT_IN_WALKER)
def test_a_shut_way_is_refused_and_the_walker_stays(server, direction: str, refusal: str) -> None:
    """Pins the refusals of a walk: a closed door says so, and a hidden one does not give itself away."""
    walker = server.login(SHUT_IN_WALKER.name)
    refused = walker.command(direction)
    assert refusal in raw_lines(refused.text), refused.text
    looked = walker.command("look")
    assert looked.room_name() == ROOM_GATEHOUSE_NAME, looked.text


@pytest.mark.parametrize("say_start", ["say ", "'"], ids=["word", "apostrophe"])
@pytest.mark.characters(WALKER, WATCHER, IMPLEMENTOR)
def test_words_said_aloud_are_heard_in_the_room_and_not_beyond_it(server, say_start: str) -> None:
    """Pins `say` and its apostrophe shortcut: the room hears the exact words, the next room nothing."""
    watcher = server.login(WATCHER.name)
    walker = server.login(WALKER.name)
    assert_next_message(watcher, ENTERED_GAME_FORMAT.format(WALKER.name))
    spoken = walker.command(f"{say_start}{SAID_WORDS}")
    assert SPOKEN_FORMAT.format(SAID_WORDS) in raw_lines(spoken.text), spoken.text
    assert_next_message(watcher, HEARD_FORMAT.format(WALKER.name, SAID_WORDS))

    walker.command("north")
    assert_next_message(watcher, LEAVES_FORMAT.format(WALKER.name, "north"))
    spoken_next_door = walker.command(f"{say_start}{SAID_WORDS}")
    assert SPOKEN_FORMAT.format(SAID_WORDS) in raw_lines(spoken_next_door.text), spoken_next_door.text
    walker.command("south")
    # Had the watcher heard the words, they would come before the walker's return.
    assert_next_message(watcher, ENTERS_FORMAT.format(WALKER.name, "the north"))


@pytest.mark.characters(WALKER, WATCHER, IMPLEMENTOR)
def test_saying_nothing_asks_for_words_and_the_room_hears_nothing(server) -> None:
    """Pins an empty `say`: the speaker is asked what to say, and nobody hears anything."""
    watcher = server.login(WATCHER.name)
    walker = server.login(WALKER.name)
    assert_next_message(watcher, ENTERED_GAME_FORMAT.format(WALKER.name))
    reply = walker.command("say")
    assert EMPTY_SAY_REPLY in raw_lines(reply.text), reply.text
    walker.command(f"say {SAID_WORDS}")
    # Had the watcher heard an empty say, it would come before these words.
    assert_next_message(watcher, HEARD_FORMAT.format(WALKER.name, SAID_WORDS))


@pytest.mark.characters(WALKER)
def test_an_unknown_word_is_not_a_command(server) -> None:
    """Pins the answer to a word that names no command."""
    walker = server.login(WALKER.name)
    reply = walker.command(UNKNOWN_WORD)
    assert UNRECOGNIZED_COMMAND_REPLY in reply.text, reply.text


@pytest.mark.characters(WALKER)
def test_commands_can_be_shortened_and_typed_in_capitals(server) -> None:
    """Pins short and capitalised command words: `n`, `SOUTH`, `l` and `LOOK`."""
    walker = server.login(WALKER.name)
    north_lane = walker.command("n")
    assert north_lane.room_name() == "North Lane", north_lane.text
    for typed in ("SOUTH", "l", "LOOK"):
        shown = walker.command(typed)
        assert_lines(shown, CROSSROADS_VIEW)


@pytest.mark.characters(WALKER)
def test_an_empty_line_shows_only_the_prompt_again(server) -> None:
    """Pins an empty line: it answers with the prompt and nothing else."""
    walker = server.login(WALKER.name)
    reply = walker.command("")
    shown_lines = stripped_lines(reply.text)
    assert len(shown_lines) == 1 and shown_lines[0].endswith(">"), reply.text


@pytest.mark.characters(WALKER)
def test_quit_must_be_typed_in_full(server) -> None:
    """Pins `qui`: it is refused with the reason, and the character stays in the game."""
    walker = server.login(WALKER.name)
    reply = walker.command("qui")
    assert QUIT_IN_FULL_REPLY in raw_lines(reply.text), reply.text
    looked = walker.command("look")
    assert looked.room_name() == ROOM_CROSSROADS_NAME, looked.text


@pytest.mark.characters(WALKER, WATCHER, IMPLEMENTOR)
def test_quitting_returns_to_the_character_menu_and_the_character_can_enter_again(server) -> None:
    """Pins `quit`: a farewell, the character menu, and the same character back in on one connection.

    The room reads of the leaving and of the second arrival, and the character is not in it in
    between.
    """
    watcher = server.login(WATCHER.name)
    with playing_connection(server.handle, server.run_dir, WALKER) as connection:
        assert_next_message(watcher, ENTERED_GAME_FORMAT.format(WALKER.name))
        connection.send_line("quit")
        quit_reply = connection.expect([CHARACTER_MENU_PROMPT, ACCOUNT_MENU_PROMPT])
        assert QUIT_DROP_REPLY in quit_reply and CHARACTER_MENU_PROMPT in quit_reply, quit_reply
        assert_next_message(watcher, LEFT_GAME_FORMAT.format(WALKER.name))
        room_without_walker = watcher.command("look")
        assert WALKER.name not in room_without_walker.text, room_without_walker.text

        arrival = enter_from_character_menu(connection)
        assert_in_order(arrival, [ENTER_GAME_REPLY, *CROSSROADS_VIEW])
        assert_next_message(watcher, ENTERED_GAME_FORMAT.format(WALKER.name))
        room_with_walker = watcher.command("look")
        assert STANDING_FORMAT.format(WALKER.name) in raw_lines(room_with_walker.text), room_with_walker.text
