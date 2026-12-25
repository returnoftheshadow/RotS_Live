#include "char_utils.h"
#include "limits.h"
#include "owned_character.h"
#include "profs.h"
#include "rots/class_catalog/playable_races.h"
#include "rots/class_catalog/profession_coefficient.h"
#include "rots/class_catalog/race_traits.h"
#include "scoped_global.h"
#include "server_new_character.h"
#include "spells.h"
#include "structs.h"
#include "test_random_utils.h"
#include "utils.h"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <limits>
#include <string>

namespace class_catalog = rots::class_catalog;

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

// Profession point totals with a coefficient of their own.
constexpr int SQUARE_ROOT_ENTRIES = 171;
static_assert(SQUARE_ROOT_ENTRIES == class_catalog::MAX_COEFFICIENT_POINTS + 1);

// What GET_PROF_COOF gives a race without a penalty, by profession points.
constexpr std::array<int, SQUARE_ROOT_ENTRIES> EXPECTED_COEFFICIENTS = { 0, 100, 141, 173, 200, 223,
    244, 264, 282, 300, 316, 331, 346, 360, 374, 387, 400, 412, 424, 435, 447, 458, 469, 479, 489,
    500, 509, 519, 529, 538, 547, 556, 565, 574, 583, 591, 600, 608, 616, 624, 632, 640, 648, 655,
    663, 670, 678, 685, 692, 700, 707, 714, 721, 728, 734, 741, 748, 754, 761, 768, 774, 781, 787,
    793, 800, 806, 812, 818, 824, 830, 836, 842, 848, 854, 860, 866, 871, 877, 883, 888, 894, 900,
    905, 911, 916, 921, 927, 932, 938, 943, 948, 953, 959, 964, 969, 974, 979, 984, 989, 994, 1000,
    1004, 1009, 1014, 1019, 1024, 1029, 1034, 1039, 1044, 1048, 1053, 1058, 1063, 1067, 1072, 1077,
    1081, 1086, 1090, 1095, 1100, 1104, 1109, 1113, 1118, 1122, 1126, 1131, 1135, 1140, 1144, 1148,
    1153, 1157, 1161, 1166, 1170, 1174, 1178, 1183, 1187, 1191, 1195, 1200, 1204, 1208, 1212, 1216,
    1220, 1224, 1228, 1232, 1236, 1240, 1244, 1248, 1252, 1256, 1260, 1264, 1268, 1272, 1276, 1280,
    1284, 1288, 1292, 1296, 1300, 1303 };

// A wielder and weapon, and the energy regeneration recalc_abilities gives them.
struct WieldedSpeed {
    // The wielder's current abilities.
    int strength;
    int dexterity;
    // The wielder's knowledge of SKILL_ATTACK and SKILL_STEALTH.
    int attack_skill;
    int stealth_skill;
    // The weapon's weight and bulk.
    int weight;
    int bulk;
    // True if the wielder holds the weapon in both hands.
    bool is_two_handed;
    // The expected energy regeneration.
    int energy_regeneration;
};

// An uncarried weapon and the damage get_weapon_damage gives it.
struct WeaponDamage {
    // The weapon's level, offensive bonus, parry bonus, bulk and weight.
    int level;
    int offensive_bonus;
    int parry_bonus;
    int bulk;
    int weight;
    // The expected damage in tenths of a point.
    int damage_tenths;
};

// Returns a weapon of a type that neither changes the bonuses nor suits a race.
obj_data make_stabbing_weapon(int weight, int bulk)
{
    obj_data weapon;
    clear_object(&weapon);
    weapon.obj_flags.type_flag = ITEM_WEAPON;
    weapon.obj_flags.value[2] = bulk;
    weapon.obj_flags.value[3] = game_types::WT_STABBING;
    weapon.obj_flags.weight = weight;
    return weapon;
}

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
    if (race_index >= EXPECTED_RACES.size()) {
        return UNUSED_RACE;
    }
    return EXPECTED_RACES[race_index];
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

// Indexed by race number, for the races the title table names; set_title() reads past that table's
// end for later numbers.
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
    static constexpr ExpectedRaceFacts unused_race_facts { 0, 0, LANG_BASIC, 1, "" };
    const std::size_t race_index = static_cast<std::size_t>(race);
    if (race_index >= EXPECTED_RACE_FACTS.size()) {
        return unused_race_facts;
    }
    return EXPECTED_RACE_FACTS[race_index];
}

// The modifiers the server adds when it rolls the abilities of a character of race, in the order
// of ExpectedRace::ability_modifiers.
std::array<int, 6> rolled_ability_modifiers(int race)
{
    // A die that always shows four rolls twelve for every ability, and the server adds one.
    constexpr double middle_of_four = 3.5 / 6;
    constexpr int dice = 6 * 4;
    constexpr int sum_of_rolls = 6 * 12;
    constexpr int unmodified_ability = 12 + 1;
    clear_test_random_values();
    for (int die = 0; die < dice; ++die) {
        push_test_random_value(middle_of_four);
    }
    // No two professions of a Wizard are equal, so only the dice are drawn.
    const owned_character character = new_character_tests::make_chosen_character(
        { race, SEX_MALE, new_character_tests::class_points("Wizard") });
    roll_abilities(character, sum_of_rolls, sum_of_rolls);
    clear_test_random_values();

    const char_ability_data& abilities = character->constabilities;
    std::array<int, 6> modifiers { abilities.str, abilities.intel, abilities.wil, abilities.dex, abilities.con,
        abilities.lea };
    for (int& modifier : modifiers) {
        modifier -= unmodified_ability;
    }
    return modifiers;
}

} // namespace

TEST(RaceTraitsOnTheServer, EveryRaceHasItsAbilityModifiers)
{
    for (int race = 0; race < MAX_RACES; ++race) {
        EXPECT_EQ(rolled_ability_modifiers(race), expected_race(race).ability_modifiers) << race;
    }
}

TEST(RaceTraitsOnTheServer, ANumberOutsideTheRacesHasNoModifiers)
{
    for (const int race : { std::numeric_limits<int>::min(), -1, MAX_RACES, MAX_RACES + 1 }) {
        EXPECT_EQ(rolled_ability_modifiers(race), (std::array<int, 6> { })) << race;
    }
}

TEST(RaceTraitsOnTheServer, ANumberOutsideTheRacesHasTheTraitsOfNoRace)
{
    owned_character character;
    character->specials2.perception = -1;
    for (const int race : { std::numeric_limits<int>::min(), -1, MAX_RACES, MAX_RACES + 1 }) {
        GET_RACE(character) = race;
        GET_SEX(character) = SEX_FEMALE;
        EXPECT_EQ(get_race_weight(character), 15000) << race;
        EXPECT_EQ(get_race_height(character), 200) << race;
        EXPECT_EQ(get_race_perception(character), 0) << race;
        EXPECT_EQ(utils::get_race_perception(*character), 0) << race;
        character->player.language = UNSPOKEN_LANGUAGE;
        recalc_skills(character);
        EXPECT_EQ(character->player.language, LANG_BASIC) << race;
    }
}

TEST(RaceTraitsOnTheServer, EveryRaceAndSexHasItsWeightAndHeight)
{
    owned_character character;
    for (int race = 0; race < MAX_RACES; ++race) {
        const ExpectedRace& expected = expected_race(race);
        for (const int sex : { SEX_NEUTRAL, SEX_MALE, SEX_FEMALE, SEX_FEMALE + 1 }) {
            GET_RACE(character) = race;
            GET_SEX(character) = sex;
            int weight = expected.weight;
            int height = expected.height;
            if (sex == SEX_FEMALE) {
                weight = expected.female_weight;
                height = expected.female_height;
            }
            EXPECT_EQ(get_race_weight(character), weight) << "race " << race << " sex " << sex;
            EXPECT_EQ(get_race_height(character), height) << "race " << race << " sex " << sex;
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
                int expected = EXPECTED_COEFFICIENTS[points];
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

TEST(ProfessionCoefficientOnTheServer, TheMacroGivesEveryRaceProfessionAndPointCountItsCoefficient)
{
    owned_character character;
    for (int race = 0; race < MAX_RACES; ++race) {
        GET_RACE(character) = race;
        EXPECT_EQ(GET_PROF_COOF(PROF_GENERAL, character), 1000) << race;
        for (int profession = PROF_MAGE; profession <= PROF_WARRIOR; ++profession) {
            for (int points = 0; points < SQUARE_ROOT_ENTRIES; ++points) {
                GET_PROF_POINTS(profession, character) = points;
                int expected = EXPECTED_COEFFICIENTS[points];
                if (race == RACE_ORC) {
                    // Two thirds, rounded up.
                    expected = (expected * 2 + 2) / 3;
                } else if (race == RACE_URUK && profession == PROF_MAGE) {
                    expected -= 100;
                }
                EXPECT_EQ(GET_PROF_COOF(profession, character), expected)
                    << "race " << race << " profession " << profession << " points " << points;
            }
        }
    }
}

TEST(ProfessionCoefficientOnTheServer, TheMacroCountsPointsOutsideTheTableAsItsNearestEnd)
{
    owned_character character;
    GET_RACE(character) = RACE_HUMAN;
    for (const int points : { 171, 200, std::numeric_limits<int>::max() }) {
        GET_PROF_POINTS(PROF_WARRIOR, character) = points;
        EXPECT_EQ(GET_PROF_COOF(PROF_WARRIOR, character), 1303) << points;
    }

    for (const int points : { -1, std::numeric_limits<int>::min() }) {
        GET_PROF_POINTS(PROF_WARRIOR, character) = points;
        EXPECT_EQ(GET_PROF_COOF(PROF_WARRIOR, character), 0) << points;
    }
}

TEST(SquareRootOnTheServer, WieldedEnergyRegenerationUsesTheExactRoot)
{
    // Each comment gives the result of the interpolated table this branch once linked instead.
    constexpr std::array<WieldedSpeed, 6> SPEEDS = { {
        { 18, 16, 50, 0, 50, 0, false, 174 }, // 173
        { 18, 16, 50, 0, 1400, 0, false, 90 }, // 89
        { 18, 16, 50, 0, 700, 3, false, 90 }, // 89
        { 18, 16, 50, 0, 2000, 5, false, 50 }, // 49
        { 18, 16, 50, 0, 275, 5, true, 136 }, // 135
        { 20, 20, 100, 100, 10, 0, false, 267 }, // 260, the most the table can give
    } };
    for (const WieldedSpeed& speed : SPEEDS) {
        owned_character character;
        GET_RACE(character) = RACE_HUMAN;
        GET_LEVEL(character) = 1;
        character->tmpabilities.str = speed.strength;
        character->tmpabilities.dex = speed.dexterity;
        character->tmpabilities.con = 10;
        character->knowledge[SKILL_ATTACK] = speed.attack_skill;
        character->knowledge[SKILL_STEALTH] = speed.stealth_skill;
        if (speed.is_two_handed) {
            SET_BIT(character->specials.affected_by, AFF_TWOHANDED);
        }

        obj_data weapon = make_stabbing_weapon(speed.weight, speed.bulk);
        character->equipment[WIELD] = &weapon;
        recalc_abilities(character);
        character->equipment[WIELD] = nullptr;

        EXPECT_EQ(GET_ENE_REGEN(character), speed.energy_regeneration)
            << "weight " << speed.weight << " bulk " << speed.bulk;
    }
}

TEST(SquareRootOnTheServer, WeaponDamageUsesTheExactRoot)
{
    // Each comment gives the result of the interpolated table this branch once linked instead.
    constexpr std::array<WeaponDamage, 4> WEAPONS = { {
        { 1, 0, 0, 0, 1350, 51 }, // 54
        { 0, 0, 0, 10, 108, 27 }, // 30
        { 20, 5, 0, 3, 1050, 89 }, // 90
        { 40, 10, 2, 5, 2300, 124 }, // 126
    } };
    for (const WeaponDamage& expected : WEAPONS) {
        obj_data weapon = make_stabbing_weapon(expected.weight, expected.bulk);
        weapon.obj_flags.level = expected.level;
        weapon.obj_flags.value[0] = expected.offensive_bonus;
        weapon.obj_flags.value[1] = expected.parry_bonus;
        EXPECT_EQ(get_weapon_damage(&weapon), expected.damage_tenths)
            << "weight " << expected.weight << " bulk " << expected.bulk;
    }
}

TEST(PlayableRacesOnTheServer, CatalogNamesEqualTheServerNames)
{
    const std::array<class_catalog::PlayableRace, 10>& races = class_catalog::playable_races();
    for (const class_catalog::PlayableRace& playable : races) {
        EXPECT_EQ(playable.name, pc_races[playable.race]) << playable.letter;
    }
}
