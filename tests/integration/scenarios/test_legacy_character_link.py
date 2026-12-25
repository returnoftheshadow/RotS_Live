"""Legacy character linking through the account menu.

Pins how linking an unlinked legacy character from the account menu handles the original
players/, plrobjs/, and exploits/ files, reboots, and a second link attempt, and how
`rotstool legacy restore --unlink` brings those files back once the character has played.
"""

from __future__ import annotations

from typing import TYPE_CHECKING

import pytest

if TYPE_CHECKING:
    from conftest import HarnessServer

from rots_harness import world
from rots_harness.accounts import account_connection
from rots_harness.characters import HARNESS_EMAIL, HARNESS_PASSWORD, IMPLEMENTOR
from rots_harness.game_log import log_lines_holding
from rots_harness.legacy_files import (
    EXPLOIT_LEVEL,
    LEGACY_FILE_MTIME,
    LegacyCharacter,
    LegacyExploit,
    write_legacy_character,
)
from rots_harness.libbuilder import ROTSTOOL_RELATIVE
from rots_harness.saved_files import CHARACTER_FILE_KINDS, HARNESS_ACCOUNT_FOLDER, stored_account
from rots_harness.session import ACCOUNT_MENU_PROMPT, LOGIN_PASSWORD_PROMPT, GameSession

# Scenario group markers matching the account-store real-login suite.
pytestmark = [
    pytest.mark.scenario,
    pytest.mark.account_menu,
    pytest.mark.account_menu_store,
    pytest.mark.real_login,
]

# Account menu choice for linking an existing legacy character (CON_ACCTMENU, interpre.cpp).
ACCOUNT_MENU_LINK = "3"
# Prompt asking for the legacy character name (CON_ACCTLINKNAME, interpre.cpp).
LEGACY_NAME_PROMPT = "Legacy character name:"
# Prompt asking for the legacy character password (CON_ACCTLEGPWD, interpre.cpp).
LEGACY_PASSWORD_PROMPT = "Legacy character password:"
# Message returned when the legacy character cannot be found (CON_ACCTLINKNAME, interpre.cpp).
LEGACY_NOT_FOUND_REPLY = "That legacy character could not be found."
# Message returned when the legacy password does not match (CON_ACCTLEGPWD, interpre.cpp).
LEGACY_WRONG_PASSWORD_REPLY = "Incorrect legacy character password."
# The unlinked old character the tests write. Its level keeps a boot from ever deleting it.
LEGACY_CHARACTER = LegacyCharacter(
    name="Testlegacy",
    password="LegPw1",
    idnum=91001,
    level=20,
    load_room=world.ROOM_IMMORTAL_START,
    gold=500,
    experience=1000,
    title="the Legacy Tester",
    description="A legacy character fixture.",
    exploits=(LegacyExploit(EXPLOIT_LEVEL, "Mon Jan  1 00:00:00 2024", detail=20),),
)
# The lower-case name in the character's player, object, exploit and account file names.
LEGACY_CHAR_KEY = LEGACY_CHARACTER.name.lower()
# The letter folder holding the character's files.
LEGACY_CHAR_BUCKET = "P-T"
# Seconds rotstool may take to restore one character; generous for an emulated container.
RESTORE_TIMEOUT_SECONDS = 120.0


def _login_to_account_menu(connection: GameSession) -> str:
    """Log into the harness account and return the account menu text."""
    connection.send_line(HARNESS_EMAIL)
    connection.expect([LOGIN_PASSWORD_PROMPT])
    connection.send_line(HARNESS_PASSWORD)
    return connection.expect([ACCOUNT_MENU_PROMPT])


def _attempt_link_legacy_character(connection: GameSession, name: str, password: str) -> str:
    """Run account-menu option 3 for name/password and return the reply up to the menu prompt."""
    connection.send_line(ACCOUNT_MENU_LINK)
    connection.expect([LEGACY_NAME_PROMPT])
    connection.send_line(name)
    reply = connection.expect([LEGACY_PASSWORD_PROMPT, ACCOUNT_MENU_PROMPT])
    if LEGACY_PASSWORD_PROMPT in reply:
        connection.send_line(password)
        reply += connection.expect([ACCOUNT_MENU_PROMPT])
    return reply


@pytest.mark.xfail(
    strict=True,
    raises=AssertionError,
    reason="conversion archives legacy originals instead of deleting them",
)
@pytest.mark.characters(IMPLEMENTOR)
def test_legacy_pin_linking_legacy_character_deletes_originals_and_refuses_second_link(
    server: HarnessServer,
) -> None:
    """Legacy pin: linking a legacy character deletes original files and refuses a second link."""
    paths, _ = write_legacy_character(server.lib_dir, LEGACY_CHARACTER)
    server.restart()

    with account_connection(server.handle, server.run_dir, "legacylink") as connection:
        _login_to_account_menu(connection)
        reply = _attempt_link_legacy_character(connection, LEGACY_CHARACTER.name, LEGACY_CHARACTER.password)
        assert f"Successfully added {LEGACY_CHARACTER.name} to your account." in reply, reply

        second_reply = _attempt_link_legacy_character(connection, LEGACY_CHARACTER.name, LEGACY_CHARACTER.password)
        assert (
            LEGACY_NOT_FOUND_REPLY in second_reply or LEGACY_WRONG_PASSWORD_REPLY in second_reply
        ), second_reply

    account = stored_account(server.lib_dir)
    assert LEGACY_CHAR_KEY in account["characters"], account["characters"]
    for kind, path in paths.items():
        assert not path.exists(), f"expected legacy {kind} file to be deleted: {path}"
    assert not (server.lib_dir / "legacy_archive").exists()


@pytest.mark.characters(IMPLEMENTOR)
def test_linking_legacy_character_archives_originals_boots_cleanly_and_refuses_second_link(
    server: HarnessServer,
) -> None:
    """New-behavior pin: linking a legacy character archives originals and boots cleanly.

    Verifies archived bytes and timestamps match the originals, account JSON files exist,
    restarting boots without a duplicate-index exit, a second link is refused, and game.log
    records the conversion without email or password.
    """
    paths, contents = write_legacy_character(server.lib_dir, LEGACY_CHARACTER)
    server.restart()

    with account_connection(server.handle, server.run_dir, "legacylinkarch") as connection:
        _login_to_account_menu(connection)
        reply = _attempt_link_legacy_character(connection, LEGACY_CHARACTER.name, LEGACY_CHARACTER.password)
        assert f"Successfully added {LEGACY_CHARACTER.name} to your account." in reply, reply

    # Legacy working directories must no longer contain the converted character's originals.
    for kind, path in paths.items():
        assert not path.exists(), f"expected legacy {kind} file to leave working directory: {path}"

    # Account-native JSON files and link entry must be committed without leftovers.
    account = stored_account(server.lib_dir)
    assert LEGACY_CHAR_KEY in account["characters"], account["characters"]
    linked_names = [link["character_name"] for link in account["character_links"]]
    assert LEGACY_CHAR_KEY in linked_names, linked_names
    account_folder = server.lib_dir / HARNESS_ACCOUNT_FOLDER
    for kind in CHARACTER_FILE_KINDS:
        assert (account_folder / f"{LEGACY_CHAR_KEY}.{kind}.json").is_file()
    leftovers = [
        entry.name
        for entry in account_folder.iterdir()
        if entry.name.startswith(LEGACY_CHAR_KEY)
        and (entry.name.endswith(".migration.json") or entry.name.endswith(".tmp"))
    ]
    assert not leftovers, leftovers

    # Exactly one write-once archive bundle holds byte-identical originals with preserved mtime.
    char_archive_dir = server.lib_dir / "legacy_archive" / LEGACY_CHAR_BUCKET / LEGACY_CHAR_KEY
    assert char_archive_dir.is_dir(), f"missing archive directory: {char_archive_dir}"
    bundle_dirs = [entry for entry in char_archive_dir.iterdir() if entry.is_dir()]
    bundles = sorted(bundle_dirs)
    assert len(bundles) == 1, bundles
    bundle = bundles[0]
    assert f"-{LEGACY_CHARACTER.idnum}" in bundle.name, bundle.name
    expected_archived = {
        "player": bundle / "players" / paths["player"].name,
        "object": bundle / "plrobjs" / paths["object"].name,
        "exploits": bundle / "exploits" / paths["exploits"].name,
    }
    for kind, archived_path in expected_archived.items():
        assert archived_path.is_file(), f"missing archived {kind}: {archived_path}"
        assert archived_path.read_bytes() == contents[kind], f"archived {kind} bytes differ"
        assert int(archived_path.stat().st_mtime) == LEGACY_FILE_MTIME, f"archived {kind} mtime changed"

    # game.log must record the conversion before restart rotates it, without private data.
    lines = log_lines_holding(server.run_dir / "game.log", LEGACY_CHAR_KEY)
    migration_lines = [line for line in lines if "migrated legacy character" in line.lower()]
    assert migration_lines, lines
    for line in migration_lines:
        assert HARNESS_EMAIL not in line, line
        assert HARNESS_PASSWORD not in line, line
        assert LEGACY_CHARACTER.password not in line, line
        assert "test-host.example" not in line, line

    # Server restart must succeed without duplicate player index exit.
    server.restart()

    # Second link attempt must be refused.
    with account_connection(server.handle, server.run_dir, "legacylinkagain") as connection:
        _login_to_account_menu(connection)
        second_reply = _attempt_link_legacy_character(connection, LEGACY_CHARACTER.name, LEGACY_CHARACTER.password)
        assert (
            LEGACY_NOT_FOUND_REPLY in second_reply or LEGACY_WRONG_PASSWORD_REPLY in second_reply
        ), second_reply


@pytest.mark.characters(IMPLEMENTOR)
def test_restore_unlink_replaces_a_converted_character_that_has_played(server: HarnessServer) -> None:
    """Pins restoring a converted character whose quit left a live plrobjs file.

    The leftover file moves into the replaced-account backup with the account copy, the archived
    originals come back byte for byte, and the server boots and can link the character again.
    """
    paths, contents = write_legacy_character(server.lib_dir, LEGACY_CHARACTER)
    server.restart()
    with account_connection(server.handle, server.run_dir, "legacyrestorelink") as connection:
        _login_to_account_menu(connection)
        reply = _attempt_link_legacy_character(connection, LEGACY_CHARACTER.name, LEGACY_CHARACTER.password)
        assert f"Successfully added {LEGACY_CHARACTER.name} to your account." in reply, reply

    player = GameSession(server.handle, LEGACY_CHARACTER.name, HARNESS_EMAIL, HARNESS_PASSWORD, server.run_dir)
    try:
        player.login()
        player.quit()
    finally:
        player.close()

    assert paths["object"].is_file(), "quitting should have saved a live plrobjs file"
    played_object_bytes = paths["object"].read_bytes()

    # rotstool works on a stopped server's lib; restart() below boots the next server.
    server.stop()
    arguments = ["legacy", "restore", "--lib", server.lib_dir.name, "--unlink", LEGACY_CHAR_KEY]
    result = server.launcher.run_to_completion(
        ROTSTOOL_RELATIVE, arguments, server.lib_dir.parent, RESTORE_TIMEOUT_SECONDS
    )
    assert result.exit_status == 0, result.output

    for kind, path in paths.items():
        assert path.read_bytes() == contents[kind], f"restored {kind} bytes differ"
    char_archive_dir = server.lib_dir / "legacy_archive" / LEGACY_CHAR_BUCKET / LEGACY_CHAR_KEY
    backup_matches = char_archive_dir.glob("replaced-account-*")
    backups = list(backup_matches)
    assert len(backups) == 1, backups
    assert (backups[0] / paths["object"].name).read_bytes() == played_object_bytes
    assert (backups[0] / f"{LEGACY_CHAR_KEY}.character.json").is_file()
    assert LEGACY_CHAR_KEY not in stored_account(server.lib_dir)["characters"]

    server.restart()
    with account_connection(server.handle, server.run_dir, "legacyrestorerelink") as connection:
        _login_to_account_menu(connection)
        reply = _attempt_link_legacy_character(connection, LEGACY_CHARACTER.name, LEGACY_CHARACTER.password)
        assert f"Successfully added {LEGACY_CHARACTER.name} to your account." in reply, reply
