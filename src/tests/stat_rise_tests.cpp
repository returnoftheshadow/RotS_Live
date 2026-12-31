// Pins when a level-up raises a base ability: the draws made, the ability chosen, and what the
// player and the exploit record are told.

#include "db.h"
#include "interpre.h"
#include "limits.h"
#include "owned_character.h"
#include "profs.h"
#include "structs.h"
#include "utils.h"

#include "draw_script.h"
#include "scoped_empty_player_table.h"
#include "server_new_character.h"
#include "test_connection.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <ostream>
#include <string>
#include <string_view>
#include <vector>

namespace {

using new_character_tests::make_split;
using rots::class_catalog::ProfessionPoints;
using rots_tests::DrawScript;

// Abilities by the order the second draw tries them.
constexpr int NOTHING = -1;
constexpr int STRENGTH = 0;
constexpr int DEXTERITY = 1;
constexpr int WILL = 2;
constexpr int INTELLIGENCE = 3;
constexpr int CONSTITUTION = 4;
constexpr int LEARNING = 5;
constexpr int ABILITY_COUNT = 6;

// The stat records written since the last run began.
std::vector<std::string> stat_records;

void collect_stat_record(char_data&, const exploit_record& record)
{
    if (record.type == EXPLOIT_STAT) {
        stat_records.push_back(record.chVictimName);
    }
}

// Collects stat records instead of writing exploits for the life of the scope.
class ScopedStatRecords {
public:
    ScopedStatRecords()
    {
        stat_records.clear();
        set_exploit_record_writer_for_testing(collect_stat_record);
    }

    ~ScopedStatRecords() { set_exploit_record_writer_for_testing(nullptr); }

    ScopedStatRecords(const ScopedStatRecords&) = delete;
    ScopedStatRecords& operator=(const ScopedStatRecords&) = delete;
};

// Keeps the server's log out of the test output for the life of the scope.
class ScopedQuietLog {
public:
    ScopedQuietLog() { testing::internal::CaptureStderr(); }
    ~ScopedQuietLog() { testing::internal::GetCapturedStderr(); }

    ScopedQuietLog(const ScopedQuietLog&) = delete;
    ScopedQuietLog& operator=(const ScopedQuietLog&) = delete;
};

// A player about to finish a level.
struct RiseCase {
    int race = RACE_HUMAN; // RACE_ number.
    int level = 10; // The level just reached.
    std::array<int, ABILITY_COUNT> base { 12, 12, 12, 12, 12, 12 }; // Base abilities in draw order.
    ProfessionPoints::Split points { }; // Points per profession.
};

std::ostream& operator<<(std::ostream& out, const RiseCase& player)
{
    out << "race " << player.race << " level " << player.level << " base";
    for (const int ability : player.base) {
        out << " " << ability;
    }
    return out << " points " << player.points[1] << "/" << player.points[2] << "/" << player.points[3] << "/"
               << player.points[4];
}

// What a level-up did to the base abilities.
struct RiseResult {
    int raised = NOTHING; // The ability that rose by one.
    bool current_rose_too = false; // Whether the current ability rose with it.
    bool used_all_draws = false; // Whether exactly the scripted draws were made.
    std::string output; // What the player saw.
};

std::array<int, ABILITY_COUNT> in_draw_order(const char_ability_data& abilities)
{
    return { abilities.str, abilities.dex, abilities.wil, abilities.intel, abilities.con, abilities.lea };
}

void set_abilities(char_ability_data& abilities, const std::array<int, ABILITY_COUNT>& values)
{
    abilities.str = static_cast<signed char>(values[STRENGTH]);
    abilities.dex = static_cast<signed char>(values[DEXTERITY]);
    abilities.wil = static_cast<signed char>(values[WILL]);
    abilities.intel = static_cast<signed char>(values[INTELLIGENCE]);
    abilities.con = static_cast<signed char>(values[CONSTITUTION]);
    abilities.lea = static_cast<signed char>(values[LEARNING]);
}

// Runs the level-up with these results of number(0, 99), in order.
RiseResult level_up(const RiseCase& player, const std::vector<int>& draws)
{
    const owned_character character;
    character->player.name = login_tests::copy_for_game(new_character_tests::CHARACTER_NAME);
    GET_RACE(character) = player.race;
    GET_LEVEL(character) = player.level;
    // Past 600 a level-up no longer rerolls; below the current mini-level it may raise an ability.
    GET_MAX_MINI_LEVEL(character) = 900;
    GET_MINI_LEVEL(character) = 901;
    set_abilities(character->constabilities, player.base);
    set_abilities(character->tmpabilities, player.base);
    for (int profession = PROF_MAGE; profession <= PROF_WARRIOR; ++profession) {
        GET_PROF_POINTS(profession, character) = player.points[profession];
    }

    // A player who is playing sees the message; one the player table lacks is not saved.
    const login_tests::ScopedEmptyPlayerTable no_players;
    login_tests::TestConnection connection(CON_PLYNG);
    character->desc = &connection.descriptor();
    DrawScript script;
    for (const int draw : draws) {
        script.add_integer(draw, 0, 99);
    }
    script.finish();
    advance_level(character);
    character->desc = nullptr;

    RiseResult result;
    result.used_all_draws = static_cast<bool>(DrawScript::used_up());
    result.output = connection.output();
    const std::array<int, ABILITY_COUNT> base = in_draw_order(character->constabilities);
    const std::array<int, ABILITY_COUNT> current = in_draw_order(character->tmpabilities);
    for (int ability = 0; ability < ABILITY_COUNT; ++ability) {
        if (base[ability] == player.base[ability]) {
            continue;
        }
        EXPECT_EQ(result.raised, NOTHING) << "two abilities rose";
        EXPECT_EQ(base[ability], player.base[ability] + 1);
        result.raised = ability;
        result.current_rose_too = current[ability] == base[ability];
    }
    return result;
}

// The highest first draw that still raises an ability, for a base sum without the race's
// modifiers. A sum above 99 raises nothing and draws nothing.
int expected_highest_success(int ability_sum)
{
    const int from_shortfall = (99 - ability_sum) * 3 / 2;
    if (ability_sum > 97) {
        return from_shortfall + 7;
    }
    if (ability_sum > 96) {
        return from_shortfall + 10;
    }
    if (ability_sum > 95) {
        return from_shortfall + 13;
    }
    if (ability_sum > 93) {
        return from_shortfall + 16;
    }
    if (ability_sum > 91) {
        return from_shortfall + 19;
    }
    if (ability_sum > 86) {
        return from_shortfall + 22;
    }
    return from_shortfall + 25;
}

// Returns the ability the second draw picks: 14 chances each, and 16 more shared by the abilities
// of the strongest professions.
int expected_ability(const char_data* character, int second_draw)
{
    constexpr std::array<int, 4> PROFESSIONS = { PROF_WARRIOR, PROF_RANGER, PROF_CLERIC, PROF_MAGE };
    int highest = GET_PROF_COOF(PROF_MAGE, character);
    for (const int profession : PROFESSIONS) {
        highest = std::max(highest, GET_PROF_COOF(profession, character));
    }
    const std::ptrdiff_t strongest_count = std::count_if(PROFESSIONS.begin(), PROFESSIONS.end(),
        [&](int profession) -> bool { return GET_PROF_COOF(profession, character) == highest; });

    int chances = 0;
    for (int ability = 0; ability < ABILITY_COUNT; ++ability) {
        chances += 14;
        if (ability < 4 && GET_PROF_COOF(PROFESSIONS[ability], character) == highest) {
            chances += 16 / static_cast<int>(strongest_count);
        }
        if (second_draw < chances) {
            return ability;
        }
    }
    return NOTHING;
}

} // namespace

TEST(StatRiseOnTheServer, EachAbilityHasItsMessageAndRecord)
{
    // One outcome of the second draw.
    struct Case {
        int second_draw; // The result of the second draw.
        int raised; // The ability it raises.
        std::string_view message; // What the player sees.
        std::string_view record; // What the exploit record holds.
    };
    // All professions tie, so each of the first four abilities has 18 chances.
    constexpr std::array<Case, 6> CASES = { {
        { 17, STRENGTH, "Great strength flows through you!", "+1 str" },
        { 35, DEXTERITY, "Your hands feel quicker!", "+1 dex" },
        { 53, WILL, "You feel your mental resolve harden!", "+1 will" },
        { 71, INTELLIGENCE, "Your intelligence has improved!", "+1 int" },
        { 85, CONSTITUTION, "You feel much more health!", "+1 con" },
        { 99, LEARNING, "You seem more learned!", "+1 learn" },
    } };
    const ScopedStatRecords records;
    RiseCase player;
    player.points = make_split(37, 37, 37, 37);
    const ScopedQuietLog quiet_log;
    for (const Case& expected : CASES) {
        stat_records.clear();
        const RiseResult result = level_up(player, { 0, expected.second_draw });
        EXPECT_EQ(result.raised, expected.raised);
        EXPECT_TRUE(result.current_rose_too) << expected.message;
        EXPECT_TRUE(result.used_all_draws) << expected.message;
        EXPECT_NE(result.output.find(expected.message), std::string::npos) << result.output;
        EXPECT_EQ(stat_records, std::vector<std::string> { std::string(expected.record) });
    }
}

TEST(StatRiseOnTheServer, FirstDrawDependsOnTheAbilitySumWithoutTheRace)
{
    // A race and the sum of its modifiers.
    struct RaceSum {
        int race; // RACE_ number.
        int modifiers; // Sum of the race's modifiers.
    };
    constexpr std::array<RaceSum, 4> RACES = { { { RACE_HUMAN, 0 }, { RACE_ORC, -14 }, { RACE_OLOGHAI, -6 },
        { RACE_MAGUS, -6 } } };
    const ScopedStatRecords records;
    const ScopedQuietLog quiet_log;
    for (const RaceSum& race : RACES) {
        for (int ability_sum = 60; ability_sum <= 102; ++ability_sum) {
            RiseCase player;
            player.race = race.race;
            player.points = make_split(0, 0, 0, 150);
            player.base = { 10, 10, 10, 10, 10, ability_sum + race.modifiers - 50 };
            if (ability_sum > 99) {
                const RiseResult result = level_up(player, { });
                EXPECT_EQ(result.raised, NOTHING) << player;
                EXPECT_TRUE(result.used_all_draws) << player;
                continue;
            }

            const int highest_success = std::min(99, expected_highest_success(ability_sum));
            const RiseResult success = level_up(player, { highest_success, 0 });
            EXPECT_EQ(success.raised, STRENGTH) << player;
            EXPECT_TRUE(success.used_all_draws) << player;
            if (highest_success < 99) {
                const RiseResult failure = level_up(player, { highest_success + 1 });
                EXPECT_EQ(failure.raised, NOTHING) << player;
                EXPECT_TRUE(failure.used_all_draws) << player;
            }
        }
    }
}

TEST(StatRiseOnTheServer, SecondDrawFavoursTheStrongestProfessions)
{
    const std::array<ProfessionPoints::Split, 9> splits = { make_split(150, 0, 0, 0), make_split(0, 150, 0, 0),
        make_split(0, 0, 150, 0), make_split(0, 0, 0, 150), make_split(50, 50, 0, 0), make_split(50, 50, 50, 0),
        make_split(37, 37, 37, 37), make_split(0, 0, 0, 0), make_split(20, 13, 5, 5) };
    const ScopedStatRecords records;
    const ScopedQuietLog quiet_log;
    // An Uruk-hai's mage coefficient is 100 lower, so its ties differ.
    for (const int race : { RACE_HUMAN, RACE_ORC, RACE_URUK }) {
        for (const ProfessionPoints::Split& split : splits) {
            RiseCase player;
            player.race = race;
            player.points = split;
            const owned_character character;
            GET_RACE(character) = race;
            for (int profession = PROF_MAGE; profession <= PROF_WARRIOR; ++profession) {
                GET_PROF_POINTS(profession, character) = split[profession];
            }
            for (int second_draw = 0; second_draw <= 99; ++second_draw) {
                const RiseResult result = level_up(player, { 0, second_draw });
                ASSERT_EQ(result.raised, expected_ability(character, second_draw)) << player << " draw " << second_draw;
                ASSERT_TRUE(result.used_all_draws) << player << " draw " << second_draw;
            }
        }
    }
}

TEST(StatRiseOnTheServer, NothingIsDrawnUpToLevelSix)
{
    const ScopedStatRecords records;
    RiseCase player;
    const ScopedQuietLog quiet_log;
    for (const int level : { 5, 6 }) {
        player.level = level;
        const RiseResult result = level_up(player, { });
        EXPECT_EQ(result.raised, NOTHING) << level;
        EXPECT_TRUE(result.used_all_draws) << level;
    }
    player.level = 7;
    EXPECT_EQ(level_up(player, { 0, 0 }).raised, STRENGTH);
}

TEST(ExperienceOnTheServer, GrowsWithTheSquareOfTheLevel)
{
    for (int level = -10; level <= 1196; ++level) {
        ASSERT_EQ(xp_to_level(level), level * level * 1500) << level;
    }
    EXPECT_EQ(xp_to_level(-1), 1500);
    EXPECT_EQ(xp_to_level(30), 1350000);
    EXPECT_EQ(xp_to_level(1196), 2145624000);
}
