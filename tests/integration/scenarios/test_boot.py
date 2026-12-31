"""Boot and login: a harness lib boots, rotstool's characters log in, the server stops cleanly."""

from __future__ import annotations

from typing import TYPE_CHECKING

import pytest

from rots_harness import world
from rots_harness.characters import IMPLEMENTOR, custom_mage
from rots_harness.game_log import wait_for_log_count

if TYPE_CHECKING:
    from conftest import HarnessServer

pytestmark = [pytest.mark.scenario, pytest.mark.boot, pytest.mark.real_login]

# A mage with a custom profession split, waiting in the arena for the implementor to find.
MAGE = custom_mage(level=30, load_room=world.ROOM_ARENA_CENTRE)

# A partial block fails the scanner's file-size check.
CORRUPT_MAIL = "SYSERR: Error booting mail system -- Mail file corrupt!"
# The scanner announces disabled delivery before boot reports the failure.
DISABLED_MAIL = "SYSERR: Mail disabled!"
# Wait past the store loaders so both launchers have captured the complete sequence.
READING_BANS = "Reading banned site and invalid-name list."


@pytest.mark.characters(IMPLEMENTOR)
def test_an_implementor_logs_in_to_immortal_start(server) -> None:
    implementor = server.login(IMPLEMENTOR.name)
    looked = implementor.command("look")
    assert looked.room_name() == world.ROOM_IMMORTAL_START_NAME, looked.text


@pytest.mark.characters(IMPLEMENTOR, MAGE)
def test_a_custom_mage_logs_in_to_its_load_room_beside_the_implementor(server) -> None:
    implementor = server.login(IMPLEMENTOR.name)
    mage = server.login(MAGE.name)
    looked = mage.command("look")
    assert looked.room_name() == world.ROOM_ARENA_CENTRE_NAME, looked.text

    where = implementor.command(f"where {MAGE.name.lower()}")
    where_row = f"[ {world.ROOM_ARENA_CENTRE}] {world.ROOM_ARENA_CENTRE_NAME}"
    assert MAGE.name in where.text and where_row in where.text, where.text


def _check_boot_without_crimes(server: HarnessServer) -> str:
    """Return the boot log after checking that the retired crime file stays absent."""
    log = wait_for_log_count(server.handle.log_path, READING_BANS, 1)
    assert "Loading crime list." not in log
    assert "Crime file does not exist, creating it." not in log
    assert not (server.lib_dir / "misc" / "crimelist").exists()
    return log


@pytest.mark.characters(IMPLEMENTOR)
@pytest.mark.expect_syserr(CORRUPT_MAIL, DISABLED_MAIL)
def test_a_partial_mail_block_reports_failure_and_boot_continues(server: HarnessServer) -> None:
    """Legacy pin: a partial block survives boot and the server reports mail disabled.

    Mark this strict xfail if boot starts repairing the file or rejecting the startup.
    No mail commands run against the damaged queue.
    """
    _check_boot_without_crimes(server)
    mailbox = server.lib_dir / "misc" / "plrmail"
    assert mailbox.read_bytes() == b""
    mailbox.write_bytes(b"tail")
    server.restart()

    milestones = (
        "Generating player index.",
        "Loading pkill list.",
        "Loading fight messages.",
        "Booting mail system.",
        CORRUPT_MAIL,
        DISABLED_MAIL,
        "Mail boot failed -- Mail system disabled",
        "Loading boards and mail.",
        READING_BANS,
    )
    log = _check_boot_without_crimes(server)
    positions = [log.find(message) for message in milestones]
    assert all(position >= 0 for position in positions), list(zip(milestones, positions))
    assert positions == sorted(positions), list(zip(milestones, positions))
    assert mailbox.read_bytes() == b"tail"
    implementor = server.login(IMPLEMENTOR.name)
    looked = implementor.command("look")
    assert looked.room_name() == world.ROOM_IMMORTAL_START_NAME, looked.text
