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
    NEW_CHARACTER_NAME_PROMPT,
    account_connection,
    open_account_menu,
    register_account,
    verify_account,
)
from rots_harness.characters import HARNESS_EMAIL, HARNESS_PASSWORD, IMPLEMENTOR, ProfessionPoints
from rots_harness.game_text import INVENTORY_HEADER
from rots_harness.immortal_commands import set_holylight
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
from test_account_menu import (
    CHARACTER_MENU_BACK,
    NAME_ALREADY_LINKED_REPLY,
    ROLEPLAY_QUESTION_END,
    ROLEPLAY_QUESTION_FORMAT,
    new_name_answer,
)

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


# The free peoples, each with another standard class.
FREE_PEOPLES = (
    Recruit("Newhuman", "m", 1, "h", 1, "the Human", "t", ProfessionPoints(25, 100, 9, 16),
            world.ROOM_HUMAN_START, world.ROOM_HUMAN_START_NAME),
    Recruit("Newdwarf", "female", 2, "D", 2, "the Dwarf", "R", ProfessionPoints(16, 9, 100, 25),
            world.ROOM_HUMAN_START, world.ROOM_HUMAN_START_NAME),
    Recruit("Newelf", "f", 2, "w", 3, "the Elf", "w", ProfessionPoints(9, 16, 25, 100),
            ROOM_WOOD_ELF_START, ROOM_WOOD_ELF_START_NAME),
    Recruit("Newhobbit", "male", 1, "b", 4, "the Hobbit", "m", ProfessionPoints(100, 25, 16, 9),
            world.ROOM_HUMAN_START, world.ROOM_HUMAN_START_NAME),
    Recruit("Newbear", "m", 1, "n", 6, "the Beorning", "n", ProfessionPoints(64, 64, 9, 13),
            ROOM_BEORNING_START, ROOM_BEORNING_START_NAME),
)
# The evil races, each with another standard class. The test world lacks the start rooms of all but
# the olog-hai, and boot_db (db.cpp) then uses the world's first room, Immortal Start.
EVIL_RACES = (
    Recruit("Newuruk", "m", 1, "u", 11, "the Uruk-hai", "i", ProfessionPoints(121, 16, 9, 4),
            world.ROOM_IMMORTAL_START, world.ROOM_IMMORTAL_START_NAME),
    Recruit("Neworc", "f", 2, "c", 13, "the Orc", "h", ProfessionPoints(25, 121, 0, 4),
            world.ROOM_IMMORTAL_START, world.ROOM_IMMORTAL_START_NAME),
    Recruit("Newlhuth", "m", 1, "l", 15, "the Uruk-lhuth", "s", ProfessionPoints(9, 13, 64, 64),
            world.ROOM_IMMORTAL_START, world.ROOM_IMMORTAL_START_NAME),
    Recruit("Newolog", "m", 1, "o", 17, "the Olog-hai", "b", ProfessionPoints(0, 4, 25, 121),
            ROOM_OLOG_START, ROOM_OLOG_START_NAME),
    Recruit("Newharad", "f", 2, "r", 18, "the Haradrim", "a", ProfessionPoints(36, 36, 36, 42),
            world.ROOM_IMMORTAL_START, world.ROOM_IMMORTAL_START_NAME),
)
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


def dialogue_answer(connection: GameSession, answer: str, outcomes: Sequence[str]) -> str:
    """Send answer and return the reply, up to the first of outcomes."""
    connection.send_line(answer)
    return connection.expect(outcomes)


def start_dialogue(connection: GameSession, name: str) -> None:
    """Choose a new character from the account menu and confirm its name, up to SEX_PROMPT."""
    dialogue_answer(connection, ACCOUNT_MENU_NEW_CHARACTER, [NEW_CHARACTER_NAME_PROMPT])
    question = new_name_answer(connection, name)
    assert ROLEPLAY_QUESTION_FORMAT.format(name) in question, question
    dialogue_answer(connection, "y", [SEX_PROMPT])


def answer_up_to_the_class(connection: GameSession, recruit: Recruit) -> str:
    """Name the recruit and choose its sex, race and class; return the class's reply."""
    start_dialogue(connection, recruit.name)
    race_menu = dialogue_answer(connection, recruit.sex_answer, [RACE_PROMPT])
    for menu_row in RACE_MENU_ROWS:
        assert menu_row in race_menu, race_menu
    dialogue_answer(connection, recruit.race_letter, [CLASS_PROMPT])
    return dialogue_answer(
        connection, recruit.class_letter, [CHARACTER_MENU_PROMPT, COLOUR_QUESTION, NOT_A_CLASS_REPLY]
    )


def create_unasked(connection: GameSession, recruit: Recruit) -> None:
    """Create the recruit on an account with preferences: its class leads to the character menu."""
    created = answer_up_to_the_class(connection, recruit)
    assert CHARACTER_MENU_PROMPT in created and COLOUR_QUESTION not in created, created


def enter_new_character(connection: GameSession) -> None:
    """Enter the game from the character menu and read up to the arrival prompt."""
    arrival = dialogue_answer(connection, CHARACTER_MENU_ENTER, [ENTER_GAME_REPLY])
    if not ends_with_prompt(arrival):
        connection.wait_for_prompt(after=CHARACTER_MENU_ENTER)


def leave_to_the_account_menu(connection: GameSession) -> None:
    """Quit the playing character back through the character menu."""
    dialogue_answer(connection, "quit", [CHARACTER_MENU_PROMPT])
    dialogue_answer(connection, CHARACTER_MENU_BACK, [ACCOUNT_MENU_PROMPT])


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
    question is asked.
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
            leave_to_the_account_menu(connection)


def add_points(connection: GameSession, points: int, class_letter: str, remaining: int) -> None:
    """Add points to one class of a custom class and assert how many the game says remain."""
    dialogue_answer(connection, str(points), [WHICH_CLASS_PROMPT])
    changed = dialogue_answer(connection, class_letter, [POINTS_PROMPT])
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
        dialogue_answer(connection, HUMAN.sex_answer, [RACE_PROMPT])
        wrong_race = dialogue_answer(connection, "z", [RACE_PROMPT, CLASS_PROMPT])
        assert NOT_A_RACE_REPLY in wrong_race and CLASS_PROMPT not in wrong_race, wrong_race
        dialogue_answer(connection, HUMAN.race_letter, [CLASS_PROMPT])
        wrong_class = dialogue_answer(connection, "z", [CLASS_PROMPT, POINTS_PROMPT, COLOUR_QUESTION])
        assert NOT_A_CLASS_REPLY in wrong_class and CLASS_PROMPT in wrong_class, wrong_class

        dialogue_answer(connection, CUSTOM_CLASS_LETTER, [POINTS_PROMPT])
        add_points(connection, 60, "m", 90)
        add_points(connection, 50, "t", 40)
        add_points(connection, 30, "r", 10)
        add_points(connection, 11, "w", -1)
        over_budget = dialogue_answer(connection, "=", [POINTS_PROMPT, COLOUR_QUESTION])
        for refusal_line in OVER_BUDGET_LINES:
            assert refusal_line in over_budget, over_budget
        assert COLOUR_QUESTION not in over_budget, over_budget
        add_points(connection, -10, "m", 9)
        finished = dialogue_answer(connection, "=", [POINTS_PROMPT, COLOUR_QUESTION])
        assert COLOUR_QUESTION in finished, finished
        dialogue_answer(connection, "y", [LATIN1_QUESTION])
        dialogue_answer(connection, "y", [CHARACTER_MENU_PROMPT])

        assert_linked(server.lib_dir, HARNESS_EMAIL, HUMAN.name)
        custom_recruit = HUMAN._replace(points=ProfessionPoints(mage=50, mystic=50, ranger=30, warrior=11))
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
        unclear_colours = dialogue_answer(connection, "maybe", [NOT_AN_OPTION_LINES[1], LATIN1_QUESTION])
        assert NOT_AN_OPTION_LINES[0] in unclear_colours and LATIN1_QUESTION not in unclear_colours, unclear_colours
        coloured = dialogue_answer(connection, colour_answer, [LATIN1_QUESTION])
        assert (COLOURS_ENABLED_REPLY in coloured) == (colour_answer == "yes"), coloured
        unclear_latin1 = dialogue_answer(connection, "maybe", [NOT_AN_OPTION_LINES[1], CHARACTER_MENU_PROMPT])
        assert NOT_AN_OPTION_LINES[0] in unclear_latin1 and CHARACTER_MENU_PROMPT not in unclear_latin1, unclear_latin1
        finished = dialogue_answer(connection, latin1_answer, [CHARACTER_MENU_PROMPT])
        latin1_reply = LATIN1_ENABLED_REPLY if latin1_answer == "y" else LATIN1_DECLINED_REPLY
        assert latin1_reply in finished, finished

        preferences = record_of_account(server.lib_dir, NEW_EMAIL)["preferences"]
        assert (COLOUR_PREFERENCE in preferences["flags"]) == (colour_answer == "yes"), preferences
        assert (LATIN1_PREFERENCE in preferences["flags"]) == (latin1_answer == "y"), preferences

        dialogue_answer(connection, CHARACTER_MENU_BACK, [ACCOUNT_MENU_PROMPT])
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

        dialogue_answer(first, HUMAN.sex_answer, [RACE_PROMPT])
        dialogue_answer(first, HUMAN.race_letter, [CLASS_PROMPT])
        dialogue_answer(first, HUMAN.class_letter, [CHARACTER_MENU_PROMPT])

    with account_connection(server.handle, server.run_dir, "third") as third:
        open_account_menu(third, HARNESS_EMAIL, HARNESS_PASSWORD)
        dialogue_answer(third, ACCOUNT_MENU_NEW_CHARACTER, [NEW_CHARACTER_NAME_PROMPT])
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
        dialogue_answer(connection, HUMAN.sex_answer, [RACE_PROMPT])
        dialogue_answer(connection, HUMAN.race_letter, [CLASS_PROMPT])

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
        dialogue_answer(connection, ACCOUNT_MENU_NEW_CHARACTER, [NEW_CHARACTER_NAME_PROMPT])
        refused = new_name_answer(connection, UNLINKED_NAME)
        assert NAME_IN_USE_REPLY in refused and NEW_CHARACTER_NAME_PROMPT in refused, refused
        assert ROLEPLAY_QUESTION_END not in refused, refused
