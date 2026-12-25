"""Exercise offline fixtures through the real account menu and command interpreter."""

from __future__ import annotations

from typing import TYPE_CHECKING

import pytest

from rots_harness import world
from rots_harness.characters import Character, IMPLEMENTOR, StoredValues, immortal
from rots_harness.game_text import UNRECOGNIZED_COMMAND_REPLY
from rots_harness.replies import reply_to
from rots_harness.stat_reading import LEVEL_PATTERN, STRENGTH_PATTERN, read_stat
from rots_harness.text_lines import first_number

if TYPE_CHECKING:
    from conftest import HarnessServer

# Real login exercises the saved account, password and roster before each command.
pytestmark = [pytest.mark.scenario, pytest.mark.boot, pytest.mark.real_login]

# Command 224 in interpre.cpp starts at LEVEL_GRGOD.
CATALOG_LEVEL = 97
# The lowest immortal allowed to export objects.
BUILDER = immortal("Cataloger", CATALOG_LEVEL)
# An immortal exactly one level below the command threshold.
JUNIOR = immortal("Observer", CATALOG_LEVEL - 1)
# The usage displayed by do_obj2html for an empty selection.
CATALOG_USAGE = "Usage: obj2html [ <types> ] [ <subtypes> ] | all"

# A nondefault strength makes ignoring the fixture's stored values visible after login.
MAGE_VALUES = StoredValues(str=23)
# Fixture with a skill order different from the game's table order.
MAGE = Character(
    name="Zelora",
    race="human",
    sex="female",
    class_name="wizard",
    level=10,
    load_room=world.ROOM_ARENA_CENTRE,
    stored=MAGE_VALUES,
    skills=(("travelling", 7), ("magic_missile", 5), ("stealth", 2)),
)


@pytest.mark.characters(JUNIOR, BUILDER)
def test_only_the_higher_of_two_adjacent_immortal_levels_can_request_the_catalogue(server: HarnessServer) -> None:
    """An empty selection checks access without trying to publish a page."""
    outcomes = [UNRECOGNIZED_COMMAND_REPLY, CATALOG_USAGE]
    junior = server.login(JUNIOR.name)
    refused = reply_to(junior, "obj2html", outcomes)
    assert UNRECOGNIZED_COMMAND_REPLY in refused and CATALOG_USAGE not in refused, refused
    junior.quit()

    builder = server.login(BUILDER.name)
    allowed = reply_to(builder, "obj2html", outcomes)
    assert CATALOG_USAGE in allowed and UNRECOGNIZED_COMMAND_REPLY not in allowed, allowed


@pytest.mark.characters(IMPLEMENTOR, MAGE)
def test_a_written_character_keeps_its_level_and_base_strength_after_quit_and_restart(server: HarnessServer) -> None:
    """Compare the game reader with the requested fields before and after a game save."""
    for visit in ("initial login", "reload"):
        if visit == "reload":
            server.restart()
        implementor = server.login(IMPLEMENTOR.name)
        mage = server.login(MAGE.name)
        if visit == "initial login":
            looked = mage.command("look")
            assert looked.room_name() == world.ROOM_ARENA_CENTRE_NAME, looked.text

        target_name = MAGE.name.lower()
        stat = read_stat(implementor, f"player {target_name}")
        assert first_number(LEVEL_PATTERN, stat) == MAGE.level, (visit, stat)
        strength = STRENGTH_PATTERN.search(stat)
        assert strength is not None, (visit, stat)
        assert int(strength.group(2)) == MAGE.stored.str, (visit, stat)
        mage.quit()
        implementor.quit()
