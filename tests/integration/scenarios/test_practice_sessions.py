"""Practice-session counts: the formula a login and a level change apply, and pracreset.

Pracreset comes from the angel and from the immortal command.
"""

from __future__ import annotations

import dataclasses
import re

import pytest

from rots_harness import world
from rots_harness.characters import IMPLEMENTOR, Character, StoredValues
from rots_harness.immortal_commands import wizset
from rots_harness.replies import reply_to, settled_expect
from rots_harness.session import GameSession
from rots_harness.stat_reading import LEARNING_PATTERN, LEVEL_PATTERN, PRACTICE_SESSIONS_PATTERN, read_stat
from rots_harness.text_lines import first_number
from rots_harness.world_resets import MobReset

pytestmark = [pytest.mark.scenario, pytest.mark.practice, pytest.mark.practice_sessions]

# The blink sessions the pupil has spent; three put blink at 84% (recalc_skills, spec_pro.cpp).
BLINK_SESSIONS_SPENT = 3
# A level-30 human mage in the arena centre with those blink sessions spent.
PUPIL = Character(
    name="Testreset",
    race="human",
    sex="female",
    level=30,
    load_room=world.ROOM_ARENA_CENTRE,
    class_name="mage",
    skills=(("blink", BLINK_SESSIONS_SPENT),),
)
# The keyword the implementor names the pupil by.
PUPIL_KEYWORD = PUPIL.name.lower()

# What the traveller (world.MOB_MYSTERIOUS_TRAVELLER), a guildmaster who teaches blink up to 100,
# says before its list; a test that needs it has the world place it in the arena centre.
TRAVELLER_LIST_HEADER = "Hello, Testreset! I can teach you these spells:"

# The learning the pupil is stored with for a known session count: wizset's top, above any
# rolled learning.
LEARNING = 40
# The specialization the pupil has before a reset.
FIRE_SPECIALIZATION_NAME = "fire"
# That specialization's PLRSPEC_FIRE number (structs.h), as stat shows it.
FIRE_SPECIALIZATION = 1
# The pupil stored with LEARNING, so its sessions are known from its first login.
LEARNED_PUPIL = dataclasses.replace(PUPIL, stored=StoredValues(lea=LEARNING))
# Learning that is not a multiple of LEA_PRAC_FACTOR (5), so a level's share has a fraction.
FRACTIONAL_LEARNING = 37
# The pupil stored with FRACTIONAL_LEARNING.
FRACTIONAL_PUPIL = dataclasses.replace(PUPIL, stored=StoredValues(lea=FRACTIONAL_LEARNING))
# The learned pupil, also specialized in fire.
FIRE_PUPIL = dataclasses.replace(PUPIL, stored=StoredValues(lea=LEARNING, specialization=FIRE_SPECIALIZATION_NAME))

# The first line of the plain practice list (do_practice, spec_pro.cpp); it has no full stop.
PLAIN_SESSIONS_PATTERN = re.compile(r"You have (-?\d+) practice sessions left\r?\n")
# A plain practice list row: the name, then how well it is known in parentheses (how_good).
PLAIN_ROW_PATTERN_FORMAT = r"^\r?{}\s+\(([A-Za-z ]+)\)"
# A guildmaster list row: name, knowledge, sessions spent (SPECIAL(guild), spec_pro.cpp).
GUILD_ROW_PATTERN_FORMAT = r"^\r?{}\s+(\d+)%\s+(\d+)\s+Taught to: "
# The guildmaster list's session count.
GUILD_SESSIONS_PATTERN = re.compile(r"You have (\d+) practice sessions left\.")
# The specialization number in `stat player` (do_stat_character, act_wiz.cpp).
SPECIALIZATION_PATTERN = re.compile(r"Spec:\((-?\d+)\)")

# What the pupil reads first on a reset (do_pracreset, spec_pro.cpp); format with the resetter's
# name as act() starts a line with it.
RESET_FORMAT = "{} waves his hand over your brow and you feel yourself a total rookie."
# The last of the two lines the pupil reads on a reset.
RESET_DONE = "Your practices have been reset"
# What the implementor reads on a reset.
RESET_REPORT_REPLY = "You reset his/her learning abilities."
# The angel's tell to anything but pracreset and reroll (SPECIAL(resetter), spec_pro.cpp).
ANGEL_ANSWER = "A shining angel tells you 'You may ask me for a pracreset and rerolls.'"
# The angel's tell to a reroll above level 6.
ONLY_LEVEL_SIX = "A shining angel tells you 'Only level 6 characters may reroll statistics.'"
# What the pupil reads when the tell finds nobody it can see (do_tell, act_comm.cpp).
NOBODY_REPLY = "Nobody by that name."
# The pupil's own tell to the angel, the last line of every answer: SPECIAL(resetter) runs before
# do_tell (act_comm.cpp) and lets it go on.
TOLD_ANGEL_FORMAT = "You tell a shining angel '{}'"
# The immortal command's refusal of a name nobody has (do_pracreset).
NO_SUCH_PERSON_REPLY = "No such person."
# The immortal command's refusal of a mob's name.
CANNOT_LEARN_REPLY = "This person cannot learn anything, don't bother yourself."


def stat_value(pattern: re.Pattern[str], text: str) -> tuple[int, ...]:
    """Return the numbers pattern captures in a `stat player` text."""
    match = pattern.search(text)
    assert match is not None, f"no {pattern.pattern} in:\n{text}"
    groups = match.groups()
    return tuple(int(group) for group in groups)


def plain_list(pupil: GameSession) -> str:
    """Return the plain practice list, read away from any guildmaster."""
    reply = pupil.command("practice")
    assert PLAIN_SESSIONS_PATTERN.search(reply.text) is not None, reply.text
    return reply.text


def plain_sessions(listed: str) -> int:
    """Return the practice sessions the plain practice list reports."""
    return first_number(PLAIN_SESSIONS_PATTERN, listed)


def plain_row(listed: str, skill: str) -> str | None:
    """Return how well the plain practice list says a skill is known, or None when unlisted."""
    escaped_skill = re.escape(skill)
    pattern = PLAIN_ROW_PATTERN_FORMAT.format(escaped_skill)
    row = re.search(pattern, listed, re.MULTILINE)
    return None if row is None else row.group(1)


def tell_angel(pupil: GameSession, text: str) -> str:
    """Send `tell angel <text>` and return everything the pupil read, its own tell included."""
    own_tell = TOLD_ANGEL_FORMAT.format(text)
    return reply_to(pupil, f"tell angel {text}", [own_tell, NOBODY_REPLY])


@pytest.mark.schedule("affect-hours")
@pytest.mark.characters(IMPLEMENTOR, FIRE_PUPIL)
@pytest.mark.world_resets(MobReset(world.MOB_SHINING_ANGEL, world.ROOM_ARENA_CENTRE))
def test_telling_the_angel_pracreset_resets_knowledge_sessions_and_specialization(server) -> None:
    """Pins that `tell angel pracreset` empties the skills and refills the sessions.

    It also clears the specialization. SPECIAL(resetter) calls do_pracreset (spec_pro.cpp). The
    pupil reads the angel's two reset lines before its own tell. Blink leaves the plain list, the
    race's language comes back with recalc_skills, and the sessions are the full count from the
    pupil's own learning. Nothing on the way draws a random number.
    """
    implementor = server.login(IMPLEMENTOR.name)
    pupil = server.login(PUPIL.name)
    before = read_stat(implementor, f"player {PUPIL_KEYWORD}")
    assert stat_value(SPECIALIZATION_PATTERN, before) == (FIRE_SPECIALIZATION,), before
    level = stat_value(LEVEL_PATTERN, before)[0]
    current_learning = stat_value(LEARNING_PATTERN, before)[0]
    assert (level, current_learning) == (30, LEARNING), before
    listed_before = plain_list(pupil)
    assert plain_row(listed_before, "blink") is not None, listed_before

    reply = tell_angel(pupil, "pracreset")
    angel_reset = RESET_FORMAT.format("A shining angel")
    assert angel_reset in reply, reply
    reset_at = reply.index(angel_reset)
    own_tell = TOLD_ANGEL_FORMAT.format("pracreset")
    told_at = reply.index(own_tell)
    assert reset_at < reply.index(RESET_DONE) < told_at, reply

    listed = plain_list(pupil)
    assert plain_row(listed, "blink") is None, listed
    assert plain_row(listed, "human language") == "Mastered", listed
    # do_pracreset, through update_available_practice_sessions:
    #   level * PRACS_PER_LEVEL + level * constabilities.lea / LEA_PRAC_FACTOR + 10 - spent
    #   = 30 * 3 + 30 * 40 / 5 + 10 - 0        (Lev: [30]; Lea 40, as stored; skills cleared)
    #   = 90 + 240 + 10 = 340
    assert plain_sessions(listed) == 340, listed
    after = read_stat(implementor, f"player {PUPIL_KEYWORD}")
    assert stat_value(SPECIALIZATION_PATTERN, after) == (0,), after


@pytest.mark.schedule("affect-hours")
@pytest.mark.characters(PUPIL)
@pytest.mark.world_resets(MobReset(world.MOB_SHINING_ANGEL, world.ROOM_ARENA_CENTRE))
@pytest.mark.parametrize(
    ("told", "answer"),
    [("hello", ANGEL_ANSWER), ("reroll", ONLY_LEVEL_SIX)],
    ids=["anything-else", "reroll-above-level-6"],
)
def test_the_angel_answers_anything_but_pracreset_with_a_tell_and_resets_nothing(
    server, told: str, answer: str
) -> None:
    """Pins that the angel tells a pupil what it offers, or that only level 6 may reroll.

    SPECIAL(resetter) answers so. The level-30 pupil keeps blink and its session count. Nothing
    draws a random number.
    """
    pupil = server.login(PUPIL.name)
    before = plain_list(pupil)

    reply = tell_angel(pupil, told)
    assert answer in reply, reply
    assert reply.index(answer) < reply.index(TOLD_ANGEL_FORMAT.format(told)), reply
    assert RESET_DONE not in reply, reply
    after = plain_list(pupil)
    assert plain_row(before, "blink") is not None, before
    assert plain_row(after, "blink") == plain_row(before, "blink"), after
    assert plain_sessions(after) == plain_sessions(before), after


@pytest.mark.schedule("affect-hours")
@pytest.mark.characters(IMPLEMENTOR)
@pytest.mark.world_resets(MobReset(world.MOB_BYSTANDER_ORC, world.ROOM_ARENA_CENTRE))
@pytest.mark.parametrize(
    ("argument", "refusal"),
    [("nobody", NO_SUCH_PERSON_REPLY), ("bystander", CANNOT_LEARN_REPLY)],
    ids=["nobody-by-that-name", "a-mob"],
)
def test_the_pracreset_command_refuses_a_name_that_is_not_a_player(
    server, argument: str, refusal: str
) -> None:
    """Pins that do_pracreset refuses a name nobody has, or a mob's name."""
    implementor = server.login(IMPLEMENTOR.name)

    reply = implementor.command(f"pracreset {argument}")
    assert reply.contains(refusal), reply.text
    assert not reply.contains(RESET_REPORT_REPLY), reply.text


@pytest.mark.schedule("affect-hours")
@pytest.mark.characters(IMPLEMENTOR, LEARNED_PUPIL)
def test_the_pracreset_command_resets_the_named_player(server) -> None:
    """Pins that `pracreset <player>` empties every skill and refills the sessions (do_pracreset).

    The implementor reads the report, the pupil the two reset lines naming the implementor.
    Nothing on the way draws a random number.
    """
    implementor = server.login(IMPLEMENTOR.name)
    pupil = server.login(PUPIL.name)

    reply = implementor.command(f"pracreset {PUPIL_KEYWORD}")
    assert reply.contains(RESET_REPORT_REPLY), reply.text
    told = settled_expect(pupil, [RESET_DONE])
    implementor_reset = RESET_FORMAT.format(IMPLEMENTOR.name)
    assert implementor_reset in told, told
    reset_at = told.index(implementor_reset)
    assert reset_at < told.index(RESET_DONE), told

    listed = plain_list(pupil)
    assert plain_row(listed, "blink") is None, listed
    # do_pracreset: 30 * 3 + 30 * 40 / 5 + 10 = 90 + 240 + 10 = 340 (Lev: [30]; Lea 40, as stored).
    assert plain_sessions(listed) == 340, listed


@pytest.mark.schedule("affect-hours")
@pytest.mark.characters(IMPLEMENTOR, PUPIL)
def test_pracreset_counts_the_sessions_from_the_pupils_own_learning(server) -> None:
    """Pins that pracreset leaves the session count the next login computes, from base learning.

    do_pracreset recounts with update_available_practice_sessions, as the login does, so a
    current learning below the base does not cut the count. The implementor raises the pupil's
    constant learning to 40 without a restore: the base follows, the current value stays at the
    rolled one, below the base, as a death or a drained learning leaves it. Nothing on the way draws
    a random number.
    """
    implementor = server.login(IMPLEMENTOR.name)
    pupil = server.login(PUPIL.name)
    wizset(implementor, f"player {PUPIL_KEYWORD}", "lea", LEARNING, shown_name=PUPIL.name)
    before = read_stat(implementor, f"player {PUPIL_KEYWORD}")
    current_learning, base_learning, constant_learning = stat_value(LEARNING_PATTERN, before)
    assert (base_learning, constant_learning) == (LEARNING, LEARNING), before
    assert current_learning < LEARNING, before
    assert stat_value(LEVEL_PATTERN, before) == (30,), before

    reply = implementor.command(f"pracreset {PUPIL_KEYWORD}")
    assert reply.contains(RESET_REPORT_REPLY), reply.text
    pupil.expect([RESET_DONE])
    # get_max_practice_count - get_spent_practice_count (char_utils.cpp):
    #   level * PRACS_PER_LEVEL + level * constabilities.lea / LEA_PRAC_FACTOR + 10 - spent
    #   = 30 * 3 + 30 * 40 / 5 + 10 - 0        (Lev: [30]; Lea base 40; nothing spent since)
    #   = 90 + 240 + 10 = 340
    after_reset = plain_sessions(plain_list(pupil))
    assert after_reset == 340, after_reset

    pupil = server.relog(pupil)
    after_relog = plain_sessions(plain_list(pupil))
    assert after_relog == 340, after_relog


@pytest.mark.schedule("affect-hours")
@pytest.mark.characters(IMPLEMENTOR, PUPIL)
def test_learning_set_by_an_immortal_changes_the_sessions_only_at_the_next_login(server) -> None:
    """Pins that `wizset ... lea` leaves the session count alone until the next login recounts it.

    The next login recounts it by the formula. do_wizset (act_wiz.cpp) only sets the constant; the
    login recount (interpre.cpp) applies get_max_practice_count. Nothing on the way draws a random
    number.
    """
    implementor = server.login(IMPLEMENTOR.name)
    pupil = server.login(PUPIL.name)
    listed_before = plain_list(pupil)
    before = plain_sessions(listed_before)

    wizset(implementor, f"player {PUPIL_KEYWORD}", "lea", LEARNING, shown_name=PUPIL.name)
    learning_stat = read_stat(implementor, f"player {PUPIL_KEYWORD}")
    learning = stat_value(LEARNING_PATTERN, learning_stat)
    assert learning[1:] == (LEARNING, LEARNING), learning_stat
    listed_after_wizset = plain_list(pupil)
    assert plain_sessions(listed_after_wizset) == before, listed_after_wizset

    pupil = server.relog(pupil)
    after = read_stat(implementor, f"player {PUPIL_KEYWORD}")
    assert stat_value(LEVEL_PATTERN, after) == (30,), after
    assert stat_value(LEARNING_PATTERN, after)[1] == LEARNING, after
    # get_max_practice_count - get_spent_practice_count (char_utils.cpp):
    #   level * PRACS_PER_LEVEL + level * abilities.lea / LEA_PRAC_FACTOR + 10 - spent
    #   = 30 * 3 + 30 * 40 / 5 + 10 - 3        (Lev: [30]; Lea base 40; 3 blink sessions spent)
    #   = 90 + 240 + 10 - 3 = 337
    # The rolled learning is below 40, so the count before the relog was lower.
    assert before < 337, before
    listed_after_relog = plain_list(pupil)
    assert plain_sessions(listed_after_relog) == 337, listed_after_relog


@pytest.mark.schedule("affect-hours")
@pytest.mark.characters(PUPIL)
@pytest.mark.world_resets(MobReset(world.MOB_MYSTERIOUS_TRAVELLER, world.ROOM_ARENA_CENTRE))
def test_a_relog_leaves_knowledge_spent_and_remaining_sessions_unchanged(server) -> None:
    """Pins that a relog after practising keeps the knowledge, sessions spent and sessions left.

    The login recount (interpre.cpp) and recalc_skills give back what the traveller listed. A
    fourth blink session takes blink to 96%, below the traveller's limit of 100, so no cap is
    involved. Practice draws no random number.
    """
    pupil = server.login(PUPIL.name)
    pupil.send_line("practice blink")
    pupil.expect(["You practice it for a while."])
    before = pupil.command("practice")
    assert before.contains(TRAVELLER_LIST_HEADER), before.text
    blink_row_pattern = GUILD_ROW_PATTERN_FORMAT.format("blink")
    blink_before = re.search(blink_row_pattern, before.text, re.MULTILINE)
    assert blink_before is not None and blink_before.groups() == ("96", "4"), before.text

    pupil = server.relog(pupil)
    after = pupil.command("practice")
    assert after.contains(TRAVELLER_LIST_HEADER), after.text
    blink_after = re.search(blink_row_pattern, after.text, re.MULTILINE)
    assert blink_after is not None and blink_after.groups() == ("96", "4"), after.text
    sessions_before = GUILD_SESSIONS_PATTERN.search(before.text)
    sessions_after = GUILD_SESSIONS_PATTERN.search(after.text)
    assert sessions_before is not None and sessions_after is not None, after.text
    assert sessions_after.group(1) == sessions_before.group(1), after.text


@pytest.mark.schedule("affect-hours")
@pytest.mark.characters(IMPLEMENTOR, LEARNED_PUPIL)
def test_advancing_down_and_back_up_moves_the_sessions_by_the_formula(server) -> None:
    """Pins that `advance` to a lower level and back recounts the sessions at each level.

    do_advance (act_wiz.cpp) recounts with update_available_practice_sessions on the way down;
    each level gained runs advance_level (profs.cpp), whose last step is the same recount. The
    pupil was level 30 before, so the way back up rolls no hit points, rerolls no abilities and
    raises no stat (those need a mini-level above its highest, mml in `stat`).
    """
    implementor = server.login(IMPLEMENTOR.name)
    server.login(PUPIL.name)
    # Recount at login: 30 * 3 + 30 * 40 / 5 + 10 - 3 = 90 + 240 + 10 - 3 = 337
    # (Lev: [30]; Lea base 40; 3 blink sessions spent).
    at_login = read_stat(implementor, f"player {PUPIL_KEYWORD}")
    assert stat_value(PRACTICE_SESSIONS_PATTERN, at_login) == (337,), at_login

    reply = implementor.command(f"advance {PUPIL_KEYWORD} 20")
    assert reply.contains("Ok."), reply.text
    lowered = read_stat(implementor, f"player {PUPIL_KEYWORD}")
    assert stat_value(LEVEL_PATTERN, lowered) == (20,), lowered
    assert stat_value(LEARNING_PATTERN, lowered)[1] == LEARNING, lowered
    # The recount at level 20: 20 * 3 + 20 * 40 / 5 + 10 - 3 = 60 + 160 + 10 - 3 = 227.
    assert stat_value(PRACTICE_SESSIONS_PATTERN, lowered) == (227,), lowered

    reply = implementor.command(f"advance {PUPIL_KEYWORD} 30")
    assert reply.contains("Ok."), reply.text
    raised = read_stat(implementor, f"player {PUPIL_KEYWORD}")
    assert stat_value(LEVEL_PATTERN, raised) == (30,), raised
    assert stat_value(LEARNING_PATTERN, raised)[1] == LEARNING, raised
    # advance_level's recount at level 30: 30 * 3 + 30 * 40 / 5 + 10 - 3 = 337.
    assert stat_value(PRACTICE_SESSIONS_PATTERN, raised) == (337,), raised


@pytest.mark.schedule("affect-hours")
@pytest.mark.characters(IMPLEMENTOR, FRACTIONAL_PUPIL)
def test_advancing_down_leaves_the_count_the_login_recount_gives(server) -> None:
    """Pins that `advance` down three levels at learning 37 leaves the login recount's 287.

    do_advance (act_wiz.cpp) recounts with update_available_practice_sessions, as the login does,
    so the fraction level * learning / LEA_PRAC_FACTOR drops is the login's. Nothing on the way
    draws a random number.
    """
    implementor = server.login(IMPLEMENTOR.name)
    server.login(PUPIL.name)
    # Recount at login: 30 * 3 + 30 * 37 / 5 + 10 - 3 = 90 + 222 + 10 - 3 = 319
    # (Lev: [30]; Lea base 37; 3 blink sessions spent).
    at_login = read_stat(implementor, f"player {PUPIL_KEYWORD}")
    assert stat_value(PRACTICE_SESSIONS_PATTERN, at_login) == (319,), at_login

    reply = implementor.command(f"advance {PUPIL_KEYWORD} 27")
    assert reply.contains("Ok."), reply.text
    lowered = read_stat(implementor, f"player {PUPIL_KEYWORD}")
    assert stat_value(LEVEL_PATTERN, lowered) == (27,), lowered
    assert stat_value(LEARNING_PATTERN, lowered)[1] == FRACTIONAL_LEARNING, lowered
    # The recount at level 27: 27 * 3 + 27 * 37 / 5 + 10 - 3 = 81 + 199 + 10 - 3 = 287.
    assert stat_value(PRACTICE_SESSIONS_PATTERN, lowered) == (287,), lowered
