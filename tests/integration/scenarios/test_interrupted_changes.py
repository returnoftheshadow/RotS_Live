"""What is left when the server stops in the middle of changing a character's files.

A boot must get past files left by a link, a rename or a delete that was cut off, with the
character playable. Quitting changes the files last of all, so a player who cannot be saved stays in
the game with everything it has.
"""

from __future__ import annotations

import os
from typing import TYPE_CHECKING

import pytest

if TYPE_CHECKING:
    from conftest import HarnessServer

from rots_harness import world
from rots_harness.accounts import account_connection
from rots_harness.characters import HARNESS_EMAIL, HARNESS_PASSWORD, IMPLEMENTOR, Character
from rots_harness.game_log import log_lines_holding
from rots_harness.immortal_commands import give_new_object
from rots_harness.legacy_files import LegacyCharacter, letter_folder, write_legacy_character
from rots_harness.replies import reply_to
from rots_harness.saved_files import CHARACTER_FILE_KINDS, account_file, stored_account
from rots_harness.session import ACCOUNT_MENU_PROMPT, LOGIN_PASSWORD_PROMPT, GameSession

pytestmark = [pytest.mark.scenario, pytest.mark.account_menu, pytest.mark.account_menu_interrupted]

# The level-20 human warrior whose files the tests leave as a stopped server would, and who quits.
MORTAL = Character(
    name="Testkeeper", race="human", sex="male", level=20, load_room=world.ROOM_IMMORTAL_START, class_name="warrior"
)
MORTAL_KEY = MORTAL.name.lower()
# The name the cut-off rename was giving it.
NEW_NAME = "testnewname"
# The file that names a rename in progress (account_interrupted_changes.cpp).
RENAME_RECORD = "character-rename.pending"
# Added to each file of a character being deleted (DELETE_PENDING_SUFFIX,
# account_interrupted_changes.h).
DELETE_PENDING_SUFFIX = ".delete-pending"
# How a boot's report about MORTAL starts in game.log (account_errors.cpp).
BOOT_REPORT = f"ACCTERR boot acct=harness char={MORTAL_KEY}:"

# An old character no account has. Its level keeps a boot from ever deleting it.
OLD_CHARACTER = LegacyCharacter(
    name="Testleftover",
    password="LegPw1",
    idnum=91002,
    level=20,
    load_room=world.ROOM_IMMORTAL_START,
    gold=500,
    experience=1000,
    title="the Leftover",
    description="An old character.",
)

# What a player who cannot be saved reads (do_quit, act_othe.cpp).
NOT_SAVED_REPLY = "You could not be saved, so you are still in the game."
# How the farewell of a mortal who quits starts (do_quit).
FAREWELL = "As you quit"
# The bag the player holds, as an inventory shows it.
BAG = world.OBJECT_LEATHER_BAG_SHORT_DESCRIPTION
# The word an inventory and a room both show it by.
BAG_WORD = "bag"


def _link_old_character(server: HarnessServer) -> None:
    """Link OLD_CHARACTER to the harness account through the account menu."""
    with account_connection(server.handle, server.run_dir, "leftoverlink") as connection:
        connection.send_line(HARNESS_EMAIL)
        connection.expect([LOGIN_PASSWORD_PROMPT])
        connection.send_line(HARNESS_PASSWORD)
        connection.expect([ACCOUNT_MENU_PROMPT])
        connection.send_line("3")
        connection.expect(["Legacy character name:"])
        connection.send_line(OLD_CHARACTER.name)
        connection.expect(["Legacy character password:"])
        connection.send_line(OLD_CHARACTER.password)
        reply = connection.expect([ACCOUNT_MENU_PROMPT])
        assert f"Successfully added {OLD_CHARACTER.name} to your account." in reply, reply


@pytest.mark.characters(IMPLEMENTOR)
@pytest.mark.real_login
def test_a_link_cut_off_before_the_old_files_moved_does_not_stop_the_boot(server: HarnessServer) -> None:
    """Pins that the account's copy is used and the old player file is left for staff.

    The link saves the account first and moves the old files after, so a server stopped in between
    leaves both copies.
    """
    old_paths, old_contents = write_legacy_character(server.lib_dir, OLD_CHARACTER)
    server.restart()
    _link_old_character(server)
    server.stop()
    for kind, path in old_paths.items():
        path.write_bytes(old_contents[kind])

    server.restart()

    player = GameSession(server.handle, OLD_CHARACTER.name, HARNESS_EMAIL, HARNESS_PASSWORD, server.run_dir)
    try:
        player.login()
        player.quit()
    finally:
        player.close()
    reports = log_lines_holding(server.run_dir / "game.log", "is a second copy of this character.")
    assert len(reports) == 1, reports
    player_file = old_paths["player"]
    assert player_file.name in reports[0], reports[0]
    assert player_file.read_bytes() == old_contents["player"]


@pytest.mark.characters(MORTAL)
def test_a_character_whose_rename_was_cut_off_keeps_its_name_and_plays(server: HarnessServer) -> None:
    """Pins that a boot puts the files back under the name the account lists."""
    server.stop()
    folder = account_file(server.lib_dir, MORTAL.name, "character").parent
    (folder / RENAME_RECORD).write_text(f"{MORTAL_KEY}\n{NEW_NAME}\n", encoding="utf-8")
    for kind in CHARACTER_FILE_KINDS:
        (folder / f"{MORTAL_KEY}.{kind}.json").rename(folder / f"{NEW_NAME}.{kind}.json")

    server.restart()

    server.login(MORTAL.name)
    reports = log_lines_holding(server.run_dir / "game.log", BOOT_REPORT)
    assert len(reports) == 1, reports
    assert f"The server stopped while renaming {MORTAL_KEY} to {NEW_NAME}." in reports[0], reports[0]
    left_over = [name for name in os.listdir(folder) if NEW_NAME in name or name == RENAME_RECORD]
    assert not left_over, left_over


@pytest.mark.characters(MORTAL)
def test_a_character_whose_deletion_was_cut_off_plays(server: HarnessServer) -> None:
    """Pins that a boot brings back a character its account still lists."""
    server.stop()
    folder = account_file(server.lib_dir, MORTAL.name, "character").parent
    for kind in CHARACTER_FILE_KINDS:
        path = folder / f"{MORTAL_KEY}.{kind}.json"
        path.rename(path.with_name(path.name + DELETE_PENDING_SUFFIX))
    assert MORTAL_KEY in stored_account(server.lib_dir)["characters"]

    server.restart()

    server.login(MORTAL.name)
    reports = log_lines_holding(server.run_dir / "game.log", BOOT_REPORT)
    assert len(reports) == 1, reports
    assert f"The server stopped while deleting {MORTAL_KEY}." in reports[0], reports[0]
    left_over = [name for name in os.listdir(folder) if name.endswith(DELETE_PENDING_SUFFIX)]
    assert not left_over, left_over


@pytest.mark.characters(IMPLEMENTOR, MORTAL)
def test_a_refused_delete_or_rename_leaves_the_player_as_it_was(server: HarnessServer) -> None:
    """Pins that an old player file refuses both before anything about the player changes.

    Without its account's entry the old file would be a character of its own. The player is online
    and holds an item, which a delete that failed halfway would drop.
    """
    implementor = server.login(IMPLEMENTOR.name)
    mortal = server.login(MORTAL.name)
    give_new_object(implementor, world.OBJECT_LEATHER_BAG, BAG_WORD, MORTAL_KEY)
    mortal.expect([BAG])
    old_file = server.lib_dir / "players" / letter_folder(MORTAL.name) / f"{MORTAL_KEY}.20.1.91003.1700000500.0"
    old_file.write_bytes(b"old")

    deletion = reply_to(implementor, f"delete {MORTAL_KEY} rots", ["could not be deleted"])
    rename = reply_to(implementor, f"wizset player {MORTAL_KEY} name {NEW_NAME}", ["That rename was refused"])

    assert old_file.name in rename, rename
    assert "nothing was changed" in rename, rename
    assert not log_lines_holding(server.run_dir / "game.log", "namechanged"), deletion
    inventory = reply_to(mortal, "inventory", ["You are carrying"])
    assert BAG in inventory, inventory
    old_file.unlink()


@pytest.mark.expect_syserr("could not be saved, so was not let out of the game")
@pytest.mark.characters(IMPLEMENTOR, MORTAL)
@pytest.mark.schedule("affect-hours")
def test_a_player_who_cannot_be_saved_stays_in_the_game_with_its_items(server: HarnessServer) -> None:
    """Pins that a quit saves first, so that no item is both on the ground and in the save.

    A folder in the place of the save's temporary file makes the write fail as a full disk does.
    Once it is gone the player quits, and the item is on the ground and not in the save.
    """
    implementor = server.login(IMPLEMENTOR.name)
    mortal = server.login(MORTAL.name)
    give_new_object(implementor, world.OBJECT_LEATHER_BAG, BAG_WORD, MORTAL_KEY)
    mortal.expect([BAG])
    in_the_way = account_file(server.lib_dir, MORTAL.name, "character")
    in_the_way = in_the_way.with_name(in_the_way.name + ".tmp")
    in_the_way.mkdir()

    refusal = reply_to(mortal, "quit", [NOT_SAVED_REPLY, FAREWELL])

    assert FAREWELL not in refusal, refusal
    inventory = reply_to(mortal, "inventory", ["You are carrying"])
    in_the_way.rmdir()
    assert BAG in inventory, inventory
    room = reply_to(implementor, "look", [world.ROOM_IMMORTAL_START_NAME])
    assert BAG_WORD not in room, room

    mortal.quit()

    saved_objects = account_file(server.lib_dir, MORTAL.name, "objects").read_text(encoding="utf-8")
    assert str(world.OBJECT_LEATHER_BAG) not in saved_objects, saved_objects
    room = reply_to(implementor, "look", [world.ROOM_IMMORTAL_START_NAME])
    assert BAG_WORD in room, room
