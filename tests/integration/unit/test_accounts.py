"""Unit tests for rots_harness.accounts, against a fake server connection."""

from __future__ import annotations

from pathlib import Path

import pytest

from rots_harness import session
from rots_harness.accounts import (
    ACCOUNT_MENU_NEW_CHARACTER,
    ACCOUNT_SHOW_CHARACTERS_START,
    ACCOUNT_VERIFIED_REPLY,
    CREATE_ACCOUNT_QUESTION,
    GOODBYE_REPLY,
    INVALID_CREDENTIALS_REPLY,
    INVALID_RESET_CODE_REPLY,
    NAME_ALREADY_LINKED_REPLY,
    NEW_ACCOUNT_PASSWORD_PROMPT,
    NEW_CHARACTER_NAME_PROMPT,
    NEW_PASSWORD_PROMPT,
    PASSWORD_UPDATED_LINES,
    RESET_CODE_PROMPT,
    RESET_MENU_LINES,
    RETYPE_ACCOUNT_PASSWORD_PROMPT,
    RETYPE_PASSWORD_PROMPT,
    ROLEPLAY_QUESTION_END,
    ROLEPLAY_QUESTION_FORMAT,
    SHORT_PASSWORD_REPLY,
    UNREADABLE_ROW_PART,
    VERIFICATION_CODE_PROMPT,
    account_connection,
    account_show_characters,
    choose_character,
    closes_within,
    enter_from_character_menu,
    new_name_answer,
    open_account_menu,
    playing_connection,
    register_account,
    take_mailed_code,
    verify_account,
)
from rots_harness.characters import HARNESS_EMAIL, HARNESS_PASSWORD, Character
from rots_harness.launcher import ServerHandle
from unit.fakes import FakeSocket, RecordingSession

# The game's sources.
SOURCE_DIR = Path(__file__).resolve().parents[3] / "src"
# Each account text and the source file that prints it.
ACCOUNT_TEXT_SOURCES = [
    (NEW_CHARACTER_NAME_PROMPT, "interpre.cpp"),
    (INVALID_CREDENTIALS_REPLY, "interpre.cpp"),
    (SHORT_PASSWORD_REPLY, "account_domain/identity_rules.cpp"),
    (ACCOUNT_SHOW_CHARACTERS_START, "account_management_presentation.cpp"),
    (UNREADABLE_ROW_PART, "account_management_presentation.cpp"),
    (CREATE_ACCOUNT_QUESTION, "interpre.cpp"),
    (NEW_ACCOUNT_PASSWORD_PROMPT, "interpre.cpp"),
    (RETYPE_ACCOUNT_PASSWORD_PROMPT, "interpre.cpp"),
    (VERIFICATION_CODE_PROMPT, "interpre.cpp"),
    (ACCOUNT_VERIFIED_REPLY, "act_wiz.cpp"),
    (GOODBYE_REPLY, "interpre.cpp"),
    (RESET_CODE_PROMPT, "interpre.cpp"),
    (INVALID_RESET_CODE_REPLY, "interpre.cpp"),
    (NEW_PASSWORD_PROMPT, "interpre.cpp"),
    (RETYPE_PASSWORD_PROMPT, "interpre.cpp"),
    (NAME_ALREADY_LINKED_REPLY, "interpre.cpp"),
    (ROLEPLAY_QUESTION_END, "interpre.cpp"),
    *[(line, "interpre.cpp") for line in (*RESET_MENU_LINES, *PASSWORD_UPDATED_LINES)],
]
# A kept transcript's `account show harness@example.com`, abridged, ended as the game ends lines.
ACCOUNT_SHOW_REPLY = "\n\r".join(
    [
        "Account: harness@example.com",
        "  Characters (2): testimm, testalpha",
        "  Created: Sun Nov 22",
        "S:Surging> ",
    ]
)

# The address the registration tests register.
NEW_EMAIL = "new@example.com"
# NEW_EMAIL's password.
NEW_ACCOUNT_PASSWORD = "Newpass1x"
# What the game answers to each line of a registration before its last reply, in order.
REGISTRATION_PROMPTS = [
    f"No account exists for that email address.\n\r{CREATE_ACCOUNT_QUESTION} ",
    f"Create account.\n\r{NEW_ACCOUNT_PASSWORD_PROMPT} ",
    f"{RETYPE_ACCOUNT_PASSWORD_PROMPT} ",
]
# The lines a registration sends.
REGISTRATION_LINES = [NEW_EMAIL, "y", NEW_ACCOUNT_PASSWORD, NEW_ACCOUNT_PASSWORD]

# What the fake server sends on connect: the email prompt.
GREETING = b"Log in with your account email address at the prompt.\r\n\r\nAccount email: "
# What the fake server answers to each line of a login, in order.
LOGIN_REPLIES = {
    HARNESS_EMAIL: [b"Account password: "],
    HARNESS_PASSWORD: [b"\r\nAccount: harness@example.com\r\n2) Play a linked character\r\n\r\nChoice: "],
    "2": [b"\r\n1) [ 20 Hum] Testalpha\r\n\r\nCharacter number or name: "],
    "Testalpha": [b"\r\n0) Back to Account Menu.\r\n1) Enter the game.\r\n\r\n   Make your choice: "],
    "1": [b"\r\nHere we go...\r\n\r\nArena Centre    Exits are: N E S W\r\n\r\nS:Powered>"],
}
# The character the playing connection logs in.
ALPHA = Character(name="Testalpha", race="human", sex="male", level=20, load_room=1101, class_name="warrior")


def connect_to(monkeypatch: pytest.MonkeyPatch, fake_socket: FakeSocket) -> None:
    """Make every new GameSession connect to fake_socket."""
    monkeypatch.setattr(session.socket, "create_connection", lambda _address, timeout: fake_socket)


def handle_in(tmp_path: Path) -> ServerHandle:
    """Return a handle for a server that is never contacted, with its log in tmp_path."""
    return ServerHandle("127.0.0.1", 1, tmp_path / "game.log", None)  # type: ignore[arg-type]


def test_account_connection_waits_for_the_email_prompt_and_closes_after_the_block(
    monkeypatch: pytest.MonkeyPatch, tmp_path: Path
) -> None:
    fake_socket = FakeSocket({}, GREETING)
    connect_to(monkeypatch, fake_socket)
    handle = handle_in(tmp_path)
    with account_connection(handle, tmp_path, "menu") as connection:
        assert not fake_socket.closed
        assert fake_socket.sent_lines == []
        assert connection.character_name == "menu"
    assert fake_socket.closed
    assert (tmp_path / "menu.txt").read_text(encoding="utf-8").endswith("Account email: ")


def test_account_connection_closes_when_the_block_fails(monkeypatch: pytest.MonkeyPatch, tmp_path: Path) -> None:
    fake_socket = FakeSocket({}, GREETING)
    connect_to(monkeypatch, fake_socket)
    handle = handle_in(tmp_path)
    with pytest.raises(RuntimeError):
        with account_connection(handle, tmp_path, "menu"):
            raise RuntimeError("the block failed")
    assert fake_socket.closed


def test_playing_connection_logs_the_character_in_and_closes_without_quitting(
    monkeypatch: pytest.MonkeyPatch, tmp_path: Path
) -> None:
    fake_socket = FakeSocket(LOGIN_REPLIES, GREETING)
    connect_to(monkeypatch, fake_socket)
    handle = handle_in(tmp_path)
    with playing_connection(handle, tmp_path, ALPHA):
        assert fake_socket.sent_lines == [HARNESS_EMAIL, HARNESS_PASSWORD, "2", "Testalpha", "1"]
    assert fake_socket.closed
    assert "quit" not in fake_socket.sent_lines


def test_closes_within_is_true_once_the_server_closes(monkeypatch: pytest.MonkeyPatch, tmp_path: Path) -> None:
    fake_socket = FakeSocket({}, GREETING, closed_by_server=True)
    connect_to(monkeypatch, fake_socket)
    handle = handle_in(tmp_path)
    with account_connection(handle, tmp_path, "menu") as connection:
        assert closes_within(connection, 1.0)


def test_closes_within_is_false_while_the_connection_stays_open(
    monkeypatch: pytest.MonkeyPatch, tmp_path: Path
) -> None:
    fake_socket = FakeSocket({}, GREETING)
    connect_to(monkeypatch, fake_socket)
    handle = handle_in(tmp_path)
    with account_connection(handle, tmp_path, "menu") as connection:
        assert not closes_within(connection, 0.05)


def test_the_new_character_choice_is_the_menus_fourth() -> None:
    assert ACCOUNT_MENU_NEW_CHARACTER == "4"


@pytest.mark.parametrize("text, file_name", ACCOUNT_TEXT_SOURCES)
def test_each_account_text_is_printed_by_the_game(text: str, file_name: str) -> None:
    source_path = SOURCE_DIR / file_name
    source = source_path.read_text(encoding="latin-1")
    assert text in source, f"no {text!r} in {source_path}"


def test_account_show_characters_sends_account_show_and_returns_the_stripped_character_line() -> None:
    implementor = RecordingSession(command_replies={f"account show {HARNESS_EMAIL}": ACCOUNT_SHOW_REPLY})
    assert account_show_characters(implementor) == "Characters (2): testimm, testalpha"
    assert implementor.commands == [f"account show {HARNESS_EMAIL}"]


def test_account_show_characters_fails_without_exactly_one_character_line() -> None:
    implementor = RecordingSession(command_replies={f"account show {HARNESS_EMAIL}": "No such account.\n\r"})
    with pytest.raises(AssertionError):
        account_show_characters(implementor)


def sent_lines(connection: RecordingSession) -> list[str]:
    """Return each line sent through send_line, in order."""
    return [call[1] for call in connection.calls if call[0] == "send_line"]


def test_mailed_codes_are_specific_to_one_run_recipient_and_purpose(tmp_path: Path) -> None:
    message = f"To: {NEW_EMAIL}\nSubject: RotS account verification code\n\nVerification code: 012345\n"
    for address, reset, mismatch in [(NEW_EMAIL, True, "subject"), ("other@example.com", False, "recipient")]:
        (tmp_path / "account-mail.txt").write_text(message, encoding="utf-8")
        with pytest.raises(AssertionError, match=mismatch):
            take_mailed_code(tmp_path, address, reset=reset)
        assert (tmp_path / "account-mail.txt").read_text(encoding="utf-8") == message
    without_code = message.replace("012345", "none")
    (tmp_path / "account-mail.txt").write_text(without_code, encoding="utf-8")
    with pytest.raises(AssertionError, match="found 0"):
        take_mailed_code(tmp_path, NEW_EMAIL)
    assert (tmp_path / "account-mail.txt").exists()
    (tmp_path / "account-mail.txt").write_text(message, encoding="utf-8")
    assert take_mailed_code(tmp_path, NEW_EMAIL) == "012345"
    with pytest.raises(FileNotFoundError):
        take_mailed_code(tmp_path, NEW_EMAIL)


@pytest.mark.parametrize(
    "message",
    [
        f"To: {NEW_EMAIL}\nSubject: RotS account verification code\nVerification code: 012345\n",
        "To: other@example.com\nVerification code: 012345\n\nVerification code: 012345\n",
        f"To: {NEW_EMAIL}\nSubject: RotS account verification code: 012345\n\nVerification code: 012345\n",
        "To: 012345@example.com\nSubject: RotS account verification code\n\nVerification code: 012345\n",
    ],
    ids=["no blank line", "code among the headers", "code in the subject", "code in the recipient"],
)
def test_a_malformed_mail_is_kept_and_its_code_is_not_printed(tmp_path: Path, message: str) -> None:
    capture = tmp_path / "account-mail.txt"
    capture.write_text(message, encoding="utf-8")
    with pytest.raises(AssertionError) as failure:
        take_mailed_code(tmp_path, NEW_EMAIL)
    assert "012345" not in str(failure.value)
    assert capture.read_text(encoding="utf-8") == message


def test_register_account_fails_when_the_server_cannot_mail_the_code() -> None:
    refused = "sendmail reported a delivery failure with exit code 127.\n\rAccount email: "
    connection = RecordingSession([*REGISTRATION_PROMPTS, refused])
    with pytest.raises(AssertionError):
        register_account(connection, NEW_EMAIL, NEW_ACCOUNT_PASSWORD)
    assert sent_lines(connection) == REGISTRATION_LINES


def test_register_account_cancels_the_code_a_server_mailed() -> None:
    mailed = f"Account created.\n\r{VERIFICATION_CODE_PROMPT} "
    connection = RecordingSession([*REGISTRATION_PROMPTS, mailed, "Account email: "])
    assert register_account(connection, NEW_EMAIL, NEW_ACCOUNT_PASSWORD) == mailed
    assert sent_lines(connection) == [*REGISTRATION_LINES, "cancel"]


def test_verify_account_sends_account_verify_and_fails_without_its_reply() -> None:
    command = f"account verify {NEW_EMAIL}"
    implementor = RecordingSession(command_replies={command: f"{ACCOUNT_VERIFIED_REPLY}\n\r"})
    verify_account(implementor, NEW_EMAIL)
    assert implementor.commands == [command]
    with pytest.raises(AssertionError):
        verify_account(RecordingSession(), NEW_EMAIL)


def test_open_account_menu_signs_in_and_returns_the_menu() -> None:
    menu = "Account: new@example.com\n\rChoice: "
    connection = RecordingSession(["Account password: ", menu])
    assert open_account_menu(connection, NEW_EMAIL, NEW_ACCOUNT_PASSWORD) == menu
    assert sent_lines(connection) == [NEW_EMAIL, NEW_ACCOUNT_PASSWORD]


def test_choose_character_plays_by_name_and_returns_the_character_menu() -> None:
    menu = "0) Back to Account Menu.\n\r   Make your choice: "
    connection = RecordingSession(["Character number or name: ", menu])
    assert choose_character(connection, "Thorin") == menu
    assert sent_lines(connection) == ["2", "Thorin"]


def test_choose_character_fails_with_the_refusal_when_the_account_menu_returns() -> None:
    refusal = "You are already connected as Balin.\n\rChoice: "
    connection = RecordingSession(["Character number or name: ", refusal])
    with pytest.raises(AssertionError, match="already connected as Balin"):
        choose_character(connection, "Thorin")


def test_enter_from_character_menu_reads_on_when_the_room_comes_after_the_greeting() -> None:
    connection = RecordingSession(["Here we go...\n\r", "A Hall\n\r\n\r>"])
    assert enter_from_character_menu(connection) == "Here we go...\n\rA Hall\n\r\n\r>"
    assert sent_lines(connection) == ["1"]


def test_enter_from_character_menu_reads_no_further_once_the_prompt_has_come() -> None:
    arrival = "Here we go...\n\rA Hall\n\r\n\r>"
    connection = RecordingSession([arrival])
    assert enter_from_character_menu(connection) == arrival


def test_enter_from_character_menu_fails_with_the_refusal_when_a_menu_returns() -> None:
    connection = RecordingSession(["It has not entered the game.\n\r   Make your choice: "])
    with pytest.raises(AssertionError, match="has not entered the game"):
        enter_from_character_menu(connection)


def test_new_name_answer_sends_the_name_and_returns_the_reply() -> None:
    question = f"\n\r{ROLEPLAY_QUESTION_FORMAT.format('Thorin')} "
    connection = RecordingSession([question])
    assert new_name_answer(connection, "Thorin") == question
    assert sent_lines(connection) == ["Thorin"]


def test_the_name_question_format_ends_as_the_prompt_the_answer_waits_for() -> None:
    assert ROLEPLAY_QUESTION_FORMAT.endswith(ROLEPLAY_QUESTION_END)
