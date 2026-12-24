"""Legacy character linking through the account menu.

Pins how linking an unlinked legacy character from the account menu handles the original
players/, plrobjs/, and exploits/ files, reboots, and a second link attempt, and how
`rotstool legacy restore --unlink` brings those files back once the character has played.
"""

from __future__ import annotations

import os
import struct
from pathlib import Path
from typing import TYPE_CHECKING

import pytest

if TYPE_CHECKING:
    from conftest import HarnessServer

from rots_harness.accounts import account_connection
from rots_harness.characters import HARNESS_EMAIL, HARNESS_PASSWORD, IMPLEMENTOR
from rots_harness.game_log import log_lines_holding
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
# Display name of the seeded unlinked legacy character.
LEGACY_CHAR_NAME = "Testlegacy"
# Lowercased file key used in player, object, exploit, and account filenames.
LEGACY_CHAR_KEY = LEGACY_CHAR_NAME.lower()
# Storage bucket directory containing the seeded legacy character's files.
LEGACY_CHAR_BUCKET = "P-T"
# Plaintext password obfuscated into the seeded legacy player file.
LEGACY_CHAR_PASSWORD = "LegPw1"
# Player idnum recorded in both the versioned filename and player file body.
LEGACY_CHAR_IDNUM = 91001
# Character level recorded in the versioned filename, player file, and exploit record.
# Level 20 avoids build_player_index()'s randomized auto-delete for old level < 20 saves (src/db.cpp:1162).
LEGACY_CHAR_LEVEL = 20
# Human race constant written to the legacy filename and player file.
LEGACY_CHAR_RACE = 1
# Last logon Unix timestamp embedded in the versioned filename and player file.
LEGACY_CHAR_LAST_LOGON = 1700000500
# Fixed mtime assigned to seeded legacy files so timestamp preservation can be asserted.
SEEDED_MTIME = 1700001234
# Legacy SAVE_VERSION constant matching src/db.h.
SAVE_VERSION = 1
# Fixed legacy password field width matching src/structs.h.
MAX_PWD_LENGTH = 10
# Crash save rentcode constant matching src/structs.h.
RENT_CRASH = 1
# Deprecated item number marker matching src/structs.h.
DEPRECATED_ID_VALUE = -255
# End-of-objects sentinel item number matching src/structs.h.
SENTINEL_ITEM_ID_VALUE = -17
# Exploit record type for gaining a level, matching src/structs.h.
EXPLOIT_LEVEL = 1
# Seconds rotstool may take to restore one character; generous for an emulated container.
RESTORE_TIMEOUT_SECONDS = 120.0


def _encrypt_legacy_password(password: str) -> bytes:
    """Apply RotS encrypt_line() obfuscation to MAX_PWD_LENGTH bytes (src/utility.cpp)."""
    raw = bytearray(MAX_PWD_LENGTH)
    encoded = password.encode("ascii")[:MAX_PWD_LENGTH]
    raw[: len(encoded)] = encoded
    for index in range(MAX_PWD_LENGTH):
        if raw[index] > 127:
            raw[index] -= 128
    out = bytearray(MAX_PWD_LENGTH)
    for index in range(MAX_PWD_LENGTH - 1):
        out[index] = (((raw[index] * 16) + (raw[index + 1] // 8)) & 127) + 32
    out[MAX_PWD_LENGTH - 1] = (((raw[MAX_PWD_LENGTH - 1] * 16) + (raw[0] // 8)) & 127) + 32
    return bytes(out)


def _legacy_object_bytes() -> bytes:
    """Build a minimal valid 32-bit legacy .obj file with no items, aliases, or followers."""
    # struct rent_info: 5 ints, 3 shorts (+2 pad), 5 ints = 48 bytes.
    rent_header = struct.pack("<5i3h2x5i", LEGACY_CHAR_LAST_LOGON, RENT_CRASH, 0, 500, 0, 0, 0, 0, 0, 0, 0, 0, 0)
    # struct obj_file_elem sentinel (item_number = SENTINEL_ITEM_ID_VALUE).
    sentinel_obj = struct.pack(
        "<h5hiiiiB3xiB3xih2xii",
        DEPRECATED_ID_VALUE,
        0,
        0,
        0,
        0,
        0,
        0,
        0,
        0,
        0,
        0,
        0,
        0,
        0,
        0,
        0,
        SENTINEL_ITEM_ID_VALUE,
    )
    board_points = struct.pack("<22h", *([0] * 22))
    alias_terminator = b"\x00" * 20
    return rent_header + sentinel_obj + board_points + alias_terminator


def _legacy_exploit_bytes() -> bytes:
    """Build one 80-byte legacy exploit_record (EXPLOIT_LEVEL, src/exploits_json.cpp)."""
    return struct.pack(
        "<i30sh30s2xiii",
        EXPLOIT_LEVEL,
        b"Mon Jan  1 00:00:00 2024",
        0,
        b"level",
        10,
        0,
        LEGACY_CHAR_LEVEL,
    )


def _seed_legacy_character(lib_dir: Path) -> tuple[dict[str, Path], dict[str, bytes]]:
    """Write an unlinked legacy player, object, and exploit file into lib_dir."""
    player_path = (
        lib_dir
        / "players"
        / LEGACY_CHAR_BUCKET
        / f"{LEGACY_CHAR_KEY}.{LEGACY_CHAR_LEVEL}.{LEGACY_CHAR_RACE}.{LEGACY_CHAR_IDNUM}.{LEGACY_CHAR_LAST_LOGON}.0"
    )
    object_path = lib_dir / "plrobjs" / LEGACY_CHAR_BUCKET / f"{LEGACY_CHAR_KEY}.obj"
    exploits_path = lib_dir / "exploits" / LEGACY_CHAR_BUCKET / f"{LEGACY_CHAR_KEY}.exploits"
    for path in (player_path, object_path, exploits_path):
        path.parent.mkdir(parents=True, exist_ok=True)

    encrypted_pwd = _encrypt_legacy_password(LEGACY_CHAR_PASSWORD)
    player_header = (
        f"#player\n"
        f"version     {SAVE_VERSION}\n"
        f"name        {LEGACY_CHAR_KEY}\n"
        f"sex         1\n"
        f"prof        0\n"
        f"race        {LEGACY_CHAR_RACE}\n"
        f"bodytype    1\n"
        f"level       {LEGACY_CHAR_LEVEL}\n"
        f"language    1\n"
        f"birth       1700000000\n"
        f"played      3600\n"
        f"weight      180\n"
        f"height      70\n"
        f"title       the Legacy Tester\n"
        f"hometown    1\n"
        f"description \nA legacy character fixture.~\n"
        f"last_logon  {LEGACY_CHAR_LAST_LOGON}\n"
        f"password    "
    ).encode("ascii")
    player_footer = (
        f"\n"
        f"host        test-host.example\n"
        f"idnum       {LEGACY_CHAR_IDNUM}\n"
        f"load_room   1101\n"
        f"gold        500\n"
        f"exp         1000\n"
        f"end\n"
    ).encode("ascii")
    player_bytes = player_header + encrypted_pwd + player_footer

    object_bytes = _legacy_object_bytes()
    exploits_bytes = _legacy_exploit_bytes()

    paths = {"player": player_path, "object": object_path, "exploits": exploits_path}
    contents = {"player": player_bytes, "object": object_bytes, "exploits": exploits_bytes}
    for kind, path in paths.items():
        path.write_bytes(contents[kind])
        os.utime(path, (SEEDED_MTIME, SEEDED_MTIME))
    return paths, contents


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
    paths, _ = _seed_legacy_character(server.lib_dir)
    server.restart()

    with account_connection(server.handle, server.run_dir, "legacylink") as connection:
        _login_to_account_menu(connection)
        reply = _attempt_link_legacy_character(connection, LEGACY_CHAR_NAME, LEGACY_CHAR_PASSWORD)
        assert f"Successfully added {LEGACY_CHAR_NAME} to your account." in reply, reply

        second_reply = _attempt_link_legacy_character(connection, LEGACY_CHAR_NAME, LEGACY_CHAR_PASSWORD)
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
    paths, contents = _seed_legacy_character(server.lib_dir)
    server.restart()

    with account_connection(server.handle, server.run_dir, "legacylinkarch") as connection:
        _login_to_account_menu(connection)
        reply = _attempt_link_legacy_character(connection, LEGACY_CHAR_NAME, LEGACY_CHAR_PASSWORD)
        assert f"Successfully added {LEGACY_CHAR_NAME} to your account." in reply, reply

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
    assert f"-{LEGACY_CHAR_IDNUM}" in bundle.name, bundle.name
    expected_archived = {
        "player": bundle / "players" / paths["player"].name,
        "object": bundle / "plrobjs" / paths["object"].name,
        "exploits": bundle / "exploits" / paths["exploits"].name,
    }
    for kind, archived_path in expected_archived.items():
        assert archived_path.is_file(), f"missing archived {kind}: {archived_path}"
        assert archived_path.read_bytes() == contents[kind], f"archived {kind} bytes differ"
        assert int(archived_path.stat().st_mtime) == SEEDED_MTIME, f"archived {kind} mtime changed"

    # game.log must record the conversion before restart rotates it, without private data.
    lines = log_lines_holding(server.run_dir / "game.log", LEGACY_CHAR_KEY)
    migration_lines = [line for line in lines if "migrated legacy character" in line.lower()]
    assert migration_lines, lines
    for line in migration_lines:
        assert HARNESS_EMAIL not in line, line
        assert HARNESS_PASSWORD not in line, line
        assert LEGACY_CHAR_PASSWORD not in line, line
        assert "test-host.example" not in line, line

    # Server restart must succeed without duplicate player index exit.
    server.restart()

    # Second link attempt must be refused.
    with account_connection(server.handle, server.run_dir, "legacylinkagain") as connection:
        _login_to_account_menu(connection)
        second_reply = _attempt_link_legacy_character(connection, LEGACY_CHAR_NAME, LEGACY_CHAR_PASSWORD)
        assert (
            LEGACY_NOT_FOUND_REPLY in second_reply or LEGACY_WRONG_PASSWORD_REPLY in second_reply
        ), second_reply


@pytest.mark.characters(IMPLEMENTOR)
def test_restore_unlink_replaces_a_converted_character_that_has_played(server: HarnessServer) -> None:
    """Pins restoring a converted character whose quit left a live plrobjs file.

    The leftover file moves into the replaced-account backup with the account copy, the archived
    originals come back byte for byte, and the server boots and can link the character again.
    """
    paths, contents = _seed_legacy_character(server.lib_dir)
    server.restart()
    with account_connection(server.handle, server.run_dir, "legacyrestorelink") as connection:
        _login_to_account_menu(connection)
        reply = _attempt_link_legacy_character(connection, LEGACY_CHAR_NAME, LEGACY_CHAR_PASSWORD)
        assert f"Successfully added {LEGACY_CHAR_NAME} to your account." in reply, reply

    player = GameSession(server.handle, LEGACY_CHAR_NAME, HARNESS_EMAIL, HARNESS_PASSWORD, server.run_dir)
    try:
        player.login()
        player.quit()
    finally:
        player.close()

    assert paths["object"].is_file(), "quitting should have saved a live plrobjs file"
    played_object_bytes = paths["object"].read_bytes()

    # rotstool works on a stopped server's lib; restart() below boots the next server.
    server.launcher.stop(server.handle)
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
        reply = _attempt_link_legacy_character(connection, LEGACY_CHAR_NAME, LEGACY_CHAR_PASSWORD)
        assert f"Successfully added {LEGACY_CHAR_NAME} to your account." in reply, reply
