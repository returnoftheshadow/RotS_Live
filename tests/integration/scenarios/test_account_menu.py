"""The account menu before a character is chosen, and the character roster it leads to.

The tests cover logging out, the reset menu after wrong passwords and the reset itself, the
failed-login notice, new character names, and the roster's selection, sort and filter keys.
"""

from __future__ import annotations

import json
import re
import time

from collections.abc import Sequence
from pathlib import Path

import pytest

from rots_harness import world
from rots_harness.accounts import (
    ACCOUNT_MENU_NEW_CHARACTER,
    INVALID_CREDENTIALS_REPLY,
    NEW_CHARACTER_NAME_PROMPT,
    SHORT_PASSWORD_REPLY,
    UNREADABLE_ROW_PART,
    account_connection,
    account_show_characters,
    closes_within,
    playing_connection,
)
from rots_harness.characters import HARNESS_EMAIL, HARNESS_PASSWORD, IMPLEMENTOR, Character
from rots_harness.game_log import log_lines_holding, read_game_log
from rots_harness.game_text import QUIT_DROP_REPLY
from rots_harness.immortal_commands import give_new_object, goto, wizset
from rots_harness.launcher import LOGIN_EMAIL_PROMPT
from rots_harness.saved_files import CHARACTER_FILE_KINDS, HARNESS_ACCOUNT_FILE, account_file, stored_account
from rots_harness.session import (
    ACCOUNT_MENU_PLAY,
    ACCOUNT_MENU_PROMPT,
    CHARACTER_CHOICE_PROMPT,
    CHARACTER_MENU_ENTER,
    CHARACTER_MENU_PROMPT,
    ENTER_GAME_REPLY,
    LOGIN_PASSWORD_PROMPT,
    GameSession,
)
from rots_harness.text_lines import stripped_lines

pytestmark = [pytest.mark.scenario, pytest.mark.account_menu, pytest.mark.real_login]

# Room 1190, the Uruk-hai idle room (mortal_idle_room, consts.cpp).
ROOM_URUK_IDLE = 1190
# The name look shows for ROOM_URUK_IDLE.
ROOM_URUK_IDLE_NAME = "Uruk Idle"

# A password the harness account does not have.
WRONG_PASSWORD = "Wrongpass9"
# A reset code that can never match: the game's codes are six digits
# (generate_numeric_verification_code, account_management.cpp).
WRONG_RESET_CODE = "notacode"
# The password a completed reset sets; it passes is_valid_password
# (account_management_identity.cpp).
NEW_PASSWORD = "Newpass77x"
# A password with an upper-case letter, a lower-case letter and a number, but too short.
SHORT_PASSWORD = "Short1"
# A valid password that differs from NEW_PASSWORD, for the retype prompt.
MISMATCHED_PASSWORD = "Newpass88x"
# The account menu's log-out choice (show_account_menu, interpre.cpp).
ACCOUNT_MENU_LOG_OUT = "0"
# The character menu's back-to-the-account-menu choice (show_character_menu_impl, interpre.cpp).
CHARACTER_MENU_BACK = "0"
# What a character whose saved objects are missing reads as it enters the game (Crash_load,
# objsave.cpp).
EQUIPMENT_LOST = "Your equipment was lost!"
# The gold, in copper, LEAVER is given while another login of it waits.
CHANGED_COPPER = 7000
# The experience LEAVER is given with it.
CHANGED_EXPERIENCE = 650000
# The reset menu's reset choice (CON_ACCTPWDFAIL in nanny, interpre.cpp).
RESET_MENU_RESET = "1"
# Wrong passwords before the reset menu, and wrong reset codes before the connection closes
# (nanny, interpre.cpp).
ATTEMPTS_ALLOWED = 5
# Seconds a connection is given to close after its last line: the game loop closes it in the
# CON_CLOSE sweep of a later pass (game_loop, comm.cpp).
CLOSE_TIMEOUT_SECONDS = 3.0
# Seconds start_password_reset waits before it sends another code
# (PASSWORD_RESET_RESEND_COOLDOWN_SECONDS, account_management_types.h).
RESET_RESEND_COOLDOWN_SECONDS = 60
# The longest the cooldown scenario may take between its two requests: the cooldown less a margin
# for the server clock's whole seconds.
RESET_REQUESTS_TIME_ALLOWED = RESET_RESEND_COOLDOWN_SECONDS - 5

# What account log-out prints before the connection closes (CON_ACCTMENU in nanny, interpre.cpp).
GOODBYE_REPLY = "Goodbye."
# The line every account menu opens with (show_account_menu, interpre.cpp).
ACCOUNT_MENU_HEADER = f"Account: {HARNESS_EMAIL}"
# The reset menu shown instead of the password prompt after the last wrong password
# (show_account_reset_menu, interpre.cpp).
RESET_MENU_LINES = (
    "1) Reset your account password",
    "0) Disconnect",
    "This menu will close in 90 seconds.",
)
# What a reset request prints whether or not a code was sent (CON_ACCTPWDFAIL in nanny).
RESET_REQUESTED_LINES = (
    "If an account exists for that address, a reset code has been sent to it.",
    "The code is valid for 15 minutes.",
)
# The prompt for the emailed reset code (CON_ACCTPWDFAIL and CON_ACCTFORGOTCODE in nanny).
RESET_CODE_PROMPT = "Reset code:"
# What each wrong reset code but the last prints (CON_ACCTFORGOTCODE in nanny).
INVALID_RESET_CODE_REPLY = "That reset code is invalid."
# What the last wrong reset code prints before the connection closes (CON_ACCTFORGOTCODE).
TOO_MANY_RESET_CODES_LINES = ("Too many invalid reset codes.", "Please reconnect and try again.")
# The prompt after a correct reset code (CON_ACCTFORGOTCODE in nanny).
NEW_PASSWORD_PROMPT = "New account password:"
# The prompt after the new password (CON_ACCTFORGOTNEW in nanny).
RETYPE_PASSWORD_PROMPT = "Retype the new password:"
# What a retyped password that differs prints (CON_ACCTFORGOTCNF in nanny).
PASSWORD_MISMATCH_REPLY = "Passwords don't match... start over."
# What a completed reset prints before the connection closes (CON_ACCTFORGOTCNF).
PASSWORD_UPDATED_LINES = ("Your password has been updated.", "Please log in again with your new password.")
# The game.log lines a reset request writes (mudlog_account_event, interpre.cpp): requested when
# start_password_reset succeeds, which includes a request inside the cooldown, send failed when
# the server could not mail the code.
RESET_REQUEST_LOG_LINES = (
    f"Account password reset requested for {HARNESS_EMAIL} [",
    f"Account password reset send failed for {HARNESS_EMAIL} [",
)
# The game.log line account log-out writes (mudlog_account_event, interpre.cpp).
ACCOUNT_LOGOUT_LOG_LINE = f"Account logout for {HARNESS_EMAIL} ["
# The notice a login shows after two or more failed attempts; format with the count
# (format_account_login_failure_notice, account_management_presentation.cpp).
FAILED_LOGIN_NOTICE_FORMAT = "{} FAILED LOGIN ATTEMPTS SINCE YOUR LAST SUCCESSFUL LOGIN."
# The notice after exactly one failed attempt, in the singular
# (format_account_login_failure_notice).
ONE_FAILED_LOGIN_NOTICE = "1 FAILED LOGIN ATTEMPT SINCE YOUR LAST SUCCESSFUL LOGIN."
# The plural word the singular notice must not use.
FAILED_LOGIN_PLURAL_WORD = "ATTEMPTS"
# The words every failed-login notice contains, whatever the count.
FAILED_LOGIN_NOTICE_WORDS = "SINCE YOUR LAST SUCCESSFUL LOGIN."

# What a name another account (or this one) already links prints (CON_ACCTNEWCHAR in nanny).
NAME_ALREADY_LINKED_REPLY = "That character name is already linked to an account."
# What a name with anything but letters prints (CON_ACCTNEWCHAR, _parse_name in interpre.cpp).
INVALID_NAME_REPLY = "Invalid character name."
# The end of the question a free name gets (CON_ACCTNEWCHAR in nanny).
ROLEPLAY_QUESTION_END = "a suitable name for roleplay in Middle-earth (Y/N)?"
# The full question a free name gets; format with the name (CON_ACCTNEWCHAR in nanny).
ROLEPLAY_QUESTION_FORMAT = "Is {} a suitable name for roleplay in Middle-earth (Y/N)?"
# A free name for a new character: letters only, unused in every test world.
FREE_NEW_NAME = "Thorin"
# A name _parse_name refuses for its digit.
MALFORMED_NEW_NAME = "Bad1"
# A word fill_word refuses as a name (fill[], interpre.cpp).
FILL_WORD_NAME = "The"
# What a fill word typed as a new name prints (new_character_name_refusal, interpre.cpp).
FILL_WORD_REPLY = "That word cannot be used as a character name."
# The staff's list of words no new name may contain (XNAME_FILE, db.h), under the server's lib
# folder. The server reads it again for every name; the test lib has none until a test writes it.
FORBIDDEN_WORDS_FILE = "misc/xnames"
# A word a test forbids, and a name holding it that every other check allows.
FORBIDDEN_WORD = "dale"
FORBIDDEN_NAME = "Gloringdale"
# What a name with a forbidden word prints (new_character_name_refusal, interpre.cpp).
FORBIDDEN_NAME_REPLY = (
    "That name contains a word that is not allowed, or is already used for something in the game."
)
# What CON_NMECNF prints for a name no longer allowed (nanny, interpre.cpp).
ILLEGAL_NAME_REPLY = "Illegal name, please try another:"
# What CON_NMECNF prints when it accepts the name (nanny, interpre.cpp).
NEW_CHARACTER_ACCEPTED_REPLY = "New character."
# The questions a new character answers once its name is accepted, each with the answer a human
# warrior without colours gives (CON_QSEX to CON_COLOR in nanny, interpre.cpp).
CREATION_ANSWERS = (
    ("What is your sex (M/F)?", "m"),
    ("Race:", "h"),
    ("Class:", "w"),
    ("Do you wish to enable the default colour set (Y/N)?", "n"),
)
# The end of the last creation question (CON_COLOR in nanny, interpre.cpp).
LAST_CREATION_QUESTION_END = "a pair of dots above it:"
# What a creation refused after its last answer prints (introduce_char, interpre.cpp).
CREATION_CANCELLED_REPLY = "New character creation cancelled."

# What the roster prints for a selection that names no linked character
# (select_linked_character, account_management_identity.cpp).
ROSTER_SELECTION_ERROR_REPLY = "Select a linked character by number or name, or enter 0 to return to the account menu."
# One roster row, `%zu) [%3d %s] %-12.12s`, or `%zu) [ ?? ???] %-12.12s` for a character whose
# file cannot be read: row, level, race, name (format_account_character_short_entry,
# account_management.cpp).
ROSTER_ROW_PATTERN = re.compile(r"(\d+)\) \[ *(\d+|\?\?) (\w+|\?\?\?)\] (\w+)")
# The side sort's header for the gods (side_section_label, account_management.cpp).
GODS_SECTION_HEADER = "-- Gods --"
# The side sort's header for the good side.
GOOD_SECTION_HEADER = "-- Good --"
# The side sort's header for the evil side.
EVIL_SECTION_HEADER = "-- Evil --"
# The side sort's header for characters whose file cannot be read.
UNAVAILABLE_SECTION_HEADER = "-- Unavailable --"
# Side names the roster's headers must never use.
FORBIDDEN_SIDE_WORDS = ("Lights", "Darks")
# What a filter that matches no linked character prints instead of rows
# (format_account_character_short_roster, account_management.cpp).
NO_FILTER_MATCH_REPLY = "No linked characters match that filter."
# The footer of an unfiltered one-character roster (format_account_character_short_roster).
ONE_CHARACTER_FOOTER = "1 character displayed."
# The footer of a filtered roster (format_account_character_short_roster); format with the rows
# shown, the roster's size, the filter's label and its key in upper case.
FILTER_FOOTER_FORMAT = "{} of {} characters shown ({}).  Press {} to clear."
# What selecting a linked character with no file in account storage or players/ prints
# (CON_ACCTSLCT in nanny, interpre.cpp).
NOT_READY_REPLY = "That linked character is not ready for account-backed play yet."
# A character name `account addchar` links although no file of it exists anywhere; it would sort
# first by name if its file could be read.
GHOST_NAME = "Abelghost"
# What `account addchar` prints once the name is linked (do_account, act_wiz.cpp).
CHARACTER_LINKED_REPLY = "Character linked to account."

# The roster's first character: a level-30 wood elf mage, the only one starting in Arena East.
ROSTER_MAGE = Character(
    name="Tarwen", race="wood elf", sex="female", level=30, load_room=world.ROOM_ARENA_EAST, class_name="mage"
)
# The roster's second: a level-18 orc warrior.
ROSTER_ORC = Character(
    name="Grishak", race="orc", sex="male", level=18, load_room=world.ROOM_ARENA_CENTRE, class_name="warrior"
)
# The roster's third: a level-25 human ranger, the only one starting in Arena West.
ROSTER_RANGER = Character(
    name="Aswin", race="human", sex="male", level=25, load_room=world.ROOM_ARENA_WEST, class_name="ranger"
)
# The roster's fourth: a level-12 uruk-hai warrior, the only one starting in the Uruk-hai idle room.
ROSTER_URUK = Character(
    name="Mordak", race="uruk-hai", sex="male", level=12, load_room=ROOM_URUK_IDLE, class_name="warrior"
)
# The roster's fifth: a level-8 human mystic.
ROSTER_MYSTIC = Character(
    name="Helwyn", race="human", sex="female", level=8, load_room=world.ROOM_ARENA_CENTRE, class_name="mystic"
)
# The roster's characters, in the order the account links them: the marker's order. Each sort key
# and each filter key shows them in an order no other key gives. The mage, the ranger and the uruk
# each start in a room no other roster character does, so entering the game shows which of them
# was selected.
ROSTER = (ROSTER_MAGE, ROSTER_ORC, ROSTER_RANGER, ROSTER_URUK, ROSTER_MYSTIC)
# The account's link order, which the roster shows until a sort key is pressed.
LINK_ORDER = [character.name for character in ROSTER]
# Level order, highest first (ordered_roster_indices, account_management.cpp).
LEVEL_ORDER = ["Tarwen", "Aswin", "Grishak", "Mordak", "Helwyn"]
# The two warriors in race order: uruk-hai (11) before orc (13), the reverse of their link order.
WARRIORS_IN_RACE_ORDER = ["Mordak", "Grishak"]

# A level-20 human warrior who quits to the character menu and logs out from there.
LEAVER = Character(
    name="Testleaver", race="human", sex="male", level=20, load_room=world.ROOM_ARENA_CENTRE, class_name="warrior"
)
# A level-20 human warrior linked beside the ghost row; the only mortal in Arena West.
SURVIVOR = Character(
    name="Testsurvivor", race="human", sex="female", level=20, load_room=world.ROOM_ARENA_WEST, class_name="warrior"
)
# A level-20 human warrior the implementor renames while it plays.
RENAMEE = Character(
    name="Testrenamee", race="human", sex="male", level=20, load_room=world.ROOM_ARENA_CENTRE, class_name="warrior"
)
# The new name the implementor gives RENAMEE.
RENAMED_TO = "Testnewname"
# What `wizset ... name` prints on success (do_wizset, act_wiz.cpp; rename_char, db.cpp).
RENAME_DONE_REPLY = "You changed their name successfully."
# What `wizset ... name` prints for a name another character has (rename_char, db.cpp).
RENAME_TAKEN_REPLY = "That rename was refused -- nothing was changed: that name is already taken."


def answer_password(connection: GameSession, password: str) -> str:
    """Send password at the password prompt and return the reply up to the next prompt."""
    connection.send_line(password)
    return connection.expect([LOGIN_PASSWORD_PROMPT, ACCOUNT_MENU_PROMPT])


def enter_email(connection: GameSession) -> None:
    """Send the harness email at the email prompt and wait for the password prompt."""
    connection.send_line(HARNESS_EMAIL)
    connection.expect([LOGIN_PASSWORD_PROMPT])


def sign_in(connection: GameSession) -> str:
    """Sign in with the harness account and return everything read up to the account menu."""
    enter_email(connection)
    reply = answer_password(connection, HARNESS_PASSWORD)
    assert ACCOUNT_MENU_PROMPT in reply, reply
    return reply


def open_roster(connection: GameSession) -> str:
    """Sign in, choose the roster from the account menu and return its first rendering."""
    sign_in(connection)
    connection.send_line(ACCOUNT_MENU_PLAY)
    return connection.expect([CHARACTER_CHOICE_PROMPT])


def roster_answer(connection: GameSession, text: str) -> str:
    """Send text at the roster prompt and return the reply up to the next prompt."""
    connection.send_line(text)
    return connection.expect([CHARACTER_CHOICE_PROMPT, CHARACTER_MENU_PROMPT, ACCOUNT_MENU_PROMPT])


def roster_names(roster_text: str) -> list[str]:
    """Return the character names of a roster rendering, in the order shown."""
    rows = ROSTER_ROW_PATTERN.findall(roster_text)
    return [match[3] for match in rows]


def roster_row_numbers(roster_text: str) -> list[int]:
    """Return the row numbers of a roster rendering, in the order shown."""
    rows = ROSTER_ROW_PATTERN.findall(roster_text)
    return [int(match[0]) for match in rows]


def assert_rows_numbered_from_one(roster_text: str) -> None:
    """Assert the rendering's rows are numbered 1, 2, ... in the order shown."""
    row_numbers = roster_row_numbers(roster_text)
    assert row_numbers == list(range(1, len(row_numbers) + 1)), roster_text


def enter_selected_character(connection: GameSession) -> str:
    """Enter the game from the character menu and return the name of the character's room."""
    connection.send_line(CHARACTER_MENU_ENTER)
    connection.expect([ENTER_GAME_REPLY])
    looked = connection.command("look")
    return looked.room_name()


def new_name_answer(connection: GameSession, name: str) -> str:
    """Send name at the new character name prompt and return the reply up to the next prompt."""
    connection.send_line(name)
    outcomes = [NEW_CHARACTER_NAME_PROMPT, ROLEPLAY_QUESTION_END, ACCOUNT_MENU_PROMPT, LOGIN_EMAIL_PROMPT]
    return connection.expect(outcomes)


def start_new_character(connection: GameSession) -> None:
    """Sign in and choose to create a new character, up to the name prompt."""
    sign_in(connection)
    connection.send_line(ACCOUNT_MENU_NEW_CHARACTER)
    connection.expect([NEW_CHARACTER_NAME_PROMPT])


def forbid_word(lib_dir: Path, word: str) -> None:
    """Make word the only one a new character's name may not contain."""
    (lib_dir / FORBIDDEN_WORDS_FILE).write_text(f"{word}\n", encoding="utf-8")


def answer_up_to_last_creation_question(connection: GameSession, name: str) -> None:
    """Sign in and create a human warrior called name, stopping at the last creation question."""
    start_new_character(connection)
    question = new_name_answer(connection, name)
    assert ROLEPLAY_QUESTION_FORMAT.format(name) in question, question
    connection.send_line("y")
    for creation_question, answer in CREATION_ANSWERS:
        connection.expect([creation_question])
        connection.send_line(answer)
    connection.expect([LAST_CREATION_QUESTION_END])


def select_leaver(connection: GameSession) -> None:
    """Sign in and select LEAVER, up to its character menu."""
    sign_in(connection)
    connection.send_line(ACCOUNT_MENU_PLAY)
    connection.expect([CHARACTER_CHOICE_PROMPT])
    connection.send_line(LEAVER.name)
    connection.expect([CHARACTER_MENU_PROMPT])


def exhaust_passwords(connection: GameSession) -> list[str]:
    """Enter the harness email, then wrong passwords until none are left; return each reply."""
    enter_email(connection)
    return [answer_password(connection, WRONG_PASSWORD) for _attempt in range(ATTEMPTS_ALLOWED)]


def request_reset(connection: GameSession) -> str:
    """Run out the password attempts, ask the reset menu for a code, return the request's reply."""
    replies = exhaust_passwords(connection)
    assert RESET_MENU_LINES[0] in replies[-1], replies[-1]
    connection.send_line(RESET_MENU_RESET)
    requested = connection.expect([RESET_CODE_PROMPT])
    for requested_line in RESET_REQUESTED_LINES:
        assert requested_line in requested, requested
    return requested


@pytest.mark.account_menu_sessions
@pytest.mark.characters(IMPLEMENTOR)
def test_logging_out_of_the_account_menu_says_goodbye_and_closes_the_connection(server) -> None:
    """Pins the account menu's 0: it prints Goodbye. and then the server closes the connection."""
    with account_connection(server.handle, server.run_dir, "logout") as connection:
        sign_in(connection)
        connection.send_line(ACCOUNT_MENU_LOG_OUT)
        farewell = connection.expect([GOODBYE_REPLY, ACCOUNT_MENU_PROMPT])
        assert GOODBYE_REPLY in farewell, farewell
        assert closes_within(connection, CLOSE_TIMEOUT_SECONDS), (
            f"the connection stayed open after {GOODBYE_REPLY!r}"
        )


@pytest.mark.account_menu_sessions
@pytest.mark.characters(LEAVER, IMPLEMENTOR)
def test_a_character_keeps_its_gear_when_its_other_login_ends_at_the_menu(server) -> None:
    """Pins that two logins of one character do not cost it its gear.

    Both wait at the character menu; one goes back to the account menu, then the other enters the
    game.
    """
    leaver = server.login(LEAVER.name)
    implementor = server.login(IMPLEMENTOR.name)
    goto(implementor, world.ROOM_ARENA_CENTRE)
    give_new_object(
        implementor,
        world.OBJECT_LEATHER_CAP,
        "cap",
        LEAVER.name.lower(),
        short_description=world.OBJECT_LEATHER_CAP_SHORT_DESCRIPTION,
    )
    leaver.expect([world.OBJECT_LEATHER_CAP_SHORT_DESCRIPTION])
    # The stop saves the character with the cap; quitting would drop it.
    server.restart()

    with account_connection(server.handle, server.run_dir, "waiting") as waiting:
        select_leaver(waiting)
        with account_connection(server.handle, server.run_dir, "leaving") as leaving:
            select_leaver(leaving)
            leaving.send_line(CHARACTER_MENU_BACK)
            leaving.expect([ACCOUNT_MENU_PROMPT])
        waiting.send_line(CHARACTER_MENU_ENTER)
        entered = waiting.expect([ENTER_GAME_REPLY, EQUIPMENT_LOST])
        assert EQUIPMENT_LOST not in entered, entered
        carried = waiting.command("inventory")
        assert carried.contains(world.OBJECT_LEATHER_CAP_SHORT_DESCRIPTION), carried.text


@pytest.mark.account_menu_sessions
@pytest.mark.characters(LEAVER, IMPLEMENTOR)
def test_a_character_enters_the_game_as_it_was_last_saved(server) -> None:
    """Pins that a login waiting at the character menu enters with the latest saved values.

    The character plays on another connection meanwhile, where its gold and experience change, and
    quits.
    """
    implementor = server.login(IMPLEMENTOR.name)
    target = f"player {LEAVER.name.lower()}"
    with account_connection(server.handle, server.run_dir, "waiting") as waiting:
        select_leaver(waiting)
        with playing_connection(server.handle, server.run_dir, LEAVER) as playing:
            wizset(implementor, target, "gold", CHANGED_COPPER)
            wizset(implementor, target, "exp", CHANGED_EXPERIENCE)
            playing.send_line("quit")
            playing.expect([CHARACTER_MENU_PROMPT])
        waiting.send_line(CHARACTER_MENU_ENTER)
        waiting.expect([ENTER_GAME_REPLY])
        # The save rewrites the character's file with the values it is playing with.
        waiting.command("save")
        saved_path = account_file(server.lib_dir, LEAVER.name, "character")
        saved_text = saved_path.read_text(encoding="utf-8")
        points = json.loads(saved_text)["points"]
        assert points["gold"] == CHANGED_COPPER, points
        assert points["experience"] == CHANGED_EXPERIENCE, points


@pytest.mark.account_menu_sessions
@pytest.mark.characters(LEAVER)
def test_a_character_quits_back_through_both_menus_and_logs_out(server) -> None:
    """Pins quitting back through both menus: character menu, account menu, then log-out.

    Quitting a character leaves the connection at the character menu, whose 0 returns to the
    account menu, whose 0 says Goodbye., logs the account out in game.log and closes the
    connection.
    """
    with playing_connection(server.handle, server.run_dir, LEAVER) as connection:
        connection.send_line("quit")
        quit_reply = connection.expect([CHARACTER_MENU_PROMPT, ACCOUNT_MENU_PROMPT])
        assert QUIT_DROP_REPLY in quit_reply and CHARACTER_MENU_PROMPT in quit_reply, quit_reply
        connection.send_line(CHARACTER_MENU_BACK)
        account_menu = connection.expect([ACCOUNT_MENU_PROMPT, CHARACTER_MENU_PROMPT])
        assert ACCOUNT_MENU_HEADER in account_menu and ACCOUNT_MENU_PROMPT in account_menu, account_menu
        logged_out_early = log_lines_holding(server.handle.log_path, ACCOUNT_LOGOUT_LOG_LINE)
        assert logged_out_early == [], "logged out before the account menu's 0"
        connection.send_line(ACCOUNT_MENU_LOG_OUT)
        farewell = connection.expect([GOODBYE_REPLY, ACCOUNT_MENU_PROMPT])
        assert GOODBYE_REPLY in farewell, farewell
        assert closes_within(connection, CLOSE_TIMEOUT_SECONDS), (
            f"the connection stayed open after {GOODBYE_REPLY!r}"
        )

    logout_lines = log_lines_holding(server.handle.log_path, ACCOUNT_LOGOUT_LOG_LINE)
    assert len(logout_lines) == 1, read_game_log(server.handle.log_path)


@pytest.mark.account_menu_passwords
@pytest.mark.characters(IMPLEMENTOR)
def test_the_fifth_wrong_password_opens_the_reset_menu(server) -> None:
    """Pins the reset menu: four wrong passwords prompt again; the fifth shows the menu instead."""
    with account_connection(server.handle, server.run_dir, "resetmenu") as connection:
        replies = exhaust_passwords(connection)
        for earlier_reply in replies[:-1]:
            assert INVALID_CREDENTIALS_REPLY in earlier_reply, earlier_reply
            assert LOGIN_PASSWORD_PROMPT in earlier_reply, earlier_reply
            assert RESET_MENU_LINES[0] not in earlier_reply, earlier_reply
        last_reply = replies[-1]
        assert INVALID_CREDENTIALS_REPLY in last_reply, last_reply
        assert LOGIN_PASSWORD_PROMPT not in last_reply, last_reply
        for menu_line in RESET_MENU_LINES:
            assert menu_line in last_reply, last_reply


@pytest.mark.account_menu_passwords
@pytest.mark.characters(IMPLEMENTOR)
def test_five_wrong_reset_codes_end_the_reset_and_close_the_connection(server) -> None:
    """Pins wrong reset codes: four prompt again and the fifth closes the connection.

    The codes follow a reset request. The request's reply is the same whether or not a code was
    sent; the harness's server has no mail program, so none is.
    """
    with account_connection(server.handle, server.run_dir, "resetcode") as connection:
        request_reset(connection)
        for _attempt in range(ATTEMPTS_ALLOWED - 1):
            connection.send_line(WRONG_RESET_CODE)
            reply = connection.expect([RESET_CODE_PROMPT, TOO_MANY_RESET_CODES_LINES[1]])
            assert INVALID_RESET_CODE_REPLY in reply and RESET_CODE_PROMPT in reply, reply
        connection.send_line(WRONG_RESET_CODE)
        last_reply = connection.expect([RESET_CODE_PROMPT, TOO_MANY_RESET_CODES_LINES[1]])
        for closing_line in TOO_MANY_RESET_CODES_LINES:
            assert closing_line in last_reply, last_reply
        assert RESET_CODE_PROMPT not in last_reply, last_reply
        assert closes_within(connection, CLOSE_TIMEOUT_SECONDS), "the connection stayed open after the last wrong code"


def spend_reset_code(server, label: str) -> None:
    """Request a reset code on a new connection, then enter wrong codes until it closes."""
    with account_connection(server.handle, server.run_dir, label) as connection:
        request_reset(connection)
        for _attempt in range(ATTEMPTS_ALLOWED):
            connection.send_line(WRONG_RESET_CODE)
            connection.expect([RESET_CODE_PROMPT, TOO_MANY_RESET_CODES_LINES[1]])
        assert closes_within(connection, CLOSE_TIMEOUT_SECONDS), "the connection stayed open after the last wrong code"


@pytest.mark.account_menu_passwords
@pytest.mark.characters(IMPLEMENTOR)
def test_five_wrong_reset_codes_clear_the_stored_code_but_keep_when_it_was_sent(server) -> None:
    """Pins the record after five wrong codes: the code goes, its attempts and send time stay.

    The account record keeps the spent attempts and when the code was sent, clears the code and
    its expiry, and counts the five wrong passwords before it.
    """
    spend_reset_code(server, "spentcode")
    account = stored_account(server.lib_dir)
    field_names = (
        "password_reset_attempt_count",
        "password_reset_code_hash",
        "password_reset_code_expires_at",
        "failed_login_count",
    )
    spent_fields = {field_name: account[field_name] for field_name in field_names}
    assert spent_fields == {
        "password_reset_attempt_count": ATTEMPTS_ALLOWED,
        "password_reset_code_hash": "",
        "password_reset_code_expires_at": 0,
        "failed_login_count": ATTEMPTS_ALLOWED,
    }, account
    assert account["password_reset_code_sent_at"] > 0, account


@pytest.mark.account_menu_passwords
@pytest.mark.characters(IMPLEMENTOR)
def test_a_second_reset_request_within_a_minute_sends_no_new_code(server) -> None:
    """Pins the reset cooldown: a second request inside it reads like the first but sends no code.

    The second request, inside the 60-second cooldown, leaves the stored send time alone and logs a
    request; the next login counts all ten wrong passwords. The first request logs `send failed`
    when the server has no mail program and `requested` when it has one; the cooldown's request logs
    `requested` either way.
    """
    first_request_started = time.monotonic()
    spend_reset_code(server, "cooldownfirst")
    first_account = stored_account(server.lib_dir)
    first_sent_at = first_account["password_reset_code_sent_at"]
    with account_connection(server.handle, server.run_dir, "cooldownsecond") as connection:
        request_reset(connection)
        elapsed = time.monotonic() - first_request_started
        if elapsed >= RESET_REQUESTS_TIME_ALLOWED:
            pytest.fail(
                f"the two reset requests took {elapsed:.0f}s; they must fall inside the "
                f"{RESET_RESEND_COOLDOWN_SECONDS}s cooldown"
            )

    account = stored_account(server.lib_dir)
    assert account["password_reset_code_sent_at"] == first_sent_at, account
    assert account["failed_login_count"] == 2 * ATTEMPTS_ALLOWED, account
    log_text = read_game_log(server.handle.log_path)
    log_lines = log_text.splitlines()
    request_lines = [line for line in log_lines if is_reset_request_line(line)]
    assert len(request_lines) == 2 and RESET_REQUEST_LOG_LINES[0] in request_lines[1], request_lines

    with account_connection(server.handle, server.run_dir, "cooldownlogin") as connection:
        login = sign_in(connection)
        assert FAILED_LOGIN_NOTICE_FORMAT.format(2 * ATTEMPTS_ALLOWED) in login, login


def is_reset_request_line(log_line: str) -> bool:
    """Return whether log_line holds one of RESET_REQUEST_LOG_LINES."""
    return any(marker in log_line for marker in RESET_REQUEST_LOG_LINES)


def open_reset_with_known_code(server, connection: GameSession) -> None:
    """Request a reset code, then store the account's own password hash as the code's hash.

    The server mails the code and keeps only its hash, both made by the same crypt call
    (generate_hash_for_secret, account_management.cpp), and re-reads the record for every code it
    checks; the account's password is then the code.
    """
    request_reset(connection)
    account_path = server.lib_dir / HARNESS_ACCOUNT_FILE
    record = account_path.read_text(encoding="utf-8")
    account = json.loads(record)
    assert account["password_reset_code_hash"] and account["password_reset_code_expires_at"] > 0, account
    stored_code = f'"password_reset_code_hash": "{account["password_reset_code_hash"]}"'
    assert record.count(stored_code) == 1, record
    known_code = f'"password_reset_code_hash": "{account["password_hash"]}"'
    rewritten = record.replace(stored_code, known_code)
    account_path.write_text(rewritten, encoding="utf-8")


@pytest.mark.account_menu_passwords
@pytest.mark.characters(IMPLEMENTOR)
def test_a_correct_reset_code_sets_a_new_password_and_the_old_one_stops_working(server) -> None:
    """Pins a completed reset: the new password signs in and the old one is refused.

    A correct reset code asks for a new password twice, says it was updated and closes the
    connection; afterwards the old password is refused and the new one signs in.
    """
    with account_connection(server.handle, server.run_dir, "resetdone") as connection:
        open_reset_with_known_code(server, connection)
        connection.send_line(HARNESS_PASSWORD)
        code_outcomes = [NEW_PASSWORD_PROMPT, RESET_CODE_PROMPT, TOO_MANY_RESET_CODES_LINES[1]]
        code_accepted = connection.expect(code_outcomes)
        assert NEW_PASSWORD_PROMPT in code_accepted and INVALID_RESET_CODE_REPLY not in code_accepted, code_accepted
        connection.send_line(NEW_PASSWORD)
        connection.expect([RETYPE_PASSWORD_PROMPT])
        connection.send_line(NEW_PASSWORD)
        updated = connection.expect([PASSWORD_UPDATED_LINES[1], NEW_PASSWORD_PROMPT])
        for updated_line in PASSWORD_UPDATED_LINES:
            assert updated_line in updated, updated
        assert closes_within(connection, CLOSE_TIMEOUT_SECONDS), (
            "the connection stayed open after the password was updated"
        )

    reset_account = stored_account(server.lib_dir)
    assert reset_account["password_reset_by"] == "forgot-password", reset_account

    with account_connection(server.handle, server.run_dir, "resetlogin") as connection:
        enter_email(connection)
        old_password = answer_password(connection, HARNESS_PASSWORD)
        assert INVALID_CREDENTIALS_REPLY in old_password and LOGIN_PASSWORD_PROMPT in old_password, old_password
        new_password = answer_password(connection, NEW_PASSWORD)
        assert ACCOUNT_MENU_HEADER in new_password and ACCOUNT_MENU_PROMPT in new_password, new_password


@pytest.mark.account_menu_passwords
@pytest.mark.characters(IMPLEMENTOR)
def test_a_reset_refuses_a_short_new_password_and_a_mismatched_retype(server) -> None:
    """Pins a reset's refusals: a short new password and a mismatched retype, changing nothing.

    After a correct reset code, a password under eight characters and a retype that differs each
    say why and ask for the new password again.
    """
    with account_connection(server.handle, server.run_dir, "resetrefused") as connection:
        open_reset_with_known_code(server, connection)
        connection.send_line(HARNESS_PASSWORD)
        connection.expect([NEW_PASSWORD_PROMPT])
        connection.send_line(SHORT_PASSWORD)
        short = connection.expect([NEW_PASSWORD_PROMPT, RETYPE_PASSWORD_PROMPT])
        assert SHORT_PASSWORD_REPLY in short and RETYPE_PASSWORD_PROMPT not in short, short
        connection.send_line(NEW_PASSWORD)
        connection.expect([RETYPE_PASSWORD_PROMPT])
        connection.send_line(MISMATCHED_PASSWORD)
        mismatch = connection.expect([NEW_PASSWORD_PROMPT, PASSWORD_UPDATED_LINES[1]])
        assert PASSWORD_MISMATCH_REPLY in mismatch and NEW_PASSWORD_PROMPT in mismatch, mismatch
        assert PASSWORD_UPDATED_LINES[0] not in mismatch, mismatch

    account = stored_account(server.lib_dir)
    assert account["password_reset_by"] == "", account


@pytest.mark.account_menu_passwords
@pytest.mark.characters(IMPLEMENTOR)
def test_failed_logins_are_reported_at_the_next_successful_login(server) -> None:
    """Pins the failed-login notice: a login after two wrong passwords opens with the count.

    The notice's next line names the address the attempts came from, which differs between
    launchers, so only the count line is asserted.
    """
    failed_attempts = 2
    with account_connection(server.handle, server.run_dir, "notice") as connection:
        enter_email(connection)
        for _attempt in range(failed_attempts):
            reply = answer_password(connection, WRONG_PASSWORD)
            assert INVALID_CREDENTIALS_REPLY in reply, reply
        login = answer_password(connection, HARNESS_PASSWORD)
        assert ACCOUNT_MENU_PROMPT in login, login
        assert FAILED_LOGIN_NOTICE_FORMAT.format(failed_attempts) in login, login


@pytest.mark.account_menu_passwords
@pytest.mark.characters(IMPLEMENTOR)
def test_one_failed_login_is_reported_in_the_singular(server) -> None:
    """Pins the notice after a single wrong password: it says ATTEMPT, not ATTEMPTS."""
    with account_connection(server.handle, server.run_dir, "noticesingular") as connection:
        enter_email(connection)
        wrong = answer_password(connection, WRONG_PASSWORD)
        assert INVALID_CREDENTIALS_REPLY in wrong, wrong
        login = answer_password(connection, HARNESS_PASSWORD)
        assert ONE_FAILED_LOGIN_NOTICE in login, login
        assert FAILED_LOGIN_PLURAL_WORD not in login, login


@pytest.mark.account_menu_passwords
@pytest.mark.characters(IMPLEMENTOR)
def test_the_failed_login_notice_is_shown_only_once(server) -> None:
    """Pins that the login showing the failed-login notice clears the count; the next shows none."""
    with account_connection(server.handle, server.run_dir, "noticefirst") as connection:
        enter_email(connection)
        wrong = answer_password(connection, WRONG_PASSWORD)
        assert INVALID_CREDENTIALS_REPLY in wrong, wrong
        first_login = answer_password(connection, HARNESS_PASSWORD)
        assert FAILED_LOGIN_NOTICE_WORDS in first_login, first_login
        connection.send_line(ACCOUNT_MENU_LOG_OUT)
        connection.expect([GOODBYE_REPLY])

    with account_connection(server.handle, server.run_dir, "noticesecond") as connection:
        second_login = sign_in(connection)
        assert FAILED_LOGIN_NOTICE_WORDS not in second_login, second_login


@pytest.mark.account_menu_characters
@pytest.mark.characters(IMPLEMENTOR)
def test_a_new_character_name_already_linked_or_not_all_letters_is_refused(server) -> None:
    """Pins the new character prompt's refusals of a linked name and a name with a digit.

    Each is refused with its reason, and the name prompt comes back.
    """
    with account_connection(server.handle, server.run_dir, "newnamerefused") as connection:
        start_new_character(connection)
        linked = new_name_answer(connection, IMPLEMENTOR.name)
        assert NAME_ALREADY_LINKED_REPLY in linked and NEW_CHARACTER_NAME_PROMPT in linked, linked
        malformed = new_name_answer(connection, MALFORMED_NEW_NAME)
        assert INVALID_NAME_REPLY in malformed and NEW_CHARACTER_NAME_PROMPT in malformed, malformed


@pytest.mark.account_menu_characters
@pytest.mark.characters(IMPLEMENTOR)
def test_a_free_new_character_name_is_offered_for_confirmation_and_no_returns_to_the_account_menu(server) -> None:
    """Pins the new character prompt's roleplay question for a free name; no returns to the menu."""
    with account_connection(server.handle, server.run_dir, "newnamefree") as connection:
        start_new_character(connection)
        question = new_name_answer(connection, FREE_NEW_NAME)
        assert ROLEPLAY_QUESTION_FORMAT.format(FREE_NEW_NAME) in question, question
        connection.send_line("n")
        declined_outcomes = [ACCOUNT_MENU_PROMPT, NEW_CHARACTER_NAME_PROMPT, LOGIN_EMAIL_PROMPT]
        declined = connection.expect(declined_outcomes)
        assert ACCOUNT_MENU_HEADER in declined and ACCOUNT_MENU_PROMPT in declined, declined
        assert NEW_CHARACTER_NAME_PROMPT not in declined, declined


@pytest.mark.account_menu_characters
@pytest.mark.xfail(
    strict=True,
    raises=AssertionError,
    reason="a new character name that is not allowed is refused as soon as it is typed",
)
@pytest.mark.characters(IMPLEMENTOR)
def test_a_name_that_is_not_allowed_is_offered_for_confirmation(server) -> None:
    """Legacy pin: a new character name that is not allowed still gets the roleplay question.

    Only the answer to the question refuses it.
    """
    with account_connection(server.handle, server.run_dir, "offered") as connection:
        start_new_character(connection)
        question = new_name_answer(connection, FILL_WORD_NAME)
        assert ROLEPLAY_QUESTION_FORMAT.format(FILL_WORD_NAME) in question, question


@pytest.mark.account_menu_characters
@pytest.mark.characters(IMPLEMENTOR)
def test_a_name_that_is_not_allowed_is_refused_as_soon_as_it_is_typed(server) -> None:
    """Pins the new character prompt's refusals of a filler word and a name with a forbidden word.

    Each is refused with its reason, without naming the forbidden word, and the name prompt comes
    back and takes an allowed name.
    """
    forbid_word(server.lib_dir, FORBIDDEN_WORD)
    with account_connection(server.handle, server.run_dir, "notallowed") as connection:
        start_new_character(connection)
        for name, reply in ((FILL_WORD_NAME, FILL_WORD_REPLY), (FORBIDDEN_NAME, FORBIDDEN_NAME_REPLY)):
            refused = new_name_answer(connection, name)
            assert reply in refused and NEW_CHARACTER_NAME_PROMPT in refused, refused
            assert ROLEPLAY_QUESTION_END not in refused, refused

        question = new_name_answer(connection, FREE_NEW_NAME)
        assert ROLEPLAY_QUESTION_FORMAT.format(FREE_NEW_NAME) in question, question


@pytest.mark.account_menu_characters
@pytest.mark.characters(IMPLEMENTOR)
def test_a_name_refused_at_the_new_character_confirmation_is_followed_by_another_name(server) -> None:
    """Fix pin (#791): a name refused at the new character confirmation is followed by another name.

    The name is forbidden between the question and its answer, so only the confirmation refuses it.
    It takes the next name as a new character's and goes on to the sex question. #791 made the name
    prompt take the next name; before it, the account email prompt read it.
    """
    with account_connection(server.handle, server.run_dir, "forbiddenlate") as connection:
        start_new_character(connection)
        question = new_name_answer(connection, FORBIDDEN_NAME)
        assert ROLEPLAY_QUESTION_FORMAT.format(FORBIDDEN_NAME) in question, question
        forbid_word(server.lib_dir, FORBIDDEN_WORD)
        connection.send_line("y")
        refused = connection.expect([ILLEGAL_NAME_REPLY, NEW_CHARACTER_ACCEPTED_REPLY])
        assert ILLEGAL_NAME_REPLY in refused and NEW_CHARACTER_ACCEPTED_REPLY not in refused, refused

        retried = new_name_answer(connection, FREE_NEW_NAME)
        assert ROLEPLAY_QUESTION_FORMAT.format(FREE_NEW_NAME) in retried, retried
        connection.send_line("y")
        accepted = connection.expect([CREATION_ANSWERS[0][0], ILLEGAL_NAME_REPLY])
        assert NEW_CHARACTER_ACCEPTED_REPLY in accepted, accepted


@pytest.mark.account_menu_characters
@pytest.mark.characters(IMPLEMENTOR)
def test_a_new_name_another_connection_took_first_returns_to_the_account_menu(server) -> None:
    """Fix pin (#791): the slower of two connections creating one name returns to the account menu.

    Both reach the last creation question with the same free name. The first to answer gets its
    character menu; the other is told the name is taken, reads the account menu and can start
    another character. #791 made the refusal end the creation; before it, the server crashed.
    """
    with (
        account_connection(server.handle, server.run_dir, "faster") as faster,
        account_connection(server.handle, server.run_dir, "slower") as slower,
    ):
        answer_up_to_last_creation_question(faster, FREE_NEW_NAME)
        answer_up_to_last_creation_question(slower, FREE_NEW_NAME)
        faster.send_line("y")
        faster.expect([CHARACTER_MENU_PROMPT])

        slower.send_line("y")
        refused = slower.expect([ACCOUNT_MENU_PROMPT, CHARACTER_MENU_PROMPT])
        assert NAME_ALREADY_LINKED_REPLY in refused and CREATION_CANCELLED_REPLY in refused, refused
        assert ACCOUNT_MENU_PROMPT in refused and CHARACTER_MENU_PROMPT not in refused, refused

        slower.send_line(ACCOUNT_MENU_NEW_CHARACTER)
        slower.expect([NEW_CHARACTER_NAME_PROMPT])


@pytest.mark.account_menu_characters
@pytest.mark.characters(IMPLEMENTOR, RENAMEE)
def test_renaming_a_playing_character_moves_its_account_files_and_frees_the_old_name(server) -> None:
    """Pins a rename of a playing character: its account files move and the old name is free.

    `wizset player <name> name <new>` on an account-native character renames it in the account
    (account show, and its three files in the account folder), and the new character prompt then
    treats the old name as free and the new one as linked.
    """
    implementor = server.login(IMPLEMENTOR.name)
    server.login(RENAMEE.name)
    account_folder = (server.lib_dir / HARNESS_ACCOUNT_FILE).parent
    renamed = implementor.command(f"wizset player {RENAMEE.name.lower()} name {RENAMED_TO}")
    assert RENAME_DONE_REPLY in renamed.text, renamed.text
    shown = account_show_characters(implementor)
    assert shown == f"Characters (2): {IMPLEMENTOR.name.lower()}, {RENAMED_TO.lower()}", shown
    name_starts = (f"{RENAMEE.name.lower()}.", f"{RENAMED_TO.lower()}.")
    character_files = sorted(entry.name for entry in account_folder.iterdir() if entry.name.startswith(name_starts))
    expected_files = sorted(f"{RENAMED_TO.lower()}.{kind}.json" for kind in CHARACTER_FILE_KINDS)
    assert character_files == expected_files, character_files

    with account_connection(server.handle, server.run_dir, "renamedmenu") as connection:
        start_new_character(connection)
        new_name = new_name_answer(connection, RENAMED_TO)
        assert NAME_ALREADY_LINKED_REPLY in new_name, new_name
        old_name = new_name_answer(connection, RENAMEE.name)
        assert ROLEPLAY_QUESTION_FORMAT.format(RENAMEE.name) in old_name, old_name


@pytest.mark.account_menu_characters
@pytest.mark.characters(IMPLEMENTOR, RENAMEE)
def test_renaming_a_character_to_a_taken_name_is_refused_and_changes_nothing(server) -> None:
    """Pins a rename to a taken name: it is refused with its reason, and nothing changes.

    The account and its files keep the old name.
    """
    implementor = server.login(IMPLEMENTOR.name)
    server.login(RENAMEE.name)
    account_folder = (server.lib_dir / HARNESS_ACCOUNT_FILE).parent
    refused = implementor.command(f"wizset player {RENAMEE.name.lower()} name {IMPLEMENTOR.name}")
    assert RENAME_TAKEN_REPLY in refused.text and RENAME_DONE_REPLY not in refused.text, refused.text
    shown = account_show_characters(implementor)
    assert shown == f"Characters (2): {IMPLEMENTOR.name.lower()}, {RENAMEE.name.lower()}", shown
    for kind in CHARACTER_FILE_KINDS:
        assert (account_folder / f"{RENAMEE.name.lower()}.{kind}.json").is_file(), kind


@pytest.mark.account_menu_roster
@pytest.mark.characters(*ROSTER)
def test_the_roster_selects_a_character_by_its_full_name_in_any_case(server) -> None:
    """Pins that a linked character's full name selects it at the roster, in any case."""
    with account_connection(server.handle, server.run_dir, "byname") as connection:
        open_roster(connection)
        reply = roster_answer(connection, "aSWIN")
        assert CHARACTER_MENU_PROMPT in reply and ROSTER_SELECTION_ERROR_REPLY not in reply, reply
        entered_room = enter_selected_character(connection)
        assert entered_room == world.ROOM_ARENA_WEST_NAME, entered_room
        connection.quit()


@pytest.mark.account_menu_roster
@pytest.mark.characters(*ROSTER)
def test_the_roster_rejects_the_start_of_a_name(server) -> None:
    """Pins that selecting by name needs the whole name; its first letters select nobody."""
    with account_connection(server.handle, server.run_dir, "prefix") as connection:
        open_roster(connection)
        reply = roster_answer(connection, "Asw")
        assert ROSTER_SELECTION_ERROR_REPLY in reply and CHARACTER_CHOICE_PROMPT in reply, reply
        assert CHARACTER_MENU_PROMPT not in reply, reply


@pytest.mark.account_menu_roster
@pytest.mark.parametrize(
    ("sort_key", "expected_names"),
    [
        pytest.param("A", ["Aswin", "Grishak", "Helwyn", "Mordak", "Tarwen"], id="name"),
        pytest.param("a", ["Aswin", "Grishak", "Helwyn", "Mordak", "Tarwen"], id="name-lower-case"),
        pytest.param("L", LEVEL_ORDER, id="level"),
        pytest.param("l", LEVEL_ORDER, id="level-lower-case"),
        pytest.param("C", ["Aswin", "Helwyn", "Tarwen", "Mordak", "Grishak"], id="race"),
    ],
)
@pytest.mark.characters(*ROSTER)
def test_a_sort_key_reorders_the_roster(server, sort_key: str, expected_names: Sequence[str]) -> None:
    """Pins the sort keys: the roster shows link order until a key, in either case, reorders it.

    The rows stay numbered from 1 in the order shown. Race order follows the game's race numbers
    (human 1, wood elf 3, uruk-hai 11, orc 13), in link order between equals. The side key has its
    own test, with its headers.
    """
    with account_connection(server.handle, server.run_dir, f"sort{sort_key}") as connection:
        first_rendering = open_roster(connection)
        assert roster_names(first_rendering) == LINK_ORDER, first_rendering
        assert_rows_numbered_from_one(first_rendering)
        sorted_rendering = roster_answer(connection, sort_key)
        assert roster_names(sorted_rendering) == expected_names, sorted_rendering
        assert_rows_numbered_from_one(sorted_rendering)


@pytest.mark.account_menu_roster
@pytest.mark.characters(*ROSTER)
def test_the_side_sort_lists_good_then_evil_under_their_headers(server) -> None:
    """Pins the side sort: Good, then Evil, A-Z within each, under their own headers.

    The headers are -- Good -- and -- Evil --, never Lights or Darks; row numbers run on across
    the headers.
    """
    with account_connection(server.handle, server.run_dir, "sideheaders") as connection:
        open_roster(connection)
        rendering = roster_answer(connection, "S")
        assert GOOD_SECTION_HEADER in rendering and EVIL_SECTION_HEADER in rendering, rendering
        good_section, evil_section = rendering.split(EVIL_SECTION_HEADER)
        assert roster_names(good_section) == ["Aswin", "Helwyn", "Tarwen"], rendering
        assert roster_names(evil_section) == ["Grishak", "Mordak"], rendering
        assert_rows_numbered_from_one(rendering)
        for forbidden_word in FORBIDDEN_SIDE_WORDS:
            assert forbidden_word not in rendering, rendering


@pytest.mark.account_menu_roster
@pytest.mark.parametrize(
    ("filter_key", "label", "expected_names"),
    [
        pytest.param("W", "Warrior", ["Grishak", "Mordak"], id="warrior"),
        pytest.param("w", "Warrior", ["Grishak", "Mordak"], id="warrior-lower-case"),
        pytest.param("R", "Ranger", ["Aswin"], id="ranger"),
        pytest.param("T", "Mystic", ["Helwyn"], id="mystic"),
        pytest.param("M", "Mage", ["Tarwen"], id="mage"),
    ],
)
@pytest.mark.characters(*ROSTER)
def test_a_filter_key_shows_only_that_class_and_counts_them(
    server, filter_key: str, label: str, expected_names: Sequence[str]
) -> None:
    """Pins the filter keys: each lists only its class, numbered from 1, and a footer counts them.

    A filter key, in either case, lists only the characters whose strongest profession it names,
    and the footer counts them against the whole roster.
    """
    with account_connection(server.handle, server.run_dir, f"filter{filter_key}") as connection:
        open_roster(connection)
        filtered = roster_answer(connection, filter_key)
        assert roster_names(filtered) == expected_names, filtered
        assert_rows_numbered_from_one(filtered)
        footer = FILTER_FOOTER_FORMAT.format(len(expected_names), len(ROSTER), label, filter_key.upper())
        assert footer in filtered, filtered


@pytest.mark.account_menu_roster
@pytest.mark.characters(*ROSTER)
def test_a_filter_after_a_sort_lists_that_class_in_the_sorted_order(server) -> None:
    """Pins that a filter keeps the active sort, renumbered from 1, with the filter's footer.

    Under the race sort the warriors show uruk before orc.
    """
    with account_connection(server.handle, server.run_dir, "sortthenfilter") as connection:
        open_roster(connection)
        roster_answer(connection, "C")
        filtered = roster_answer(connection, "W")
        assert roster_names(filtered) == WARRIORS_IN_RACE_ORDER, filtered
        assert_rows_numbered_from_one(filtered)
        assert FILTER_FOOTER_FORMAT.format(2, len(ROSTER), "Warrior", "W") in filtered, filtered


@pytest.mark.account_menu_roster
@pytest.mark.characters(*ROSTER)
def test_a_number_under_a_filter_selects_the_row_shown_with_that_number(server) -> None:
    """Pins that under the warrior filter, 2 selects the second warrior shown.

    It does not select the account's second character.
    """
    with account_connection(server.handle, server.run_dir, "filterednumber") as connection:
        open_roster(connection)
        filtered = roster_answer(connection, "W")
        assert roster_names(filtered) == ["Grishak", "Mordak"], filtered
        selected = roster_answer(connection, "2")
        assert CHARACTER_MENU_PROMPT in selected, selected
        entered_room = enter_selected_character(connection)
        assert entered_room == ROOM_URUK_IDLE_NAME, entered_room
        connection.quit()


@pytest.mark.account_menu_roster
@pytest.mark.characters(*ROSTER)
def test_a_name_the_filter_hides_still_selects_its_character(server) -> None:
    """Pins that a filter narrows the list but not the names it accepts.

    The mage, hidden by the warrior filter, is selected by name.
    """
    with account_connection(server.handle, server.run_dir, "filteredname") as connection:
        open_roster(connection)
        filtered = roster_answer(connection, "W")
        assert ROSTER_MAGE.name not in roster_names(filtered), filtered
        selected = roster_answer(connection, ROSTER_MAGE.name)
        assert CHARACTER_MENU_PROMPT in selected and ROSTER_SELECTION_ERROR_REPLY not in selected, selected
        entered_room = enter_selected_character(connection)
        assert entered_room == world.ROOM_ARENA_EAST_NAME, entered_room
        connection.quit()


@pytest.mark.account_menu_roster
@pytest.mark.characters(IMPLEMENTOR)
def test_a_filter_that_matches_nobody_says_so(server) -> None:
    """Pins a filter that matches nobody: it lists no row and says no linked character matches.

    The account's only character is a warrior, filtered for rangers.
    """
    with account_connection(server.handle, server.run_dir, "filternobody") as connection:
        open_roster(connection)
        filtered = roster_answer(connection, "R")
        assert NO_FILTER_MATCH_REPLY in filtered, filtered
        assert roster_names(filtered) == [], filtered


@pytest.mark.account_menu_roster
@pytest.mark.characters(IMPLEMENTOR)
def test_a_one_character_roster_counts_one_character(server) -> None:
    """Pins the footer of a one-character roster, which is in the singular."""
    with account_connection(server.handle, server.run_dir, "onecharacter") as connection:
        rendering = open_roster(connection)
        assert roster_names(rendering) == [IMPLEMENTOR.name], rendering
        assert ONE_CHARACTER_FOOTER in rendering and "1 characters" not in rendering, rendering


@pytest.mark.account_menu_roster
@pytest.mark.characters(*ROSTER)
def test_pressing_a_filter_key_again_clears_the_filter(server) -> None:
    """Pins that the active filter's own key clears it and brings every character back."""
    with account_connection(server.handle, server.run_dir, "clearfilter") as connection:
        open_roster(connection)
        filtered = roster_answer(connection, "W")
        assert roster_names(filtered) == ["Grishak", "Mordak"], filtered
        cleared = roster_answer(connection, "W")
        assert roster_names(cleared) == LINK_ORDER, cleared
        assert f"{len(ROSTER)} characters displayed." in cleared, cleared


@pytest.mark.account_menu_roster
@pytest.mark.characters(*ROSTER)
def test_the_roster_keeps_its_sort_in_the_next_session(server) -> None:
    """Pins that a sort chosen before leaving the roster is the next session's first order.

    The sort is stored on the account.
    """
    with account_connection(server.handle, server.run_dir, "sortfirst") as connection:
        open_roster(connection)
        level_sorted = roster_answer(connection, "L")
        assert roster_names(level_sorted) == LEVEL_ORDER, level_sorted
        back_at_menu = roster_answer(connection, "0")
        assert ACCOUNT_MENU_PROMPT in back_at_menu, back_at_menu
        account = stored_account(server.lib_dir)
        assert account["roster_sort"] == "level", account
        connection.send_line(ACCOUNT_MENU_LOG_OUT)
        connection.expect([GOODBYE_REPLY])

    with account_connection(server.handle, server.run_dir, "sortsecond") as connection:
        rendering = open_roster(connection)
        assert roster_names(rendering) == LEVEL_ORDER, rendering


@pytest.mark.account_menu_roster
@pytest.mark.characters(*ROSTER)
def test_a_sort_chosen_before_selecting_a_character_is_kept_in_the_next_session(server) -> None:
    """Pins that a sort chosen before selecting a character is kept for the next session.

    Selecting a character is the other way off the roster that stores a changed sort; it survives
    playing and quitting that character, and the next session shows it first.
    """
    with account_connection(server.handle, server.run_dir, "sortselect") as connection:
        open_roster(connection)
        level_sorted = roster_answer(connection, "L")
        assert roster_names(level_sorted) == LEVEL_ORDER, level_sorted
        selected = roster_answer(connection, "1")
        assert CHARACTER_MENU_PROMPT in selected, selected
        selected_account = stored_account(server.lib_dir)
        assert selected_account["roster_sort"] == "level", selected_account
        entered_room = enter_selected_character(connection)
        assert entered_room == world.ROOM_ARENA_EAST_NAME, entered_room
        connection.quit()

    account = stored_account(server.lib_dir)
    assert account["roster_sort"] == "level", account
    with account_connection(server.handle, server.run_dir, "sortselectnext") as connection:
        rendering = open_roster(connection)
        assert roster_names(rendering) == LEVEL_ORDER, rendering


def link_ghost(server) -> None:
    """Have the implementor link GHOST_NAME, which has no file anywhere, to the harness account."""
    implementor = server.login(IMPLEMENTOR.name)
    linked = implementor.command(f"account addchar {HARNESS_EMAIL} {GHOST_NAME}")
    assert CHARACTER_LINKED_REPLY in linked.text, linked.text


@pytest.mark.account_menu_roster
@pytest.mark.characters(IMPLEMENTOR, SURVIVOR)
def test_a_linked_character_without_a_file_is_listed_last_as_unreadable_and_never_under_a_filter(server) -> None:
    """Pins the row of a linked character whose file cannot be read: unreadable, last, unfiltered.

    The row shows `[ ?? ???]`, sorts last under the name and level sorts although its name would
    sort first, has its own Unavailable section under the side sort, and is left out by a filter.
    """
    link_ghost(server)
    ghost_row = f"3) {UNREADABLE_ROW_PART} {GHOST_NAME}"
    readable_names = [IMPLEMENTOR.name, SURVIVOR.name]
    with account_connection(server.handle, server.run_dir, "ghostrows") as connection:
        linked_order = open_roster(connection)
        linked_names = roster_names(linked_order)
        assert linked_names == [*readable_names, GHOST_NAME] and ghost_row in linked_order, linked_order
        for sort_key in ("A", "L"):
            rendering = roster_answer(connection, sort_key)
            sorted_names = roster_names(rendering)
            assert sorted_names == [*readable_names, GHOST_NAME] and ghost_row in rendering, rendering

        side_sorted = roster_answer(connection, "S")
        side_lines = stripped_lines(side_sorted)
        headers = [line for line in side_lines if line.startswith("-- ")]
        assert headers == [GODS_SECTION_HEADER, GOOD_SECTION_HEADER, UNAVAILABLE_SECTION_HEADER], side_sorted
        unavailable_section = side_sorted.split(UNAVAILABLE_SECTION_HEADER)[1]
        assert roster_names(unavailable_section) == [GHOST_NAME], side_sorted
        filtered = roster_answer(connection, "W")
        assert roster_names(filtered) == readable_names and UNREADABLE_ROW_PART not in filtered, filtered
        assert FILTER_FOOTER_FORMAT.format(2, 3, "Warrior", "W") in filtered, filtered


@pytest.mark.account_menu_roster
@pytest.mark.characters(IMPLEMENTOR, SURVIVOR)
def test_selecting_a_linked_character_without_a_file_is_refused_and_the_roster_still_works(server) -> None:
    """Pins that selecting a linked character with no file is refused and the roster still works.

    The refusal says the character is not ready and shows the roster again, from which a real
    character is then selected and played.
    """
    link_ghost(server)
    with account_connection(server.handle, server.run_dir, "ghostselect") as connection:
        open_roster(connection)
        refused = roster_answer(connection, GHOST_NAME)
        assert NOT_READY_REPLY in refused and CHARACTER_CHOICE_PROMPT in refused, refused
        assert CHARACTER_MENU_PROMPT not in refused, refused
        selected = roster_answer(connection, SURVIVOR.name)
        assert CHARACTER_MENU_PROMPT in selected, selected
        entered_room = enter_selected_character(connection)
        assert entered_room == world.ROOM_ARENA_WEST_NAME, entered_room
        connection.quit()
