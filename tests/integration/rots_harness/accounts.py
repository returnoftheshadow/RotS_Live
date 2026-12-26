"""Connections the server fixture does not manage, and the account-menu text they read.

HarnessServer.login logs a character in and quits it after the test. A scenario about the account
menu itself needs a connection that stops at the email prompt, or one it closes without quitting;
these helpers open one for the length of a with block and close it at the end. Others register a
new account, open the account menu of any account and answer the new character name prompt. The
texts here are the account-menu and `account` command texts two or more account scenario files
share; the login dialogue's own prompts are in session.py and launcher.py. Callers pass the
server's handle and run directory (server.handle, server.run_dir), as GameSession takes them.
"""

from __future__ import annotations

import contextlib
import re
from collections.abc import Iterator
from pathlib import Path

from rots_harness.characters import HARNESS_EMAIL, HARNESS_PASSWORD, Character
from rots_harness.launcher import LOGIN_EMAIL_PROMPT, MAIL_CAPTURE, ServerHandle
from rots_harness.legacy_files import LegacyCharacter
from rots_harness.session import (
    ACCOUNT_MENU_PLAY,
    ACCOUNT_MENU_PROMPT,
    CHARACTER_CHOICE_PROMPT,
    CHARACTER_MENU_ENTER,
    CHARACTER_MENU_PROMPT,
    ENTER_GAME_REPLY,
    LOGIN_PASSWORD_PROMPT,
    GameSession,
    ends_with_prompt,
)

# The account menu's create-a-new-character choice (show_account_menu, interpre.cpp).
ACCOUNT_MENU_NEW_CHARACTER = "4"
# The prompt for a new character's name (CON_ACCTMENU and CON_ACCTNEWCHAR in nanny, interpre.cpp).
NEW_CHARACTER_NAME_PROMPT = "New character name:"
# What a wrong account password prints, and a blocked account's correct one (CON_ACCTPWD in
# nanny, interpre.cpp; authenticate_account). The full stop makes it stricter than session.py's
# BAD_CREDENTIALS_START.
INVALID_CREDENTIALS_REPLY = "Invalid account credentials."
# What a password too short for the account layer prints, at the reset menu's new password and
# for `account passwd` (describe, account_domain/identity_rules.cpp).
SHORT_PASSWORD_REPLY = "Passwords must be at least 8 characters long."
# The start of the character list line of `account show` (format_account_summary,
# account_management_presentation.cpp).
ACCOUNT_SHOW_CHARACTERS_START = "Characters ("
# The level and race columns of a roster row whose character file cannot be read, between the
# row number and the name (format_account_character_short_entry,
# account_management_presentation.cpp).
UNREADABLE_ROW_PART = "[ ?? ???]"
# The question an address without an account gets at the email prompt (CON_NME in nanny,
# interpre.cpp).
CREATE_ACCOUNT_QUESTION = "Create one? (Y/N):"
# The prompt for a new account's password (CON_ACCTNEWCNF and CON_ACCTNEWPWD in nanny).
NEW_ACCOUNT_PASSWORD_PROMPT = "Please enter a password:"
# The prompt after an accepted new account password (CON_ACCTNEWPWD in nanny).
RETYPE_ACCOUNT_PASSWORD_PROMPT = "Please retype your password:"
# The prompt for the mailed code, shown only when the server could mail it
# (show_account_verification_prompt, interpre.cpp).
VERIFICATION_CODE_PROMPT = "Verification code (or type RESEND/CANCEL):"
# The answer at VERIFICATION_CODE_PROMPT that returns to the email prompt (CON_ACCTVERIFY in nanny).
VERIFICATION_CANCEL = "cancel"
# What `account verify` prints (do_account, act_wiz.cpp).
ACCOUNT_VERIFIED_REPLY = "Account email verified."
# The account menu's log-out choice (show_account_menu, interpre.cpp).
ACCOUNT_MENU_LOG_OUT = "0"
# What account log-out prints before the connection closes (CON_ACCTMENU in nanny, interpre.cpp).
GOODBYE_REPLY = "Goodbye."
# Seconds a connection is given to close after its last line: the game loop closes it in the
# CON_CLOSE sweep of a later pass (game_loop, comm.cpp).
CLOSE_TIMEOUT_SECONDS = 3.0
# A password no test gives an account.
WRONG_PASSWORD = "Wrongpass9"
# Wrong passwords before the reset menu, and wrong reset codes before the connection closes
# (nanny, interpre.cpp).
ATTEMPTS_ALLOWED = 5
# The reset menu shown instead of the password prompt after the last wrong password
# (show_account_reset_menu, interpre.cpp).
RESET_MENU_LINES = (
    "1) Reset your account password",
    "0) Disconnect",
    "This menu will close in 90 seconds.",
)
# The reset menu's reset choice (CON_ACCTPWDFAIL in nanny, interpre.cpp).
RESET_MENU_RESET = "1"
# The prompt for the emailed reset code (CON_ACCTPWDFAIL and CON_ACCTFORGOTCODE in nanny).
RESET_CODE_PROMPT = "Reset code:"
# What each wrong reset code but the last prints (CON_ACCTFORGOTCODE in nanny).
INVALID_RESET_CODE_REPLY = "That reset code is invalid."
# The prompt after a correct reset code (CON_ACCTFORGOTCODE in nanny).
NEW_PASSWORD_PROMPT = "New account password:"
# The prompt after the new password (CON_ACCTFORGOTNEW in nanny).
RETYPE_PASSWORD_PROMPT = "Retype the new password:"
# What a completed reset prints before the connection closes (CON_ACCTFORGOTCNF).
PASSWORD_UPDATED_LINES = ("Your password has been updated.", "Please log in again with your new password.")
# The character menu's back-to-the-account-menu choice (show_character_menu_impl, interpre.cpp).
CHARACTER_MENU_BACK = "0"
# What a name another account (or this one) already links prints (CON_ACCTNEWCHAR in nanny).
NAME_ALREADY_LINKED_REPLY = "That character name is already linked to an account."
# The end of the question a free name gets (CON_ACCTNEWCHAR in nanny).
ROLEPLAY_QUESTION_END = "a suitable name for roleplay in Middle-earth (Y/N)?"
# The full question a free name gets; format with the name (CON_ACCTNEWCHAR in nanny).
ROLEPLAY_QUESTION_FORMAT = "Is {} a suitable name for roleplay in Middle-earth (Y/N)?"


@contextlib.contextmanager
def account_connection(handle: ServerHandle, transcript_dir: Path, label: str) -> Iterator[GameSession]:
    """Yield a connection at the account email prompt, closed when the block ends.

    Waits for the email prompt before the block starts, failing with SessionTimeout when it does
    not come. label names its transcript in transcript_dir.
    """
    connection = GameSession(handle, label, HARNESS_EMAIL, HARNESS_PASSWORD, transcript_dir)
    try:
        connection.expect([LOGIN_EMAIL_PROMPT])
        yield connection
    finally:
        connection.close()


@contextlib.contextmanager
def playing_connection(
    handle: ServerHandle, transcript_dir: Path, character: Character | LegacyCharacter
) -> Iterator[GameSession]:
    """Yield a connection logged in as character with GameSession.login, closed when the block ends.

    LoginRefused and transport errors from the login pass through. The server fixture does not
    quit it, so a block that ends without quitting leaves the character linkless.
    """
    connection = GameSession(handle, character.name, HARNESS_EMAIL, HARNESS_PASSWORD, transcript_dir)
    try:
        connection.login()
        yield connection
    finally:
        connection.close()


def closes_within(connection: GameSession, seconds: float) -> bool:
    """Return whether the server closes the connection within seconds.

    Text read meanwhile is discarded.

    Reads for the whole of seconds when the connection stays open. Nothing is asserted.
    """
    try:
        connection.drain(seconds)
    except ConnectionError:
        return True

    return False


def account_show_characters(implementor: GameSession) -> str:
    """Return the stripped character list line `account show` prints for the harness account.

    Sends the command through GameSession.command and asserts the reply holds exactly one line
    starting with ACCOUNT_SHOW_CHARACTERS_START. SessionTimeout passes through.
    """
    reply = implementor.command(f"account show {HARNESS_EMAIL}")
    reply_lines = reply.text.splitlines()
    lines = [line.strip() for line in reply_lines if line.strip().startswith(ACCOUNT_SHOW_CHARACTERS_START)]
    assert len(lines) == 1, reply.text
    return lines[0]


def take_mailed_code(run_dir: Path, email: str, *, reset: bool = False) -> str:
    """Consume this run's verification or reset message after the server prompts for the code.

    An unexpected message stays in the run directory. The failure names the header that differs
    without printing any of the message, which could hold the code.
    """
    path = run_dir / MAIL_CAPTURE
    message = path.read_text(encoding="utf-8")
    purpose = "password reset" if reset else "verification"
    headers, separator, body = message.partition("\n\n")
    if not separator:
        raise AssertionError("The captured account mail has no blank line after its headers")

    lines = headers.splitlines()
    if f"To: {email}" not in lines:
        raise AssertionError(f"The captured account mail's recipient is not {email}")

    if f"Subject: RotS account {purpose} code" not in lines:
        raise AssertionError(f"The captured account mail's subject is not the {purpose} code subject")

    label = purpose.capitalize()
    codes = re.findall(rf"^{label} code: ([0-9]{{6}})$", body, re.MULTILINE)
    if len(codes) != 1:
        raise AssertionError(f"Expected one six-digit code but found {len(codes)} in the captured account mail")
    path.unlink()
    return codes[0]


def start_registration(connection: GameSession, email: str, password: str) -> str:
    """Register email and stop at the verification prompt, failing if delivery failed."""
    connection.send_line(email)
    connection.expect([CREATE_ACCOUNT_QUESTION])
    connection.send_line("y")
    connection.expect([NEW_ACCOUNT_PASSWORD_PROMPT])
    connection.send_line(password)
    connection.expect([RETYPE_ACCOUNT_PASSWORD_PROMPT])
    connection.send_line(password)
    reply = connection.expect([VERIFICATION_CODE_PROMPT, LOGIN_EMAIL_PROMPT])
    assert VERIFICATION_CODE_PROMPT in reply, reply
    return reply


def register_account(connection: GameSession, email: str, password: str) -> str:
    """Register email, cancel verification and leave the account at the email prompt."""
    reply = start_registration(connection, email, password)
    connection.send_line(VERIFICATION_CANCEL)
    connection.expect([LOGIN_EMAIL_PROMPT])
    return reply


def verify_account(implementor: GameSession, email: str) -> None:
    """Mark the account's email verified with `account verify`, asserting the reply says so."""
    reply = implementor.command(f"account verify {email}")
    assert ACCOUNT_VERIFIED_REPLY in reply.text, reply.text


def open_account_menu(connection: GameSession, email: str, password: str) -> str:
    """Sign in at the email prompt and return the password's reply, up to the account menu.

    SessionTimeout passes through when the password is refused or the account is unverified.
    """
    connection.send_line(email)
    connection.expect([LOGIN_PASSWORD_PROMPT])
    connection.send_line(password)
    return connection.expect([ACCOUNT_MENU_PROMPT])


def choose_character(connection: GameSession, name: str) -> str:
    """Pick the character called name from the account menu, asserting its character menu appears.

    Return what is read from the choice up to that menu's prompt.
    """
    connection.send_line(ACCOUNT_MENU_PLAY)
    connection.expect([CHARACTER_CHOICE_PROMPT])
    connection.send_line(name)
    reply = connection.expect([CHARACTER_MENU_PROMPT, CHARACTER_CHOICE_PROMPT, ACCOUNT_MENU_PROMPT])
    assert CHARACTER_MENU_PROMPT in reply, reply
    return reply


def enter_from_character_menu(connection: GameSession) -> str:
    """Enter the game from the character menu, asserting the game lets the character in.

    Return what is read up to the prompt after the arrival. The session does not count as logged
    in, so the server fixture does not quit it.
    """
    connection.send_line(CHARACTER_MENU_ENTER)
    arrival = connection.expect([ENTER_GAME_REPLY, CHARACTER_MENU_PROMPT, ACCOUNT_MENU_PROMPT])
    assert ENTER_GAME_REPLY in arrival, arrival
    if not ends_with_prompt(arrival):
        arrival += connection.wait_for_prompt(after=ENTER_GAME_REPLY).text
    return arrival


def new_name_answer(connection: GameSession, name: str) -> str:
    """Send name at the new character name prompt and return the reply up to the next prompt."""
    connection.send_line(name)
    outcomes = [NEW_CHARACTER_NAME_PROMPT, ROLEPLAY_QUESTION_END, ACCOUNT_MENU_PROMPT, LOGIN_EMAIL_PROMPT]
    return connection.expect(outcomes)
