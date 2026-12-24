#include "../db.h"
#include "../limits.h"
#include "../owned_character.h"
#include "../structs.h"
#include "../utils.h"

#include <gtest/gtest.h>

#include <cstdlib>
#include <cstring>

namespace {

TEST(CapExpGain, LeavesAnAwardBelowTheCapAlone)
{
    EXPECT_EQ(100, cap_exp_gain(100));
}

TEST(CapExpGain, ClampsAnAwardAboveTheCap)
{
    EXPECT_EQ(7000, cap_exp_gain(12000));
}

TEST(CapExpGain, LeavesTheCapItselfAlone)
{
    EXPECT_EQ(7000, cap_exp_gain(7000));
}

// Starting value for all base stats; low enough that level-ups above 6 roll for a stat gain.
constexpr int STARTING_STAT = 10;
// Learning not divisible by LEA_PRAC_FACTOR so per-level subtraction drifts from recounting.
constexpr int LOSS_LEARNING = 11;
// Practice sessions already spent before level loss, to verify recounting accounts for them.
constexpr int SPENT_SESSIONS = 4;
// Maximum RNG seeds tried when searching for a gain that raises learning (~14% of stat raises).
constexpr unsigned int MAX_SEED = 500;
// Baseline practice sessions granted to every character (matches free_pracs in char_utils.cpp).
constexpr int FREE_SESSIONS = 10;

// Count of "+1 learn" exploit log records captured by the active ScopedLearningRecordCount.
int learning_record_count = 0;

// Test exploit-log callback that counts "+1 learn" stat records instead of writing to disk.
void count_learning_records(char_data&, const exploit_record& record)
{
    if (record.type == EXPLOIT_STAT && std::strcmp(record.chVictimName, "+1 learn") == 0) {
        ++learning_record_count;
    }
}

// Captures "+1 learn" exploit records into learning_record_count for the current scope.
class ScopedLearningRecordCount {
public:
    ScopedLearningRecordCount()
    {
        learning_record_count = 0;
        set_exploit_record_writer_for_testing(count_learning_records);
    }

    ~ScopedLearningRecordCount() { set_exploit_record_writer_for_testing(nullptr); }

    ScopedLearningRecordCount(const ScopedLearningRecordCount&) = delete;
    ScopedLearningRecordCount& operator=(const ScopedLearningRecordCount&) = delete;
};

// Captures a single XP gain's effect on rolled learning, "+1 learn" logs, and practice sessions.
struct LevelUpOutcome {
    // Rolled learning before the XP gain.
    int starting_learning = 0;
    // Rolled learning after the XP gain.
    int final_learning = 0;
    // Number of "+1 learn" exploit records logged during the XP gain.
    int learning_records = 0;
    // Available practice sessions immediately after gain_exp_regardless() returns.
    int sessions_after_gain = 0;
    // Available practice sessions after an explicit recount (as happens on next login).
    int sessions_after_recount = 0;
};

// Initializes 'character' as a human player who just reached 'level' (exact XP threshold,
// mini-level and max mini-level at level * 100), with all six core stats set to 'stat' and
// practice sessions synced.
void prepare_player(char_data& character, int level, int stat)
{
    character.player.name = str_dup("Learner");
    character.player.level = level;
    character.player.race = RACE_HUMAN;
    GET_EXP(&character) = xp_to_level(level);
    GET_MINI_LEVEL(&character) = level * 100;
    GET_MAX_MINI_LEVEL(&character) = level * 100;
    for (char_ability_data* abilities : { &character.constabilities, &character.abilities, &character.tmpabilities }) {
        abilities->str = stat;
        abilities->intel = stat;
        abilities->wil = stat;
        abilities->dex = stat;
        abilities->con = stat;
        abilities->lea = stat;
    }
    character.update_available_practice_sessions();
}

// Runs a single XP gain from 'starting_level' to 'target_level' on a fresh player with 0 spent
// sessions, seeding the RNG with std::srand(seed).
LevelUpOutcome gain_levels(unsigned int seed, int starting_level, int target_level)
{
    owned_character character;
    prepare_player(*character, starting_level, STARTING_STAT);

    LevelUpOutcome outcome;
    outcome.starting_learning = character->constabilities.lea;

    ScopedLearningRecordCount record_count;
    std::srand(seed);
    gain_exp_regardless(character, xp_to_level(target_level) - GET_EXP(character.get()));

    outcome.final_learning = character->constabilities.lea;
    outcome.learning_records = learning_record_count;
    outcome.sessions_after_gain = character->specials2.spells_to_learn;
    character->update_available_practice_sessions();
    outcome.sessions_after_recount = character->specials2.spells_to_learn;
    return outcome;
}

// Searches RNG seeds 1..MAX_SEED for the first gain that increases learning (returning the last
// attempt if none does), so the tests do not depend on a platform-specific rand() sequence.
LevelUpOutcome gain_levels_raising_learning(int starting_level, int target_level)
{
    LevelUpOutcome outcome;
    for (unsigned int seed = 1; seed <= MAX_SEED; ++seed) {
        outcome = gain_levels(seed, starting_level, target_level);
        if (outcome.final_learning > outcome.starting_learning) {
            break;
        }
    }

    return outcome;
}

// Returns total practice sessions earned at 'level' with rolled 'learning'.
int unspent_sessions(int level, int learning)
{
    return level * PRACS_PER_LEVEL + level * learning / LEA_PRAC_FACTOR + FREE_SESSIONS;
}

// A +1 learning gain on level-up must update available practice sessions immediately rather than
// waiting for the next level-up or login.
TEST(GainExpRegardless, CountsALearningPointFromALevelUpInThePracticeSessionsAtOnce)
{
    // At level 7, raising learning from 10 to 11 adds 1 bonus session (14 -> 15).
    const LevelUpOutcome outcome = gain_levels_raising_learning(6, 7);

    ASSERT_EQ(outcome.final_learning, outcome.starting_learning + 1)
        << "no seed up to " << MAX_SEED << " raised learning on reaching level 7";
    EXPECT_EQ(outcome.learning_records, 1);
    EXPECT_EQ(outcome.sessions_after_gain, unspent_sessions(7, outcome.final_learning));
    EXPECT_EQ(outcome.sessions_after_recount, unspent_sessions(7, outcome.final_learning));
    EXPECT_EQ(outcome.sessions_after_gain, outcome.sessions_after_recount);
}

// Multi-level XP gains (such as a large kill or wizard advance) must include every learning point
// gained along the way in the resulting practice session count.
TEST(GainExpRegardless, CountsLearningFromASeveralLevelGainInThePracticeSessions)
{
    // At level 10, each point of learning adds 2 bonus sessions (10 / 5).
    const LevelUpOutcome outcome = gain_levels_raising_learning(7, 10);

    ASSERT_GT(outcome.final_learning, outcome.starting_learning)
        << "no seed up to " << MAX_SEED << " raised learning between levels 7 and 10";
    EXPECT_EQ(outcome.learning_records, outcome.final_learning - outcome.starting_learning);
    EXPECT_EQ(outcome.sessions_after_gain, unspent_sessions(10, outcome.final_learning));
    EXPECT_EQ(outcome.sessions_after_recount, unspent_sessions(10, outcome.final_learning));
    EXPECT_EQ(outcome.sessions_after_gain, outcome.sessions_after_recount);
}

// Losing a level must recompute available practice sessions from the new level minus spent
// sessions, rather than subtracting a fixed per-level amount.
TEST(GainExpRegardless, RecountsTheSessionsEarnedAtTheLevelLeftAfterALoss)
{
    owned_character character;
    prepare_player(*character, 10, LOSS_LEARNING);
    character->skills[1] = SPENT_SESSIONS;
    character->update_available_practice_sessions();

    gain_exp_regardless(character, xp_to_level(9) - GET_EXP(character.get()));

    ASSERT_EQ(GET_LEVEL(character.get()), 9);
    // Level 10 earns 62 and level 9 earns 56; subtracting 3 + 11 / 5 = 5 leaves 1 extra.
    EXPECT_EQ(character->specials2.spells_to_learn, unspent_sessions(9, LOSS_LEARNING) - SPENT_SESSIONS);
}

} // namespace
