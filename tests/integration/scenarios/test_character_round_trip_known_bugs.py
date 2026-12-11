"""Strict xfails of the correct behaviour for bugs a character's round trip finds.

The round-trip tests leave each of these fields alone, so they stay green and guard every other
field; each bug is pinned once, here. Each pin passes, and so fails the run, once fixed.
"""

from __future__ import annotations

import pytest

from rots_harness import world
from rots_harness.characters import IMPLEMENTOR
from rots_harness.immortal_commands import give_new_object, goto
from rots_harness.world_resets import MobReset
from test_character_round_trip import (
    ROOM_WARBAND_INN,
    ROOM_WARBAND_INN_NAME,
    TRAVELLER,
    TRAVELLER_KEYWORD,
    checked_command,
    read_saved_character,
    rent,
)

# Marks every pin as a scenario of the character_round_trip group.
pytestmark = [pytest.mark.scenario, pytest.mark.character_round_trip]

# The human language's skill number, as the character file stores the spoken language (LANG_HUMAN,
# structs.h).
LANG_HUMAN = 122
# What `set language` answers as the traveller picks the human language (do_language, act_othe.cpp).
HUMAN_LANGUAGE_CHOSEN_REPLY = "You will now use human language."
# The end of the `set` display's line naming the language spoken (do_toggle, act_info.cpp).
SPEAKING_HUMAN_END = "speaking human language."


@pytest.mark.xfail(
    strict=True,
    raises=AssertionError,
    reason="a chosen spoken language should survive a login; recalc_skills resets it to the race's",
)
@pytest.mark.schedule("affect-hours")
@pytest.mark.characters(IMPLEMENTOR, TRAVELLER)
@pytest.mark.world_resets(MobReset(world.MOB_INNKEEPER, ROOM_WARBAND_INN))
def test_a_chosen_language_comes_back_after_a_rent_and_return(server) -> None:
    """Bug: a player's chosen spoken language is the one it speaks after a rent and return.

    The orc traveller picks the human language and rents with a cap; the save holds the language.
    After the login it should still speak it, but store_to_char's recalc_skills (spec_pro.cpp) sets
    the race's language.
    """
    implementor = server.login(IMPLEMENTOR.name)
    traveller = server.login(TRAVELLER.name)
    goto(implementor, ROOM_WARBAND_INN, ROOM_WARBAND_INN_NAME, exact=False)
    checked_command(traveller, "set language human language", HUMAN_LANGUAGE_CHOSEN_REPLY)
    # The innkeeper refuses to rent to a character carrying nothing (gen_receptionist, objsave.cpp).
    give_new_object(implementor, world.OBJECT_LEATHER_CAP, "cap", TRAVELLER_KEYWORD, shown_recipient=TRAVELLER.name)

    rent(traveller)
    saved = read_saved_character(server.lib_dir, TRAVELLER.name)
    assert saved.character["identity"]["language"] == LANG_HUMAN, saved.character["identity"]

    traveller = server.login(TRAVELLER.name)
    shown = traveller.command("set")
    assert SPEAKING_HUMAN_END in shown.text, shown.text
