#include "char_utils.h"
#include "limits.h"
#include "owned_character.h"
#include "rots/class_catalog/playable_races.h"
#include "rots/class_catalog/profession_coefficient.h"
#include "rots/class_catalog/race_traits.h"
#include "scoped_global.h"
#include "server_new_character.h"
#include "spells.h"
#include "structs.h"
#include "utils.h"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <string>

namespace class_catalog = rots::class_catalog;

sh_int get_str_mod(int race);
sh_int get_int_mod(int race);
sh_int get_wil_mod(int race);
sh_int get_dex_mod(int race);
sh_int get_con_mod(int race);
sh_int get_lea_mod(int race);
void recalc_skills(struct char_data* character);

namespace utils {
int get_race_perception(const char_data& character);
}

// The catalog's numbers are the ones the server saves on a character.
static_assert(class_catalog::RACE_GOD == RACE_GOD);
static_assert(class_catalog::RACE_HUMAN == RACE_HUMAN);
static_assert(class_catalog::RACE_DWARF == RACE_DWARF);
static_assert(class_catalog::RACE_WOOD_ELF == RACE_WOOD);
static_assert(class_catalog::RACE_HOBBIT == RACE_HOBBIT);
static_assert(class_catalog::RACE_HIGH_ELF == RACE_HIGH);
static_assert(class_catalog::RACE_BEORNING == RACE_BEORNING);
static_assert(class_catalog::RACE_URUK_HAI == RACE_URUK);
static_assert(class_catalog::RACE_HARAD == RACE_HARAD);
static_assert(class_catalog::RACE_ORC == RACE_ORC);
static_assert(class_catalog::RACE_EASTERLING == RACE_EASTERLING);
static_assert(class_catalog::RACE_URUK_LHUTH == RACE_MAGUS);
static_assert(class_catalog::RACE_UNDEAD == RACE_UNDEAD);
static_assert(class_catalog::RACE_OLOG_HAI == RACE_OLOGHAI);
static_assert(class_catalog::RACE_HARADRIM == RACE_HARADRIM);
static_assert(class_catalog::RACE_TROLL == RACE_TROLL);
static_assert(class_catalog::SEX_NEUTRAL == SEX_NEUTRAL);
static_assert(class_catalog::SEX_MALE == SEX_MALE);
static_assert(class_catalog::SEX_FEMALE == SEX_FEMALE);
static_assert(class_catalog::LANGUAGE_COMMON == LANG_BASIC);
static_assert(class_catalog::LANGUAGE_ANIMAL == LANG_ANIMAL);
static_assert(class_catalog::LANGUAGE_HUMAN == LANG_HUMAN);
static_assert(class_catalog::LANGUAGE_ORC == LANG_ORC);

namespace {

// Entries in the server's square_root[] table.
constexpr int SQUARE_ROOT_ENTRIES = 171;
static_assert(SQUARE_ROOT_ENTRIES == class_catalog::MAX_COEFFICIENT_POINTS + 1);

// What the server gives one race.
struct ExpectedRace {
    // Strength, intelligence, will, dexterity, constitution and learning modifiers.
    std::array<int, 6> ability_modifiers;
    // Weight in hundredths of a pound: any sex but female, then female.
    int weight;
    int female_weight;
    // Height in centimetres: any sex but female, then female.
    int height;
    int female_height;
};

// A race number no race uses.
constexpr ExpectedRace UNUSED_RACE { { 0, 0, 0, 0, 0, 0 }, 15000, 15000, 200, 200 };

// Indexed by race number. Later numbers are unused.
constexpr std::array<ExpectedRace, 21> EXPECTED_RACES = { {
    { { 0, 0, 0, 0, 0, 0 }, 100000, 80000, 200, 180 }, // God
    { { 0, 0, 0, 0, 0, 0 }, 17000, 13600, 180, 162 }, // Human
    { { 2, 0, -2, -3, 4, -1 }, 20000, 16000, 130, 117 }, // Dwarf
    { { -1, 1, 0, 2, -2, 0 }, 12000, 9600, 200, 180 }, // Wood Elf
    { { -3, -1, 0, 2, 2, 0 }, 7000, 5600, 110, 99 }, // Hobbit
    { { 0, 2, 0, 2, -2, 0 }, 13000, 10400, 210, 189 }, // High Elf
    { { 4, -4, -2, 0, 4, -2 }, 80000, 64000, 225, 202 }, // Beorning
    UNUSED_RACE,
    UNUSED_RACE,
    UNUSED_RACE,
    UNUSED_RACE,
    { { 0, -4, -3, 0, 2, -3 }, 16000, 12800, 170, 153 }, // Uruk-Hai
    { { 0, 0, -1, 0, 1, 0 }, 17000, 13600, 180, 162 }, // Harad
    { { -1, -3, -3, -1, -1, -5 }, 9000, 7200, 120, 108 }, // Orc
    { { 0, 0, 0, 0, 0, 0 }, 17000, 13600, 180, 162 }, // Easterling
    { { -1, -1, -3, 0, 1, -2 }, 16000, 12800, 170, 153 }, // Uruk-Lhuth
    { { 0, 0, 0, 0, 0, 0 }, 5000, 4000, 180, 162 }, // Undead
    { { 4, -4, -4, -3, 4, -3 }, 40000, 32000, 200, 180 }, // Olog-Hai
    { { 0, -2, -2, 2, 0, -3 }, 17000, 13600, 180, 162 }, // Haradrim
    UNUSED_RACE,
    { { 0, 0, 0, 0, 0, 0 }, 80000, 64000, 225, 202 }, // Troll
} };

const ExpectedRace& expected_race(int race)
{
    const std::size_t race_index = static_cast<std::size_t>(race);
    return race_index < EXPECTED_RACES.size() ? EXPECTED_RACES[race_index] : UNUSED_RACE;
}

// What the server decides about one race's senses, speech and looks.
struct ExpectedRaceFacts {
    // What get_race_perception() in utility.cpp returns.
    int perception;
    // What utils::get_race_perception() in char_utils.cpp returns.
    int fallback_perception;
    // The language recalc_skills() makes the character speak.
    int language;
    // The body do_start() gives a new character.
    int body_type;
    // The title set_title() gives.
    const char* title;
};

// Indexed by race number. Races the title table names; later numbers read past its end.
constexpr std::array<ExpectedRaceFacts, 21> EXPECTED_RACE_FACTS = { {
    { 0, 0, LANG_BASIC, 1, "the God" },
    { 30, 30, LANG_HUMAN, 1, "the Human" },
    { 0, 0, LANG_HUMAN, 1, "the Dwarf" },
    { 50, 50, LANG_HUMAN, 1, "the Elf" }, // Wood Elf
    { 30, 30, LANG_HUMAN, 1, "the Hobbit" },
    { 100, 100, LANG_HUMAN, 1, "the Elf" }, // High Elf
    { 30, 15, LANG_ANIMAL, 15, "the Beorning" },
    { 0, 0, LANG_BASIC, 1, "the UNDEFINED" },
    { 0, 0, LANG_BASIC, 1, "the UNDEFINED" },
    { 0, 0, LANG_BASIC, 1, "the UNDEFINED" },
    { 0, 0, LANG_BASIC, 1, "the UNDEFINED" },
    { 30, 30, LANG_ORC, 1, "the Uruk-hai" },
    { 30, 30, LANG_ORC, 1, "the Human" }, // Harad
    { 10, 10, LANG_ORC, 1, "the Orc" },
    { 30, 30, LANG_BASIC, 1, "the Easterling" },
    { 30, 30, LANG_ORC, 1, "the Uruk-lhuth" },
    { 60, 60, LANG_BASIC, 1, "the Undead" },
    { 30, 0, LANG_ORC, 1, "the Olog-hai" },
    { 30, 0, LANG_ORC, 1, "the Haradrim" },
    { 0, 0, LANG_BASIC, 1, "the UNDEFINED" },
    { 30, 30, LANG_BASIC, 1, "the Troll" },
} };

// A language no race speaks, to show that recalc_skills() sets one.
constexpr int UNSPOKEN_LANGUAGE = 77;

const ExpectedRaceFacts& expected_race_facts(int race)
{
    static constexpr ExpectedRaceFacts UNUSED_RACE_FACTS { 0, 0, LANG_BASIC, 1, "" };
    const std::size_t race_index = static_cast<std::size_t>(race);
    return race_index < EXPECTED_RACE_FACTS.size() ? EXPECTED_RACE_FACTS[race_index] : UNUSED_RACE_FACTS;
}

} // namespace

TEST(RaceTraitsOnTheServer, EveryRaceHasItsAbilityModifiers)
{
    for (int race = 0; race < MAX_RACES; ++race) {
        const std::array<int, 6> modifiers { get_str_mod(race), get_int_mod(race), get_wil_mod(race),
            get_dex_mod(race), get_con_mod(race), get_lea_mod(race) };
        EXPECT_EQ(modifiers, expected_race(race).ability_modifiers) << race;
    }
}

TEST(RaceTraitsOnTheServer, ARacePastTheLastOneHasNoModifiers)
{
    constexpr int race = MAX_RACES + 1;
    const std::array<int, 6> modifiers { get_str_mod(race), get_int_mod(race), get_wil_mod(race),
        get_dex_mod(race), get_con_mod(race), get_lea_mod(race) };
    EXPECT_EQ(modifiers, (std::array<int, 6> { }));
}

TEST(RaceTraitsOnTheServer, EveryRaceAndSexHasItsWeightAndHeight)
{
    owned_character character;
    for (int race = 0; race < MAX_RACES; ++race) {
        const ExpectedRace& expected = expected_race(race);
        for (const int sex : { SEX_NEUTRAL, SEX_MALE, SEX_FEMALE, SEX_FEMALE + 1 }) {
            GET_RACE(character) = race;
            GET_SEX(character) = sex;
            const bool is_female = sex == SEX_FEMALE;
            EXPECT_EQ(get_race_weight(character), is_female ? expected.female_weight : expected.weight)
                << "race " << race << " sex " << sex;
            EXPECT_EQ(get_race_height(character), is_female ? expected.female_height : expected.height)
                << "race " << race << " sex " << sex;
        }
    }
}

TEST(RaceTraitsOnTheServer, EveryRaceHasItsPerception)
{
    owned_character character;
    for (int race = 0; race <= MAX_RACES; ++race) {
        GET_RACE(character) = race;
        EXPECT_EQ(get_race_perception(character), expected_race_facts(race).perception) << race;
    }
}

// The perception of a character whose own is -1. Beornings, Olog-Hai and Haradrim get less here.
TEST(RaceTraitsOnTheServer, EveryRaceHasItsFallbackPerception)
{
    owned_character character;
    character->specials2.perception = -1;
    for (int race = 0; race <= MAX_RACES; ++race) {
        GET_RACE(character) = race;
        EXPECT_EQ(utils::get_race_perception(*character), expected_race_facts(race).fallback_perception) << race;
        EXPECT_EQ(utils::get_perception(*character), expected_race_facts(race).fallback_perception) << race;
    }
}

TEST(RaceTraitsOnTheServer, EveryRaceSpeaksItsLanguage)
{
    owned_character character;
    for (int race = 0; race <= MAX_RACES; ++race) {
        GET_RACE(character) = race;
        character->player.language = UNSPOKEN_LANGUAGE;
        recalc_skills(character);
        EXPECT_EQ(character->player.language, expected_race_facts(race).language) << race;
    }
}

TEST(RaceTraitsOnTheServer, EveryNamedRaceStartsWithItsBodyAndTitle)
{
    const rots_tests::ScopedGlobal<int> table_top(
        top_of_p_table, new_character_tests::TABLE_TOP_WITH_OTHER_PLAYERS);
    for (std::size_t race = 0; race < EXPECTED_RACE_FACTS.size(); ++race) {
        const owned_character character = new_character_tests::make_chosen_character(
            { static_cast<int>(race), SEX_MALE, new_character_tests::class_points("Wizard") });
        const new_character_tests::ScopedCreationConnection connection(*character);
        do_start(character);
        EXPECT_EQ(GET_BODYTYPE(character), EXPECTED_RACE_FACTS[race].body_type) << race;
        EXPECT_STREQ(GET_TITLE(character), EXPECTED_RACE_FACTS[race].title) << race;
    }
}

TEST(ProfessionCoefficientOnTheServer, EveryRaceProfessionAndPointCountHasItsCoefficient)
{
    owned_character character;
    for (int race = 0; race < MAX_RACES; ++race) {
        GET_RACE(character) = race;
        EXPECT_EQ(utils::get_prof_coof(PROF_GENERAL, *character), 1000) << race;
        EXPECT_EQ(utils::get_prof_coof(MAX_PROFS + 1, *character), 0) << race;
        for (int profession = PROF_MAGE; profession <= PROF_WARRIOR; ++profession) {
            for (int points = 0; points < SQUARE_ROOT_ENTRIES; ++points) {
                GET_PROF_POINTS(profession, character) = points;
                int expected = square_root[points];
                if (race == RACE_ORC) {
                    expected = (expected * 2 + 2) / 3;
                } else if (race == RACE_URUK && profession == PROF_MAGE) {
                    expected -= 100;
                }
                EXPECT_EQ(utils::get_prof_coof(profession, *character), expected)
                    << "race " << race << " profession " << profession << " points " << points;
            }
        }
    }
}

// GET_PROF_COOF reads square_root[] directly.
TEST(ProfessionCoefficientOnTheServer, TheSquareRootTableEqualsTheCatalog)
{
    for (int points = 0; points < SQUARE_ROOT_ENTRIES; ++points) {
        EXPECT_EQ(square_root[points], class_catalog::square_root_coefficient(points)) << points;
    }
}

TEST(PlayableRacesOnTheServer, CatalogNamesEqualTheServerNames)
{
    for (const class_catalog::PlayableRace& playable : class_catalog::playable_races()) {
        EXPECT_EQ(playable.name, pc_races[playable.race]) << playable.letter;
    }
}
