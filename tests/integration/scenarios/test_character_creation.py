"""New characters made through the login dialogue, from the account menu to the first score.

The tests cover each offered race and standard class with the files a creation saves, a custom
class, the appearance questions an account's first character gets, and names already held, used or
left behind.
"""

from __future__ import annotations

import json
import re
import time
from collections.abc import Sequence
from pathlib import Path
from typing import NamedTuple

import pytest

from rots_harness import world
from rots_harness.accounts import (
    ACCOUNT_MENU_NEW_CHARACTER,
    CHARACTER_MENU_BACK,
    NAME_ALREADY_LINKED_REPLY,
    NEW_CHARACTER_NAME_PROMPT,
    ROLEPLAY_QUESTION_END,
    ROLEPLAY_QUESTION_FORMAT,
    account_connection,
    new_name_answer,
    open_account_menu,
    register_account,
    verify_account,
)
from rots_harness.characters import HARNESS_EMAIL, HARNESS_PASSWORD, IMPLEMENTOR, ProfessionPoints
from rots_harness.game_log import log_lines_holding, wait_for_log_count
from rots_harness.game_text import INVENTORY_HEADER
from rots_harness.immortal_commands import WIZSET_FORMAT, set_holylight
from rots_harness.replies import reply_to
from rots_harness.saved_files import CHARACTER_FILE_KINDS, account_file, folder_of_account, record_of_account
from rots_harness.session import (
    ACCOUNT_MENU_PROMPT,
    CHARACTER_MENU_ENTER,
    CHARACTER_MENU_PROMPT,
    ENTER_GAME_REPLY,
    GameSession,
    ends_with_prompt,
)
from rots_harness.stat_reading import LEVEL_PATTERN, PRACTICE_SESSIONS_PATTERN, read_stat
from rots_harness.text_lines import first_number, stripped_lines

pytestmark = [pytest.mark.scenario, pytest.mark.character_creation, pytest.mark.real_login]

# The prompt after the name is confirmed (CON_NMECNF in nanny, interpre.cpp).
SEX_PROMPT = "What is your sex (M/F)?"
# The end of the race menu and of each refusal of a race (CON_QSEX and CON_QRACE in nanny).
RACE_PROMPT = "Race: "
# What a letter no offered race has prints (CON_QRACE in nanny).
NOT_A_RACE_REPLY = "That's not a race."
# The race menu's rows, in which the bracketed letter chooses the race (CON_QSEX in nanny).
RACE_MENU_ROWS = (
    "[H]uman                * [U]ruk-hai Orc",
    "[D]warf                # [C]ommon Orc",
    "[W]ood Elf             # Uruk-[L]huth",
    "Ho[B]bit               # [O]log-Hai",
    "* Beor[N]ing             # Harad[R]im",
)
# The end of the class menu and of each refusal of a class (CON_QRACE and CON_QPROF in nanny).
CLASS_PROMPT = "Class: "
# What a letter no class has prints (CON_QPROF in nanny).
NOT_A_CLASS_REPLY = "That's not a class"
# The class menu's letter for a custom class (CON_QPROF in nanny).
CUSTOM_CLASS_LETTER = "o"
# The custom class prompt (new_player_select, interpre.cpp).
POINTS_PROMPT = "Your choice: "
# The question after a number of points (new_player_select).
WHICH_CLASS_PROMPT = "Which class do you wish to add this number to (m/t/r/w)?"
# The points left after each change; format with the number (new_player_select).
POINTS_REMAINING_FORMAT = "Points remaining: {}"
# What finishing a class over 150 points prints (new_player_select).
OVER_BUDGET_LINES = ("You've allocated more than 150 creation points.", "Please revise your decisions.")
# The first appearance question (begin_creation_appearance_prompts, interpre.cpp).
COLOUR_QUESTION = "Do you wish to enable the default colour set (Y/N)?"
# The second appearance question, with the latin-1 character it asks about (CON_COLOR in nanny).
LATIN1_QUESTION = "Do you see an 'a' with a pair of dots above it: \xe4 (Y/N)?"
# What an appearance answer that is neither yes nor no prints (CON_COLOR and CON_LATIN in nanny).
NOT_AN_OPTION_LINES = ("That's not an option.", "Please type yes or no:")
# What naming a character that exists outside every account prints (CON_ACCTNEWCHAR in nanny).
NAME_IN_USE_REPLY = "That character name is already in use."
# What accepting the default colours prints (CON_COLOR in nanny).
COLOURS_ENABLED_REPLY = "Ok, you have enabled the default colour set."
# What accepting latin-1 prints (CON_LATIN in nanny).
LATIN1_ENABLED_REPLY = "Ok, you will use the latin-1 character set."
# What declining latin-1 prints (CON_LATIN in nanny).
LATIN1_DECLINED_REPLY = "Ok, you will not use the latin-1 character set."

# The saved preference the colour question sets (character_json.cpp).
COLOUR_PREFERENCE = "color"
# The saved preference the latin-1 question sets (character_json.cpp).
LATIN1_PREFERENCE = "latin1"
# The birth record's type (EXPLOIT_BIRTH, db.h).
BIRTH_EXPLOIT_TYPE = 4
# The fewest and the most coins a new character gets, in copper (do_start, limits.cpp).
STARTING_GOLD_RANGE = (200, 300)
# The abilities, as a saved character file names them and in the order a reroll is logged.
ABILITIES = ("str", "intel", "wil", "dex", "con", "lea")
# The fewest and the most a new character's six ability rolls add up to (do_start, limits.cpp).
CREATION_ROLL_SUMS = (80, 85)
# The same for an implementor's reroll (do_wizutil, act_wiz.cpp).
REROLL_SUMS = (80, 93)
# How often a test rerolls a character. One reroll shows a modifier that is one too high or too low
# about once in four, so this many seldom miss it.
REROLL_COUNT = 20
# Seconds the server is given for them.
REROLL_TIMEOUT_SECONDS = 20.0
# The game.log line that follows each reroll's abilities (do_wizutil); format with the implementor's
# name and the character's.
REROLL_DONE_LOG_FORMAT = "(GC) {} has rerolled {}."
# What starts the game.log line with a rerolled character's abilities, which only a character above
# level 1 gets (roll_abilities, profs.cpp); format with the name.
REROLL_LOG_START_FORMAT = "STATS: {} rolled "
# The room on a character's stat (do_stat_character, act_wiz.cpp).
IN_ROOM_PATTERN = re.compile(r"In room \[\s*(\d+)\]")
# The race number on a character's stat (do_stat_character, act_wiz.cpp).
RACE_NUMBER_PATTERN = re.compile(r"which is number (\d+)")
# What inventory prints under its header when nothing is carried (list_obj_to_char, act_info.cpp).
NOTHING_CARRIED_LINES = [INVENTORY_HEADER, ">"]

# Room 1129, where an olog-hai starts (mortal_start_room, consts.cpp).
ROOM_OLOG_START = 1129
# ROOM_OLOG_START's name.
ROOM_OLOG_START_NAME = "Olog-hai Start"
# Room 1170, where a wood elf starts.
ROOM_WOOD_ELF_START = 1170
# ROOM_WOOD_ELF_START's name.
ROOM_WOOD_ELF_START_NAME = "Wood-elf Start"
# Room 1184, where a beorning starts.
ROOM_BEORNING_START = 1184
# ROOM_BEORNING_START's name.
ROOM_BEORNING_START_NAME = "Beorning Start"


class RaceValues(NamedTuple):
    """What the game gives a new character of one race and sex."""

    # What the race adds to each ability, in ABILITIES order.
    modifiers: tuple[int, int, int, int, int, int]
    # The lightest and heaviest: 85 to 115 percent of the race's weight, in hundredths of a pound,
    # four fifths of it for a female.
    weight_range: tuple[int, int]
    # The shortest and tallest: 85 to 115 percent of the race's height, in centimetres, nine tenths
    # of it for a female.
    height_range: tuple[int, int]
    # The body armour and blows use: 1 humanoid, 15 bear.
    body_type: int
    # The language spoken: 121 animal, 122 human, 123 orkish (LANG_ constants, spells.h).
    language: int


class Recruit(NamedTuple):
    """One character a test creates: its answers, and what the game makes of them."""

    # The name typed, as the game capitalises it.
    name: str
    # The answer to SEX_PROMPT.
    sex_answer: str
    # The saved sex: 1 male, 2 female (SEX_MALE and SEX_FEMALE, structs.h).
    sex: int
    # The answer to RACE_PROMPT.
    race_letter: str
    # The saved race (RACE_ constants, structs.h).
    race: int
    # The title set_title gives the race (limits.cpp).
    title: str
    # The answer to CLASS_PROMPT.
    class_letter: str
    # The class's points (STANDARD_CLASS_DEFINITIONS, class_catalog/standard_classes.cpp).
    points: ProfessionPoints
    # The room the character starts in on the test world.
    start_room: int
    # start_room's name.
    start_room_name: str
    # What the race gives the character.
    race_values: RaceValues
    # Abilities the class gives ever higher rolls, or equal ones; an ability whose place a draw
    # between equal professions decides is left out.
    rising_abilities: tuple[str, ...]
    # The levels in mage, mystic, ranger and warrior at level 1.
    profession_levels: tuple[int, int, int, int]


# The free peoples, each with another standard class.
FREE_PEOPLES = (
    Recruit("Newhuman", "m", 1, "h", 1, "the Human", "t", ProfessionPoints(25, 100, 9, 16),
            world.ROOM_HUMAN_START, world.ROOM_HUMAN_START_NAME,
            RaceValues((0, 0, 0, 0, 0, 0), (14450, 19550), (153, 207), 1, 122),
            ("dex", "con", "str", "lea", "intel", "wil"), (0, 1, 0, 0)),
    Recruit("Newdwarf", "female", 2, "D", 2, "the Dwarf", "R", ProfessionPoints(16, 9, 100, 25),
            world.ROOM_HUMAN_START, world.ROOM_HUMAN_START_NAME,
            RaceValues((2, 0, -2, -3, 4, -1), (13600, 18400), (99, 134), 1, 122),
            ("wil", "lea", "intel", "con", "str", "dex"), (0, 0, 1, 0)),
    Recruit("Newelf", "f", 2, "w", 3, "the Elf", "w", ProfessionPoints(9, 16, 25, 100),
            ROOM_WOOD_ELF_START, ROOM_WOOD_ELF_START_NAME,
            RaceValues((-1, 1, 0, 2, -2, 0), (8160, 11040), (153, 207), 1, 122),
            ("intel", "lea", "wil", "con", "dex", "str"), (0, 0, 0, 1)),
    Recruit("Newhobbit", "male", 1, "b", 4, "the Hobbit", "m", ProfessionPoints(100, 25, 16, 9),
            world.ROOM_HUMAN_START, world.ROOM_HUMAN_START_NAME,
            RaceValues((-3, -1, 0, 2, 2, 0), (5950, 8050), (93, 126), 1, 122),
            ("str", "con", "dex", "lea", "wil", "intel"), (1, 0, 0, 0)),
    Recruit("Newbear", "m", 1, "n", 6, "the Beorning", "i", ProfessionPoints(121, 16, 9, 4),
            ROOM_BEORNING_START, ROOM_BEORNING_START_NAME,
            RaceValues((4, -4, -2, 0, 4, -2), (68000, 92000), (191, 258), 15, 121),
            ("str", "con", "dex", "lea", "wil", "intel"), (1, 0, 0, 0)),
)
# The evil races, each with another standard class. An uruk-hai's 64 mage points count as fewer than
# its 64 mystic points (get_prof_coof, char_utils.cpp), so as a conjurer it starts without a mage
# level. The test world lacks the start rooms of all but the olog-hai, and boot_db (db.cpp) then uses
# the world's first room, Immortal Start.
EVIL_RACES = (
    Recruit("Newuruk", "m", 1, "u", 11, "the Uruk-hai", "n", ProfessionPoints(64, 64, 9, 13),
            world.ROOM_IMMORTAL_START, world.ROOM_IMMORTAL_START_NAME,
            RaceValues((0, -4, -3, 0, 2, -3), (13600, 18400), (144, 195), 1, 123),
            ("dex", "con", "str", "lea", "intel", "wil"), (0, 1, 0, 0)),
    Recruit("Neworc", "f", 2, "c", 13, "the Orc", "h", ProfessionPoints(25, 121, 0, 4),
            world.ROOM_IMMORTAL_START, world.ROOM_IMMORTAL_START_NAME,
            RaceValues((-1, -3, -3, -1, -1, -5), (6120, 8280), (91, 124), 1, 123),
            ("dex", "con", "str", "lea", "intel", "wil"), (0, 1, 0, 0)),
    Recruit("Newlhuth", "m", 1, "l", 15, "the Uruk-lhuth", "s", ProfessionPoints(9, 13, 64, 64),
            world.ROOM_IMMORTAL_START, world.ROOM_IMMORTAL_START_NAME,
            RaceValues((-1, -1, -3, 0, 1, -2), (13600, 18400), (144, 195), 1, 123),
            ("intel", "lea", "wil", "con"), (0, 0, 1, 1)),
    Recruit("Newolog", "m", 1, "o", 17, "the Olog-hai", "b", ProfessionPoints(0, 4, 25, 121),
            ROOM_OLOG_START, ROOM_OLOG_START_NAME,
            RaceValues((4, -4, -4, -3, 4, -3), (34000, 46000), (170, 230), 1, 123),
            ("intel", "lea", "wil", "con", "dex", "str"), (0, 0, 0, 1)),
    Recruit("Newharad", "f", 2, "r", 18, "the Haradrim", "a", ProfessionPoints(36, 36, 36, 42),
            world.ROOM_IMMORTAL_START, world.ROOM_IMMORTAL_START_NAME,
            RaceValues((0, -2, -2, 2, 0, -3), (11560, 15640), (137, 186), 1, 123),
            ("lea", "con", "str"), (0, 0, 0, 0)),
)
# The recruit a test rerolls: the race that changes every ability, by the most in all.
REROLLED_RECRUIT = EVIL_RACES[3]
# The human every test of the dialogue itself creates.
HUMAN = FREE_PEOPLES[0]

# An address no account has until a test registers it.
NEW_EMAIL = "newplayer@example.com"
# NEW_EMAIL's password; it passes is_valid_password (account_management_identity.cpp).
NEW_PASSWORD = "Fledgling7"
# A character that exists only as a player file no account links.
UNLINKED_NAME = "Testloner"
# The smallest player file load_player_from_text (db.cpp) accepts.
UNLINKED_PLAYER_TEXT = "#player\nend\n"


def start_dialogue(connection: GameSession, name: str) -> None:
    """Choose a new character from the account menu and confirm its name, up to SEX_PROMPT."""
    reply_to(connection, ACCOUNT_MENU_NEW_CHARACTER, [NEW_CHARACTER_NAME_PROMPT], settle=0)
    question = new_name_answer(connection, name)
    assert ROLEPLAY_QUESTION_FORMAT.format(name) in question, question
    reply_to(connection, "y", [SEX_PROMPT], settle=0)


def answer_up_to_the_class(connection: GameSession, recruit: Recruit) -> str:
    """Name the recruit and choose its sex, race and class; return the class's reply."""
    start_dialogue(connection, recruit.name)
    race_menu = reply_to(connection, recruit.sex_answer, [RACE_PROMPT], settle=0)
    for menu_row in RACE_MENU_ROWS:
        assert menu_row in race_menu, race_menu
    reply_to(connection, recruit.race_letter, [CLASS_PROMPT], settle=0)
    class_outcomes = [CHARACTER_MENU_PROMPT, COLOUR_QUESTION, NOT_A_CLASS_REPLY]
    return reply_to(connection, recruit.class_letter, class_outcomes, settle=0)


def create_unasked(connection: GameSession, recruit: Recruit) -> None:
    """Create the recruit on an account with preferences: its class leads to the character menu."""
    created = answer_up_to_the_class(connection, recruit)
    assert CHARACTER_MENU_PROMPT in created and COLOUR_QUESTION not in created, created


def enter_new_character(connection: GameSession) -> None:
    """Enter the game from the character menu and read up to the arrival prompt."""
    arrival = reply_to(connection, CHARACTER_MENU_ENTER, [ENTER_GAME_REPLY], settle=0)
    if not ends_with_prompt(arrival):
        connection.wait_for_prompt(after=CHARACTER_MENU_ENTER)


def leave_to_the_account_menu(connection: GameSession) -> None:
    """Quit the playing character back through the character menu."""
    reply_to(connection, "quit", [CHARACTER_MENU_PROMPT], settle=0)
    reply_to(connection, CHARACTER_MENU_BACK, [ACCOUNT_MENU_PROMPT], settle=0)


def saved_json(lib_dir: Path, name: str, kind: str) -> dict:
    """Return the character's saved file of kind, parsed."""
    saved_text = account_file(lib_dir, name, kind).read_text(encoding="utf-8")
    return json.loads(saved_text)


def saved_points(character: dict) -> ProfessionPoints:
    """Return the profession points a character file holds."""
    professions = character["professions"]
    return ProfessionPoints(
        mage=professions["mage"]["points"],
        mystic=professions["mystic"]["points"],
        ranger=professions["ranger"]["points"],
        warrior=professions["warrior"]["points"],
    )


def assert_rolled(recruit: Recruit, abilities: Sequence[int], roll_sums: tuple[int, int]) -> None:
    """Assert abilities, in ABILITIES order, are the race's modifiers on rolls the class orders.

    roll_sums holds the fewest and the most the six rolls may add up to.
    """
    assert min(abilities) >= 1, abilities
    modifiers = recruit.race_values.modifiers
    # Each ability is its roll, one more and the modifier, but never less than 1.
    rolls = {ability: value - 1 - modifier for ability, value, modifier in zip(ABILITIES, abilities, modifiers)}
    # An ability of 1 may have been raised to it, which hides its roll: it is at most this.
    known_rolls = {ability for ability, value in zip(ABILITIES, abilities) if value > 1}
    lowest_sum, highest_sum = roll_sums
    total = sum(rolls.values())
    assert total >= lowest_sum, (recruit.name, abilities, rolls)
    if len(known_rolls) == len(ABILITIES):
        assert total <= highest_sum, (recruit.name, abilities, rolls)
    rising_rolls = [rolls[ability] for ability in recruit.rising_abilities if ability in known_rolls]
    assert rising_rolls == sorted(rising_rolls), (recruit.name, abilities, rolls)


def assert_race_and_class_values(recruit: Recruit, character: dict) -> None:
    """Assert the character file's body, language, abilities and profession levels are the recruit's."""
    identity, race_values = character["identity"], recruit.race_values
    assert (identity["bodytype"], identity["language"]) == (race_values.body_type, race_values.language), character
    lightest, heaviest = race_values.weight_range
    assert lightest <= identity["weight"] <= heaviest, character
    shortest, tallest = race_values.height_range
    assert shortest <= identity["height"] <= tallest, character
    rolled = character["abilities"]["rolled"]
    assert_rolled(recruit, [rolled[ability] for ability in ABILITIES], CREATION_ROLL_SUMS)
    professions = character["professions"]
    levels = tuple(professions[profession]["level"] for profession in ("mage", "mystic", "ranger", "warrior"))
    assert levels == recruit.profession_levels, character


def assert_rerolls_keep_the_modifiers(server, implementor: GameSession, recruit: Recruit) -> None:
    """Reroll the playing recruit and assert every reroll is its race's and class's."""
    name = recruit.name.lower()
    # reply_to, unlike the wizset helper, is not misled by an hour's message arriving first.
    level_set = f"{recruit.name}'s {WIZSET_FORMAT.format('level', 2)}"
    reply_to(implementor, f"wizset player {name} level 2", [level_set], settle=0)
    # The server runs one line in each of its four passes a second, so waiting for each reply before
    # the next line would take twice as long.
    for _reroll in range(REROLL_COUNT):
        implementor.send_line(f"wizutil reroll {name}")
    reroll_done = REROLL_DONE_LOG_FORMAT.format(IMPLEMENTOR.name, recruit.name)
    wait_for_log_count(server.handle.log_path, reroll_done, REROLL_COUNT, timeout=REROLL_TIMEOUT_SECONDS)
    log_start = REROLL_LOG_START_FORMAT.format(recruit.name)
    log_lines = log_lines_holding(server.handle.log_path, log_start)
    assert len(log_lines) == REROLL_COUNT, log_lines
    for log_line in log_lines:
        abilities = [int(value) for value in log_line.split(log_start)[1].split()]
        assert len(abilities) == len(ABILITIES), log_line
        assert_rolled(recruit, abilities, REROLL_SUMS)


def assert_linked(lib_dir: Path, email: str, name: str) -> None:
    """Assert the account lists the character once, last, and links its three files beside it."""
    record = record_of_account(lib_dir, email)
    key = name.lower()
    assert record["characters"].count(key) == 1 and record["characters"][-1] == key, record
    assert record["character_links"][-1] == {
        "character_name": key,
        "character_path": f"{key}.character.json",
        "object_path": f"{key}.objects.json",
        "exploits_path": f"{key}.exploits.json",
    }, record
    for kind in CHARACTER_FILE_KINDS:
        saved_path = account_file(lib_dir, name, kind)
        assert saved_path.parent == folder_of_account(lib_dir, email), saved_path


def assert_new_character_saved(lib_dir: Path, recruit: Recruit) -> dict:
    """Assert the recruit's three files hold a new character's values; return the character file."""
    character = saved_json(lib_dir, recruit.name, "character")
    assert character["character_name"] == recruit.name, character
    assert character["title"] == recruit.title, character
    identity = character["identity"]
    assert (identity["race"], identity["sex"]) == (recruit.race, recruit.sex), character
    progression = character["progression"]
    assert (progression["level"], progression["alignment"], progression["rerolls"]) == (1, 0, 0), character
    assert character["points"]["experience"] == 3000, character
    assert character["points"]["spirit"] == 9, character
    lowest_gold, highest_gold = STARTING_GOLD_RANGE
    assert lowest_gold <= character["points"]["gold"] <= highest_gold, character
    assert saved_points(character) == recruit.points, character
    assert character["conditions"] == {"drunk": 0, "full": 48, "thirst": 48}, character
    assert character["state"]["load_room"] == recruit.start_room, character
    assert character["state"]["wimp_level"] == 10, character
    assert character["skills"] == {} and character["affects"] == [], character
    assert_race_and_class_values(recruit, character)

    objects = saved_json(lib_dir, recruit.name, "objects")
    assert objects["objects"] == [] and objects["aliases"] == [] and objects["followers"] == [], objects
    exploits = saved_json(lib_dir, recruit.name, "exploits")
    exploit_types = [record["type"] for record in exploits["records"]]
    assert exploit_types == [BIRTH_EXPLOIT_TYPE], exploits
    return character


def assert_plays(connection: GameSession, implementor: GameSession, recruit: Recruit, character: dict) -> None:
    """Enter the game as the recruit; assert its room, score, inventory and stat match the file."""
    enter_new_character(connection)
    looked = connection.command("look")
    assert looked.room_name() == recruit.start_room_name, looked.text

    current = character["abilities"]["temporary"]
    hit, stamina, moves = current["hit"], current["mana"], current["move"]
    score_line = f"You have {hit}/{hit} hit, {stamina}/{stamina} stamina, {moves}/{moves} moves, 9 spirit."
    score = connection.command("score")
    assert score_line in score.text, score.text
    inventory = connection.command("inventory")
    assert stripped_lines(inventory.text) == NOTHING_CARRIED_LINES, inventory.text

    stat = read_stat(implementor, f"player {recruit.name.lower()}")
    assert f"Title: {recruit.title}" in stat, stat
    assert first_number(LEVEL_PATTERN, stat) == 1, stat
    assert first_number(RACE_NUMBER_PATTERN, stat) == recruit.race, stat
    assert first_number(IN_ROOM_PATTERN, stat) == recruit.start_room, stat
    learning = character["abilities"]["temporary"]["lea"]
    # get_max_practice_count (char_utils.cpp) at level 1: 3 * level + level * learning / 5 + 10.
    assert first_number(PRACTICE_SESSIONS_PATTERN, stat) == 3 + learning // 5 + 10, stat


@pytest.mark.parametrize(
    "recruits", [pytest.param(FREE_PEOPLES, id="free-peoples"), pytest.param(EVIL_RACES, id="evil-races")]
)
@pytest.mark.characters(IMPLEMENTOR)
def test_each_offered_race_is_created_saved_and_enters_the_game(server, recruits: Sequence[Recruit]) -> None:
    """Legacy pin: each race's creation, its three saved files and its first minute in the game.

    The two cases use each offered race and each standard class once, the dwarf ranger's letters in
    capitals. The implementor's login has given the account its preferences, so no appearance
    question is asked. A single roll rarely shows a wrong modifier, so one recruit is rerolled.
    """
    implementor = server.login(IMPLEMENTOR.name)
    set_holylight(implementor, "on")
    with account_connection(server.handle, server.run_dir, "creator") as connection:
        open_account_menu(connection, HARNESS_EMAIL, HARNESS_PASSWORD)
        for recruit in recruits:
            create_unasked(connection, recruit)
            assert_linked(server.lib_dir, HARNESS_EMAIL, recruit.name)
            character = assert_new_character_saved(server.lib_dir, recruit)
            assert_plays(connection, implementor, recruit, character)
            if recruit is REROLLED_RECRUIT:
                assert_rerolls_keep_the_modifiers(server, implementor, recruit)
            leave_to_the_account_menu(connection)


def add_points(connection: GameSession, points: int, class_letter: str, remaining: int) -> None:
    """Add points to one class of a custom class and assert how many the game says remain."""
    reply_to(connection, str(points), [WHICH_CLASS_PROMPT], settle=0)
    changed = reply_to(connection, class_letter, [POINTS_PROMPT], settle=0)
    remaining_line = POINTS_REMAINING_FORMAT.format(remaining)
    assert remaining_line in stripped_lines(changed), changed


@pytest.mark.characters(IMPLEMENTOR)
def test_a_custom_class_is_refused_over_budget_and_saved_once_revised(server) -> None:
    """Legacy pin: a custom class over 150 points is refused, then saved as revised.

    On the way a letter no race has and a letter no class has are each refused and asked again.
    """
    with account_connection(server.handle, server.run_dir, "custom") as connection:
        open_account_menu(connection, HARNESS_EMAIL, HARNESS_PASSWORD)
        start_dialogue(connection, HUMAN.name)
        reply_to(connection, HUMAN.sex_answer, [RACE_PROMPT], settle=0)
        wrong_race = reply_to(connection, "z", [RACE_PROMPT, CLASS_PROMPT], settle=0)
        assert NOT_A_RACE_REPLY in wrong_race and CLASS_PROMPT not in wrong_race, wrong_race
        reply_to(connection, HUMAN.race_letter, [CLASS_PROMPT], settle=0)
        wrong_class = reply_to(connection, "z", [CLASS_PROMPT, POINTS_PROMPT, COLOUR_QUESTION], settle=0)
        assert NOT_A_CLASS_REPLY in wrong_class and CLASS_PROMPT in wrong_class, wrong_class

        reply_to(connection, CUSTOM_CLASS_LETTER, [POINTS_PROMPT], settle=0)
        add_points(connection, 60, "m", 90)
        add_points(connection, 50, "t", 40)
        add_points(connection, 30, "r", 10)
        add_points(connection, 11, "w", -1)
        over_budget = reply_to(connection, "=", [POINTS_PROMPT, COLOUR_QUESTION], settle=0)
        for refusal_line in OVER_BUDGET_LINES:
            assert refusal_line in over_budget, over_budget
        assert COLOUR_QUESTION not in over_budget, over_budget
        add_points(connection, -10, "m", 9)
        finished = reply_to(connection, "=", [POINTS_PROMPT, COLOUR_QUESTION], settle=0)
        assert COLOUR_QUESTION in finished, finished
        reply_to(connection, "y", [LATIN1_QUESTION], settle=0)
        reply_to(connection, "y", [CHARACTER_MENU_PROMPT], settle=0)

        assert_linked(server.lib_dir, HARNESS_EMAIL, HUMAN.name)
        custom_recruit = HUMAN._replace(
            points=ProfessionPoints(mage=50, mystic=50, ranger=30, warrior=11),
            rising_abilities=("str", "con", "dex", "lea"),
            profession_levels=(0, 0, 0, 0),
        )
        assert_new_character_saved(server.lib_dir, custom_recruit)


@pytest.mark.parametrize(
    ("colour_answer", "latin1_answer"),
    [pytest.param("yes", "n", id="colours-only"), pytest.param("no", "y", id="latin-1-only")],
)
@pytest.mark.characters(IMPLEMENTOR)
def test_only_an_accounts_first_character_is_asked_about_colours_and_latin_1(
    server, colour_answer: str, latin1_answer: str
) -> None:
    """Legacy pin: the first character's two answers become the account's, and the next inherits.

    An answer that is neither yes nor no is asked again. The second character goes from its class
    straight to the character menu.
    """
    implementor = server.login(IMPLEMENTOR.name)
    first, second = FREE_PEOPLES[0], FREE_PEOPLES[1]
    with account_connection(server.handle, server.run_dir, "firstcharacter") as connection:
        register_account(connection, NEW_EMAIL, NEW_PASSWORD)
        verify_account(implementor, NEW_EMAIL)
        open_account_menu(connection, NEW_EMAIL, NEW_PASSWORD)
        asked = answer_up_to_the_class(connection, first)
        assert COLOUR_QUESTION in asked, asked
        unclear_colours = reply_to(connection, "maybe", [NOT_AN_OPTION_LINES[1], LATIN1_QUESTION], settle=0)
        assert NOT_AN_OPTION_LINES[0] in unclear_colours and LATIN1_QUESTION not in unclear_colours, unclear_colours
        coloured = reply_to(connection, colour_answer, [LATIN1_QUESTION], settle=0)
        assert (COLOURS_ENABLED_REPLY in coloured) == (colour_answer == "yes"), coloured
        unclear_latin1 = reply_to(connection, "maybe", [NOT_AN_OPTION_LINES[1], CHARACTER_MENU_PROMPT], settle=0)
        assert NOT_AN_OPTION_LINES[0] in unclear_latin1 and CHARACTER_MENU_PROMPT not in unclear_latin1, unclear_latin1
        finished = reply_to(connection, latin1_answer, [CHARACTER_MENU_PROMPT], settle=0)
        latin1_reply = LATIN1_ENABLED_REPLY if latin1_answer == "y" else LATIN1_DECLINED_REPLY
        assert latin1_reply in finished, finished

        preferences = record_of_account(server.lib_dir, NEW_EMAIL)["preferences"]
        assert (COLOUR_PREFERENCE in preferences["flags"]) == (colour_answer == "yes"), preferences
        assert (LATIN1_PREFERENCE in preferences["flags"]) == (latin1_answer == "y"), preferences

        reply_to(connection, CHARACTER_MENU_BACK, [ACCOUNT_MENU_PROMPT], settle=0)
        create_unasked(connection, second)

    record = record_of_account(server.lib_dir, NEW_EMAIL)
    assert record["characters"] == [first.name.lower(), second.name.lower()], record
    assert record["preferences"] == preferences, record
    assert (preferences["colors"] != {}) == (colour_answer == "yes"), preferences
    characters = [saved_json(server.lib_dir, recruit.name, "character") for recruit in (first, second)]
    assert characters[0]["colors"] == characters[1]["colors"], characters
    for character in characters:
        saved_flags = character["flags"]["preferences"]
        assert set(preferences["flags"]) <= set(saved_flags), character
        assert (COLOUR_PREFERENCE in saved_flags) == (colour_answer == "yes"), character
        assert (LATIN1_PREFERENCE in saved_flags) == (latin1_answer == "y"), character
        if colour_answer == "yes":
            assert character["colors"] == preferences["colors"], character


@pytest.mark.characters(IMPLEMENTOR)
def test_a_name_in_an_unfinished_dialogue_is_offered_to_another_until_its_character_exists(server) -> None:
    """Legacy pin: an unfinished dialogue does not hold its name; the finished character does.

    While one connection creates the name, another is offered it. Once the character exists, the
    name is refused as linked.
    """
    server.login(IMPLEMENTOR.name)
    with account_connection(server.handle, server.run_dir, "first") as first:
        open_account_menu(first, HARNESS_EMAIL, HARNESS_PASSWORD)
        start_dialogue(first, HUMAN.name)
        with account_connection(server.handle, server.run_dir, "second") as second:
            open_account_menu(second, HARNESS_EMAIL, HARNESS_PASSWORD)
            # Leaves before the last prompt: finishing creation with a name taken meanwhile stops
            # the server, since finish_new_character_creation (interpre.cpp) reads the character
            # introduce_char has discarded.
            start_dialogue(second, HUMAN.name)

        reply_to(first, HUMAN.sex_answer, [RACE_PROMPT], settle=0)
        reply_to(first, HUMAN.race_letter, [CLASS_PROMPT], settle=0)
        reply_to(first, HUMAN.class_letter, [CHARACTER_MENU_PROMPT], settle=0)

    with account_connection(server.handle, server.run_dir, "third") as third:
        open_account_menu(third, HARNESS_EMAIL, HARNESS_PASSWORD)
        reply_to(third, ACCOUNT_MENU_NEW_CHARACTER, [NEW_CHARACTER_NAME_PROMPT], settle=0)
        refused = new_name_answer(third, HUMAN.name)
        assert NAME_ALREADY_LINKED_REPLY in refused and NEW_CHARACTER_NAME_PROMPT in refused, refused


@pytest.mark.characters(IMPLEMENTOR)
def test_leaving_the_dialogue_saves_nothing_and_frees_the_name(server) -> None:
    """Legacy pin: a connection closed at the class prompt leaves no trace of the character.

    The account's record and files are as before, and the name can then be created.
    """
    server.login(IMPLEMENTOR.name)
    folder = folder_of_account(server.lib_dir, HARNESS_EMAIL)
    with account_connection(server.handle, server.run_dir, "leaver") as connection:
        open_account_menu(connection, HARNESS_EMAIL, HARNESS_PASSWORD)
        start_dialogue(connection, HUMAN.name)
        reply_to(connection, HUMAN.sex_answer, [RACE_PROMPT], settle=0)
        reply_to(connection, HUMAN.race_letter, [CLASS_PROMPT], settle=0)

    with account_connection(server.handle, server.run_dir, "returner") as connection:
        open_account_menu(connection, HARNESS_EMAIL, HARNESS_PASSWORD)
        record = record_of_account(server.lib_dir, HARNESS_EMAIL)
        assert record["characters"] == [IMPLEMENTOR.name.lower()], record
        left_files = [path.name for path in folder.iterdir() if path.name.startswith(HUMAN.name.lower())]
        assert left_files == [], left_files
        create_unasked(connection, HUMAN)
        assert_linked(server.lib_dir, HARNESS_EMAIL, HUMAN.name)


@pytest.mark.characters(IMPLEMENTOR)
def test_the_name_of_a_character_no_account_links_is_refused_as_in_use(server) -> None:
    """Legacy pin: a name only a player file outside every account holds is refused as in use."""
    # build_directory (db.cpp) reads name.level.race.idnum.last-logon.flags from the file's name,
    # and a recent logon keeps boot from deleting the idle low-level character.
    file_name = f"{UNLINKED_NAME.lower()}.1.1.77.{int(time.time())}.0"
    (server.lib_dir / "players" / "P-T" / file_name).write_text(UNLINKED_PLAYER_TEXT, encoding="utf-8")
    server.restart()
    with account_connection(server.handle, server.run_dir, "inuse") as connection:
        open_account_menu(connection, HARNESS_EMAIL, HARNESS_PASSWORD)
        reply_to(connection, ACCOUNT_MENU_NEW_CHARACTER, [NEW_CHARACTER_NAME_PROMPT], settle=0)
        refused = new_name_answer(connection, UNLINKED_NAME)
        assert NAME_IN_USE_REPLY in refused and NEW_CHARACTER_NAME_PROMPT in refused, refused
        assert ROLEPLAY_QUESTION_END not in refused, refused
