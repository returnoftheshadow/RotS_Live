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

// Every base stat of the levelling character: low enough that each level-up above 6 raises one.
constexpr int STARTING_STAT = 10;
// Seeds tried for a gain that raises learning; about one stat raise in seven is learning.
constexpr unsigned int MAX_SEED = 500;
// Practice sessions every character has on top of those its level and learning give.
constexpr int FREE_SESSIONS = 10;

// The "+1 learn" stat records written since the last ScopedLearningRecordCount began.
int learning_record_count = 0;

// Exploit writer for the tests: counts learning records instead of writing a file.
void count_learning_records(char_data&, const exploit_record& record)
{
    if (record.type == EXPLOIT_STAT && std::strcmp(record.chVictimName, "+1 learn") == 0) {
        ++learning_record_count;
    }
}

// Sends exploit records to count_learning_records for the life of the scope.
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

// What one experience gain did to a character's learning and practice sessions.
struct LevelUpOutcome {
    // The character's base learning before the gain.
    int starting_learning = 0;
    // The character's base learning after the gain.
    int final_learning = 0;
    // The "+1 learn" stat records the gain wrote.
    int learning_records = 0;
    // The practice sessions left after the gain.
    int sessions_after_gain = 0;
    // The practice sessions a fresh count gives after the gain, as the next login does.
    int sessions_after_recount = 0;
};

// Makes a human player who has just reached 'starting_level' for the first time and has spent
// no practice sessions, seeds the random stream with 'seed', and gives the player the experience
// for 'target_level' in one gain, as a kill or a wizard's advance does.
LevelUpOutcome gain_levels(unsigned int seed, int starting_level, int target_level)
{
    owned_character character;
    character->player.name = str_dup("Learner");
    character->player.level = starting_level;
    character->player.race = RACE_HUMAN;
    GET_EXP(character.get()) = xp_to_level(starting_level);
    GET_MINI_LEVEL(character.get()) = starting_level * 100;
    GET_MAX_MINI_LEVEL(character.get()) = starting_level * 100;
    for (char_ability_data* abilities : { &character->constabilities, &character->abilities, &character->tmpabilities }) {
        abilities->str = STARTING_STAT;
        abilities->intel = STARTING_STAT;
        abilities->wil = STARTING_STAT;
        abilities->dex = STARTING_STAT;
        abilities->con = STARTING_STAT;
        abilities->lea = STARTING_STAT;
    }
    character->update_available_practice_sessions();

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

// Returns the outcome of the first seed whose gain raises learning, or of seed MAX_SEED if none
// does. Searching keeps the tests independent of the standard library's rand() sequence.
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

// The practice sessions of a character at 'level' with 'learning' who has spent none.
int unspent_sessions(int level, int learning)
{
    return level * PRACS_PER_LEVEL + level * learning / LEA_PRAC_FACTOR + FREE_SESSIONS;
}

// Legacy pin: a learning point from a level-up is left out of the sessions until the next level
// or login.
TEST(GainExpRegardless, LeavesALearningPointFromALevelUpOutOfThePracticeSessions)
{
    // At level 7 one point of learning is worth a session: 7 * 10 / 5 = 14, 7 * 11 / 5 = 15.
    const LevelUpOutcome outcome = gain_levels_raising_learning(6, 7);

    ASSERT_EQ(outcome.final_learning, outcome.starting_learning + 1)
        << "no seed up to " << MAX_SEED << " raised learning on reaching level 7";
    EXPECT_EQ(outcome.learning_records, 1);
    EXPECT_EQ(outcome.sessions_after_gain, unspent_sessions(7, outcome.starting_learning));
    EXPECT_EQ(outcome.sessions_after_recount, unspent_sessions(7, outcome.final_learning));
    EXPECT_LT(outcome.sessions_after_gain, outcome.sessions_after_recount);
}

// Legacy pin: in a gain of several levels, the learning gained on the way is left out of the
// sessions.
TEST(GainExpRegardless, LeavesLearningFromASeveralLevelGainOutOfThePracticeSessions)
{
    // At level 10 each point of learning is worth two sessions.
    const LevelUpOutcome outcome = gain_levels_raising_learning(7, 10);

    ASSERT_GT(outcome.final_learning, outcome.starting_learning)
        << "no seed up to " << MAX_SEED << " raised learning between levels 7 and 10";
    EXPECT_EQ(outcome.learning_records, outcome.final_learning - outcome.starting_learning);
    EXPECT_EQ(outcome.sessions_after_gain, unspent_sessions(10, outcome.starting_learning));
    EXPECT_EQ(outcome.sessions_after_recount, unspent_sessions(10, outcome.final_learning));
    EXPECT_LT(outcome.sessions_after_gain, outcome.sessions_after_recount);
}

} // namespace
