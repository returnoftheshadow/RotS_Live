"""Site bans and player kills: the files the server reads at boot and writes as it runs."""

from __future__ import annotations

import struct
import time
from typing import TYPE_CHECKING

import pytest

from rots_harness import world
from rots_harness.characters import IMPLEMENTOR, Character
from rots_harness.saved_files import saved_player_id
from rots_harness.text_lines import stripped_lines

if TYPE_CHECKING:
    from conftest import HarnessServer

pytestmark = [pytest.mark.scenario, pytest.mark.staff_files]

# The ban list under the lib (BAN_FILE, src/db.h).
BAN_FILE = "misc/badsites"
# A site no test connects from. .example is reserved, so it can never be a real host.
BANNED_SITE = "mordor.example"
# What `ban` with no argument shows when there are no bans (do_ban, ban.cpp).
NO_BANS_REPLY = "No sites are banned."

# The kill records under the lib (PKILL_FILE, src/db.h).
KILL_FILE = "misc/pklist"
# One record as the 32-bit server writes it (PKILL, pkill.h): time, killer, victim, their levels,
# two bytes of padding, and the points each gained or lost.
KILL_RECORD = struct.Struct("<iiiBBxxii")
# The points the seeded kill is worth. Fame is shown in hundredths of them.
KILL_POINTS = 700
# What `fame war` shows for a side's fame (do_fame, act_info.cpp).
FREE_PEOPLES_FAME_FORMAT = "Total fame for the free peoples of Middle-earth: {}"

# The killer, from the free peoples. Equal levels keep a record for 30 days (pkill.cpp).
SLAYER = Character(
    name="Testslayer",
    race="human",
    sex="female",
    level=20,
    load_room=world.ROOM_ARENA_CENTRE,
    class_name="warrior",
)
# The one the slayer killed, from the other side.
SLAIN = Character(
    name="Testslain",
    race="uruk-hai",
    sex="male",
    level=20,
    load_room=world.ROOM_ARENA_EAST,
    class_name="warrior",
)


@pytest.mark.schedule("affect-hours")
@pytest.mark.characters(IMPLEMENTOR)
def test_a_ban_and_its_removal_each_outlast_a_restart(server: HarnessServer) -> None:
    """Pins that a ban is on disk once it is made, is read at boot, and is gone once lifted.

    Nothing draws.
    """
    implementor = server.login(IMPLEMENTOR.name)
    banned = implementor.command(f"ban all {BANNED_SITE}").text
    assert "Site banned." in stripped_lines(banned), banned
    written = (server.lib_dir / BAN_FILE).read_text(encoding="latin-1")
    assert written.startswith(f"all {BANNED_SITE} "), written

    server.restart()

    returned = server.login(IMPLEMENTOR.name)
    listed = returned.command("ban").text
    row = next((line.split() for line in stripped_lines(listed) if line.startswith(BANNED_SITE)), [])
    assert row[:2] == [BANNED_SITE, "all"] and row[-1] == IMPLEMENTOR.name, listed
    lifted = returned.command(f"unban {BANNED_SITE}").text
    assert "Site unbanned." in stripped_lines(lifted), lifted
    assert (server.lib_dir / BAN_FILE).read_text(encoding="latin-1") == ""

    server.restart()

    final = server.login(IMPLEMENTOR.name).command("ban").text
    assert NO_BANS_REPLY in stripped_lines(final), final


@pytest.mark.schedule("affect-hours")
@pytest.mark.characters(SLAYER, SLAIN)
def test_the_boot_reads_the_kill_records_and_keeps_the_ones_still_fresh(server: HarnessServer) -> None:
    """Pins that the boot rebuilds fame from the kill records and rewrites the file without old ones.

    The stopped server's file is given one kill from an hour ago and one from a year ago. The next
    boot counts both and writes back only the first; the boot after that counts only the first.
    Nothing draws.
    """
    server.stop()
    slayer_id = saved_player_id(server.lib_dir, SLAYER.name)
    slain_id = saved_player_id(server.lib_dir, SLAIN.name)
    now = int(time.time())
    levels = (SLAYER.level, SLAIN.level)
    points = (KILL_POINTS, -KILL_POINTS)
    recent = KILL_RECORD.pack(now - 60 * 60, slayer_id, slain_id, *levels, *points)
    year_old = KILL_RECORD.pack(now - 365 * 24 * 60 * 60, slayer_id, slain_id, *levels, *points)
    kill_file = server.lib_dir / KILL_FILE
    kill_file.write_bytes(year_old + recent)

    server.restart()
    assert kill_file.read_bytes() == recent
    both = server.login(SLAYER.name).command("fame war").text
    assert FREE_PEOPLES_FAME_FORMAT.format(14) in stripped_lines(both), both

    server.restart()
    fame = server.login(SLAYER.name).command("fame war").text
    assert FREE_PEOPLES_FAME_FORMAT.format(7) in stripped_lines(fame), fame
    assert kill_file.read_bytes() == recent
