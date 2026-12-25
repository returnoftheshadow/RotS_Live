"""Registering an account at the email prompt, and signing in to it before and after it is verified."""

from __future__ import annotations

import re

import pytest

from rots_harness.accounts import (
    ACCOUNT_MENU_LOG_OUT,
    ATTEMPTS_ALLOWED,
    CLOSE_TIMEOUT_SECONDS,
    CREATE_ACCOUNT_QUESTION,
    GOODBYE_REPLY,
    INVALID_CREDENTIALS_REPLY,
    INVALID_RESET_CODE_REPLY,
    NEW_ACCOUNT_PASSWORD_PROMPT,
    NEW_PASSWORD_PROMPT,
    PASSWORD_UPDATED_LINES,
    RESET_CODE_PROMPT,
    RESET_MENU_LINES,
    RESET_MENU_RESET,
    RETYPE_ACCOUNT_PASSWORD_PROMPT,
    RETYPE_PASSWORD_PROMPT,
    SHORT_PASSWORD_REPLY,
    VERIFICATION_CODE_PROMPT,
    WRONG_PASSWORD,
    account_connection,
    closes_within,
    open_account_menu,
    register_account,
    start_registration,
    take_mailed_code,
    verify_account,
)
from rots_harness.characters import HARNESS_EMAIL, IMPLEMENTOR
from rots_harness.launcher import LOGIN_EMAIL_PROMPT, MAIL_CAPTURE
from rots_harness.saved_files import record_of_account
from rots_harness.session import (
    ACCOUNT_MENU_PLAY,
    ACCOUNT_MENU_PROMPT,
    CHARACTER_CHOICE_PROMPT,
    LOGIN_PASSWORD_PROMPT,
    GameSession,
)
from rots_harness.text_lines import stripped_lines

pytestmark = [pytest.mark.scenario, pytest.mark.account_registration, pytest.mark.real_login]

# An address no account has until a test registers it.
NEW_EMAIL = "newcomer@example.com"
# NEW_EMAIL as a player may type it; the game stores addresses in lower case.
NEW_EMAIL_AS_TYPED = "NewComer@Example.com"
# NEW_EMAIL's password; it passes is_valid_password (account_management_identity.cpp).
FIRST_PASSWORD = "Firstpass1"
# The password a reset gives NEW_EMAIL.
RESET_PASSWORD = "Resetpass2"
# Each password is_valid_password refuses, with the reason it prints.
WEAK_PASSWORDS = (
    ("Short1x", SHORT_PASSWORD_REPLY),
    ("nocapital1", "Passwords must include at least one uppercase letter."),
    ("NOSMALL123", "Passwords must include at least one lowercase letter."),
    ("NoNumberHere", "Passwords must include at least one number."),
)
# What an empty password prints (CON_ACCTNEWPWD in nanny, interpre.cpp).
ILLEGAL_PASSWORD_REPLY = "Illegal password."
# What a retyped new account password that differs prints (CON_ACCTNEWPWDCNF in nanny).
NEW_PASSWORD_MISMATCH_REPLY = "Passwords don't match... start over."
# What an address without an account prints before CREATE_ACCOUNT_QUESTION (CON_NME in nanny).
NO_ACCOUNT_REPLY = "No account exists for that email address."
# What an answer that is neither yes nor no prints (CON_ACCTNEWCNF in nanny).
YES_OR_NO_PROMPT = "Please type yes or no:"
# What a malformed address prints (describe, account_domain/identity_rules.cpp).
MALFORMED_EMAIL_REPLY = "Email addresses must contain text before and after '@'."
# What a registration prints when the server could mail the code (CON_ACCTNEWPWDCNF in nanny).
ACCOUNT_CREATED_REPLY = "Account created."
# Verification replies from CON_ACCTVERIFY and confirm_email_verification_code.
VERIFIED_REPLY = "Email address verified."
# The first four wrong answers prompt the player to try again.
INVALID_VERIFICATION_REPLY = "That verification code is invalid."
# The last wrong answer closes the connection.
EXHAUSTED_REPLY = "Too many invalid verification attempts... disconnecting."
# What registering an address another connection has registered meanwhile prints
# (create_account_for_email, account_management_identity.cpp).
EMAIL_TAKEN_REPLY = "An account already exists for that email address."
# What signing in to an unverified account prints within a minute of its last code
# (start_email_verification, account_management_identity.cpp).
RESEND_WAIT_PATTERN = re.compile(r"Please wait (\d+) seconds before requesting another verification code\.")
# The longest such wait (CODE_RESEND_COOLDOWN_SECONDS, account_domain/mailed_code.h).
LONGEST_RESEND_WAIT_SECONDS = 60
# How long a code is valid (CODE_LIFETIME_SECONDS, account_domain/mailed_code.h).
CODE_VALID_SECONDS = 15 * 60
# The account menu's line for an account without characters (show_account_menu, interpre.cpp).
NO_CHARACTERS_LINE = "Linked characters: 0"
# What playing a character prints on such an account (CON_ACCTMENU in nanny).
NONE_TO_PLAY_REPLY = "No linked characters are available to play."


def registration_answer(connection: GameSession, line: str) -> str:
    """Send line during a registration and return the reply up to the next prompt."""
    connection.send_line(line)
    prompts = [
        CREATE_ACCOUNT_QUESTION,
        YES_OR_NO_PROMPT,
        NEW_ACCOUNT_PASSWORD_PROMPT,
        RETYPE_ACCOUNT_PASSWORD_PROMPT,
        VERIFICATION_CODE_PROMPT,
        LOGIN_EMAIL_PROMPT,
        LOGIN_PASSWORD_PROMPT,
        ACCOUNT_MENU_PROMPT,
    ]
    return connection.expect(prompts)


def reply_lines(reply: str) -> list[str]:
    """Return the non-blank lines of reply, stripped.

    Drops the NUL that the sequence turning the client's echo back on ends in (echo_on, comm.cpp).
    """
    return stripped_lines(reply.replace("\0", ""))


@pytest.mark.characters(IMPLEMENTOR)
def test_registering_refuses_each_weak_password_and_a_mismatch_then_saves_an_unverified_account(server) -> None:
    """Legacy pin: the registration dialogue's refusals, and the record a registration saves.

    Each refusal says why and asks for the password again. The saved account is unverified, has a
    pending code and no character. The address then asks for its password instead of offering to
    create it.
    """
    with account_connection(server.handle, server.run_dir, "registers") as connection:
        offered = registration_answer(connection, NEW_EMAIL_AS_TYPED)
        assert NO_ACCOUNT_REPLY in offered and CREATE_ACCOUNT_QUESTION in offered, offered
        unclear = registration_answer(connection, "maybe")
        assert YES_OR_NO_PROMPT in unclear, unclear
        accepted = registration_answer(connection, "y")
        assert NEW_ACCOUNT_PASSWORD_PROMPT in accepted, accepted
        for weak_password, reason in (("", ILLEGAL_PASSWORD_REPLY), *WEAK_PASSWORDS):
            refused = registration_answer(connection, weak_password)
            assert reply_lines(refused) == [reason, NEW_ACCOUNT_PASSWORD_PROMPT], refused
        retype = registration_answer(connection, FIRST_PASSWORD)
        assert RETYPE_ACCOUNT_PASSWORD_PROMPT in retype, retype
        mismatch = registration_answer(connection, WRONG_PASSWORD)
        assert reply_lines(mismatch) == [NEW_PASSWORD_MISMATCH_REPLY, NEW_ACCOUNT_PASSWORD_PROMPT], mismatch
        registration_answer(connection, FIRST_PASSWORD)
        registered = registration_answer(connection, FIRST_PASSWORD)
        assert ACCOUNT_CREATED_REPLY in registered and VERIFICATION_CODE_PROMPT in registered, registered

    record = record_of_account(server.lib_dir, NEW_EMAIL)
    assert record["normalized_email"] == NEW_EMAIL and record["account_name"] == "newcomer", record
    assert record["characters"] == [] and record["character_links"] == [], record
    assert (record["email_verified"], record["email_verified_by"], record["email_verified_at"]) == (False, "", 0)
    assert record["verification_code_hash"].startswith("$6$"), record
    assert record["verification_code_sent_at"] >= record["created_at"] > 0, record
    assert record["verification_code_expires_at"] == record["verification_code_sent_at"] + CODE_VALID_SECONDS, record
    assert record["verification_attempt_count"] == 0 and record["blocked"] is False, record

    with account_connection(server.handle, server.run_dir, "registersagain") as connection:
        known = registration_answer(connection, NEW_EMAIL)
        assert LOGIN_PASSWORD_PROMPT in known and CREATE_ACCOUNT_QUESTION not in known, known


@pytest.mark.characters(IMPLEMENTOR)
def test_a_malformed_address_and_a_declined_registration_return_to_the_email_prompt(server) -> None:
    """Legacy pin: neither a malformed address nor a declined one leaves the email prompt's loop."""
    with account_connection(server.handle, server.run_dir, "declines") as connection:
        malformed = registration_answer(connection, "newcomer")
        assert reply_lines(malformed) == [MALFORMED_EMAIL_REPLY, LOGIN_EMAIL_PROMPT], malformed
        offered = registration_answer(connection, NEW_EMAIL)
        assert CREATE_ACCOUNT_QUESTION in offered, offered
        declined = registration_answer(connection, "n")
        assert reply_lines(declined) == [LOGIN_EMAIL_PROMPT], declined

    email_folders = [path.name for path in (server.lib_dir / "accounts").glob("*/*@*")]
    assert email_folders == [HARNESS_EMAIL], email_folders


@pytest.mark.characters(IMPLEMENTOR)
def test_the_second_of_two_registrations_of_one_address_is_refused(server) -> None:
    """Legacy pin: an address registered while another connection registers it is refused there.

    The refusal comes after the retyped password, returns to the email prompt and leaves the first
    registration's account as it was.
    """
    with (
        account_connection(server.handle, server.run_dir, "slower") as slower,
        account_connection(server.handle, server.run_dir, "faster") as faster,
    ):
        slower_offer = registration_answer(slower, NEW_EMAIL)
        assert CREATE_ACCOUNT_QUESTION in slower_offer, slower_offer
        register_account(faster, NEW_EMAIL, FIRST_PASSWORD)
        first_record = record_of_account(server.lib_dir, NEW_EMAIL)
        registration_answer(slower, "y")
        registration_answer(slower, RESET_PASSWORD)
        refused = registration_answer(slower, RESET_PASSWORD)
        assert reply_lines(refused) == [EMAIL_TAKEN_REPLY, LOGIN_EMAIL_PROMPT], refused
        assert record_of_account(server.lib_dir, NEW_EMAIL) == first_record


@pytest.mark.characters(IMPLEMENTOR)
def test_an_unverified_account_cannot_sign_in_until_an_implementor_verifies_it(server) -> None:
    """Legacy pin: an unverified account's right password is told to wait; a verified one signs in.

    The wait is for another code, and the email prompt returns. Once verified, the account signs in
    to a menu without characters, logs out and signs in again.
    """
    implementor = server.login(IMPLEMENTOR.name)
    with account_connection(server.handle, server.run_dir, "unverified") as connection:
        register_account(connection, NEW_EMAIL, FIRST_PASSWORD)
        registration_answer(connection, NEW_EMAIL)
        waiting = registration_answer(connection, FIRST_PASSWORD)
        wait_lines = reply_lines(waiting)
        wait = RESEND_WAIT_PATTERN.fullmatch(wait_lines[0])
        assert wait is not None and wait_lines[1:] == [LOGIN_EMAIL_PROMPT], waiting
        assert 0 < int(wait.group(1)) <= LONGEST_RESEND_WAIT_SECONDS, waiting

        verify_account(implementor, NEW_EMAIL)
        record = record_of_account(server.lib_dir, NEW_EMAIL)
        assert record["email_verified"] is True and record["email_verified_by"] == IMPLEMENTOR.name, record
        assert record["verification_code_hash"] == "" and record["verification_code_sent_at"] == 0, record

        menu = open_account_menu(connection, NEW_EMAIL, FIRST_PASSWORD)
        assert f"Account: {NEW_EMAIL}" in menu and NO_CHARACTERS_LINE in menu, menu
        connection.send_line(ACCOUNT_MENU_PLAY)
        none_to_play = connection.expect([ACCOUNT_MENU_PROMPT, CHARACTER_CHOICE_PROMPT])
        assert NONE_TO_PLAY_REPLY in none_to_play and ACCOUNT_MENU_PROMPT in none_to_play, none_to_play
        connection.send_line(ACCOUNT_MENU_LOG_OUT)
        connection.expect([GOODBYE_REPLY])
        assert closes_within(connection, CLOSE_TIMEOUT_SECONDS), "the connection stayed open after the log-out"

    with account_connection(server.handle, server.run_dir, "signsinagain") as connection:
        menu = open_account_menu(connection, NEW_EMAIL, FIRST_PASSWORD)
        assert NO_CHARACTERS_LINE in menu, menu


@pytest.mark.characters(IMPLEMENTOR)
def test_resend_during_cooldown_keeps_the_original_code_valid(server) -> None:
    """The first code still verifies the account and opens its menu after a refused resend."""
    with account_connection(server.handle, server.run_dir, "verification") as connection:
        start_registration(connection, NEW_EMAIL, FIRST_PASSWORD)
        code = take_mailed_code(server.run_dir, NEW_EMAIL)
        waiting = registration_answer(connection, "RESEND")
        wait = RESEND_WAIT_PATTERN.search(waiting)
        assert wait and 0 < int(wait.group(1)) <= LONGEST_RESEND_WAIT_SECONDS, waiting
        assert VERIFICATION_CODE_PROMPT in waiting, waiting
        assert not (server.run_dir / MAIL_CAPTURE).exists()
        menu = registration_answer(connection, code)
        assert VERIFIED_REPLY in menu and ACCOUNT_MENU_PROMPT in menu, menu

    record = record_of_account(server.lib_dir, NEW_EMAIL)
    assert record["email_verified"] is True and record["email_verified_by"] == "email-code"
    assert record["verification_code_hash"] == "" and record["verification_code_expires_at"] == 0


@pytest.mark.characters(IMPLEMENTOR)
def test_five_wrong_verification_codes_disconnect_the_unverified_account(server) -> None:
    """Four wrong answers reprompt, then the fifth exhausts the code and closes the connection."""
    with account_connection(server.handle, server.run_dir, "wrongverification") as connection:
        start_registration(connection, NEW_EMAIL, FIRST_PASSWORD)
        code = take_mailed_code(server.run_dir, NEW_EMAIL)
        wrong = "000000" if code != "000000" else "000001"
        for _attempt in range(ATTEMPTS_ALLOWED - 1):
            reply = registration_answer(connection, wrong)
            assert INVALID_VERIFICATION_REPLY in reply and VERIFICATION_CODE_PROMPT in reply, reply
        connection.send_line(wrong)
        last = connection.expect([EXHAUSTED_REPLY, VERIFICATION_CODE_PROMPT])
        assert EXHAUSTED_REPLY in last, last
        assert closes_within(connection, CLOSE_TIMEOUT_SECONDS)

    record = record_of_account(server.lib_dir, NEW_EMAIL)
    assert record["email_verified"] is False and record["verification_code_hash"] == ""
    assert record["verification_attempt_count"] == ATTEMPTS_ALLOWED


@pytest.mark.characters(IMPLEMENTOR)
def test_a_password_reset_verifies_an_account_that_never_entered_its_code(server) -> None:
    """Legacy pin: a completed password reset verifies the address; the new password signs in."""
    with account_connection(server.handle, server.run_dir, "forgetful") as connection:
        register_account(connection, NEW_EMAIL, FIRST_PASSWORD)
        registration_answer(connection, NEW_EMAIL)
        for _attempt in range(ATTEMPTS_ALLOWED):
            connection.send_line(WRONG_PASSWORD)
            refused = connection.expect([LOGIN_PASSWORD_PROMPT, RESET_MENU_LINES[-1]])
            assert INVALID_CREDENTIALS_REPLY in refused, refused
        connection.send_line(RESET_MENU_RESET)
        connection.expect([RESET_CODE_PROMPT])
        code = take_mailed_code(server.run_dir, NEW_EMAIL, reset=True)
        connection.send_line(code)
        code_reply = connection.expect([NEW_PASSWORD_PROMPT, INVALID_RESET_CODE_REPLY])
        assert NEW_PASSWORD_PROMPT in code_reply, code_reply
        connection.send_line(RESET_PASSWORD)
        connection.expect([RETYPE_PASSWORD_PROMPT])
        connection.send_line(RESET_PASSWORD)
        connection.expect([PASSWORD_UPDATED_LINES[-1]])

    record = record_of_account(server.lib_dir, NEW_EMAIL)
    assert record["email_verified"] is True and record["email_verified_by"] == "forgot-password", record
    assert record["verification_code_hash"] == "" and record["verification_code_expires_at"] == 0, record
    assert record["password_reset_code_hash"] == "" and record["password_reset_code_sent_at"] == 0, record
    assert record["failed_login_count"] == 0 and record["failed_login_last_at"] == 0, record
    with account_connection(server.handle, server.run_dir, "remembers") as connection:
        menu = open_account_menu(connection, NEW_EMAIL, RESET_PASSWORD)
        assert NO_CHARACTERS_LINE in menu, menu
