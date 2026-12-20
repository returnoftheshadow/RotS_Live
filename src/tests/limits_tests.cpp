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
// Learning of the character that loses a level: 11 / 5 rounds down, so a fixed take loses a session.
constexpr int LOSS_LEARNING = 11;
// Practice sessions the character that loses a level has spent.
constexpr int SPENT_SESSIONS = 4;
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

// Makes 'character' a human player named Learner who has just reached 'level' for the first time,
// with every base stat at 'stat' and the practice sessions a fresh count gives.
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

// Makes a player who has just reached 'starting_level' and has spent no practice sessions, seeds
// the random stream with 'seed', and gives the player the experience for 'target_level' in one
// gain, as a kill or a wizard's advance does.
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

// #701 made a level-up's learning point count at once; before it, the sessions waited for the
// next level or login.
TEST(GainExpRegardless, CountsALearningPointFromALevelUpInThePracticeSessionsAtOnce)
{
    // At level 7 one point of learning is worth a session: 7 * 10 / 5 = 14, 7 * 11 / 5 = 15.
    const LevelUpOutcome outcome = gain_levels_raising_learning(6, 7);

    ASSERT_EQ(outcome.final_learning, outcome.starting_learning + 1)
        << "no seed up to " << MAX_SEED << " raised learning on reaching level 7";
    EXPECT_EQ(outcome.learning_records, 1);
    EXPECT_EQ(outcome.sessions_after_gain, unspent_sessions(7, outcome.final_learning));
    EXPECT_EQ(outcome.sessions_after_recount, unspent_sessions(7, outcome.final_learning));
    EXPECT_EQ(outcome.sessions_after_gain, outcome.sessions_after_recount);
}

TEST(GainExpRegardless, CountsLearningFromASeveralLevelGainInThePracticeSessions)
{
    // At level 10 each point of learning is worth two sessions.
    const LevelUpOutcome outcome = gain_levels_raising_learning(7, 10);

    ASSERT_GT(outcome.final_learning, outcome.starting_learning)
        << "no seed up to " << MAX_SEED << " raised learning between levels 7 and 10";
    EXPECT_EQ(outcome.learning_records, outcome.final_learning - outcome.starting_learning);
    EXPECT_EQ(outcome.sessions_after_gain, unspent_sessions(10, outcome.final_learning));
    EXPECT_EQ(outcome.sessions_after_recount, unspent_sessions(10, outcome.final_learning));
    EXPECT_EQ(outcome.sessions_after_gain, outcome.sessions_after_recount);
}

// Legacy pin: losing a level takes a fixed number of sessions, which leaves more than a fresh
// count of the sessions earned at the lower level.
TEST(GainExpRegardless, TakesAFixedNumberOfSessionsForALostLevel)
{
    owned_character character;
    prepare_player(*character, 10, LOSS_LEARNING);
    character->skills[1] = SPENT_SESSIONS;
    character->update_available_practice_sessions();

    gain_exp_regardless(character, xp_to_level(9) - GET_EXP(character.get()));

    ASSERT_EQ(GET_LEVEL(character.get()), 9);
    const int sessions_after_loss = character->specials2.spells_to_learn;
    character->update_available_practice_sessions();
    // Level 10 earns 62 sessions and level 9 earns 56, but the loss takes only 3 + 11 / 5 = 5.
    EXPECT_EQ(sessions_after_loss, unspent_sessions(10, LOSS_LEARNING) - SPENT_SESSIONS - 5);
    EXPECT_EQ(character->specials2.spells_to_learn, unspent_sessions(9, LOSS_LEARNING) - SPENT_SESSIONS);
    EXPECT_GT(sessions_after_loss, character->specials2.spells_to_learn);
}

} // namespace
