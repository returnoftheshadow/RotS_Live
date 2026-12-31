// Pins the knowledge recalc_skills stores for each practised skill, language and racial skill.

#include "owned_character.h"
#include "scoped_global.h"
#include "spells.h"
#include "structs.h"
#include "utils.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <string_view>

extern struct skill_data skills[];
void recalc_skills(struct char_data* character);

namespace {

// Slots whose skill also gains from weapon mastery: 1 to 6, and 9.
bool gains_from_mastery(int skill)
{
    return skill < 10 && skill != 7 && skill != 8;
}

// The rule written out a second time, wrapping as the server's 32-bit arithmetic does. Keep it
// independent of the component the server calls.
int expected_knowledge(const char_data* character, int skill)
{
    int practices = character->skills[skill] * 20;
    if (gains_from_mastery(skill)) {
        practices += character->skills[SKILL_WEAPONS] * 20 * 3 / 8;
    }

    const skill_data& entry = skills[skill];
    const int difficulty = entry.learn_diff == 0 ? 10 : entry.learn_diff;
    int strength = 1000;
    if (entry.type != PROF_WARRIOR) {
        const int coefficient = GET_PROF_COOF(entry.type, character);
        strength = coefficient - entry.level * (1000 - coefficient) / 30;
        if (entry.level < 20) {
            strength = strength * (80 + entry.level) / 100 + 200 - entry.level * 10;
        }
        strength = std::min(1000, strength);
    }

    const int missing = 1000 - practices * strength * 10 / (difficulty * 100);
    if (missing < 0) {
        return 100;
    }
    const std::uint32_t squared = static_cast<std::uint32_t>(missing) * static_cast<std::uint32_t>(missing);
    return static_cast<byte>((10000 - static_cast<std::int32_t>(squared) / 100) / 99);
}

// Returns the knowledge of skill after practices sessions in it, with points in every profession.
int knowledge_on_server(int race, int skill, int practices, int points)
{
    const owned_character character;
    GET_RACE(character) = race;
    for (int profession = PROF_MAGE; profession <= PROF_WARRIOR; ++profession) {
        GET_PROF_POINTS(profession, character) = points;
    }
    character->skills[skill] = static_cast<byte>(practices);
    recalc_skills(character);
    return character->knowledge[skill];
}

} // namespace

TEST(SkillKnowledgeOnTheServer, FollowsTheRuleForEverySkillPracticeAndCoefficient)
{
    constexpr std::array<int, 10> POINTS = { 0, 1, 2, 5, 9, 20, 40, 80, 100, 170 };
    const owned_character character;
    // An Uruk-hai's mage coefficient falls below zero.
    for (const int race : { RACE_UNDEAD, RACE_ORC, RACE_URUK }) {
        GET_RACE(character) = race;
        for (const int points : POINTS) {
            for (int profession = PROF_MAGE; profession <= PROF_WARRIOR; ++profession) {
                GET_PROF_POINTS(profession, character) = points;
            }

            for (int practices = 0; practices <= 255; ++practices) {
                // A different number per slot, mastery included.
                for (int skill = 0; skill < MAX_SKILLS; ++skill) {
                    character->skills[skill] = static_cast<byte>(practices + skill);
                }
                recalc_skills(character);
                for (int skill = 1; skill < MAX_SKILLS; ++skill) {
                    const bool is_language = skill >= LANG_ANIMAL && skill <= LANG_ORC;
                    const int knowledge = is_language && skill == character->player.language
                        ? 100
                        : expected_knowledge(character, skill);
                    ASSERT_EQ(character->knowledge[skill], knowledge)
                        << "race " << race << " points " << points << " skill " << skill << " practices "
                        << static_cast<int>(character->skills[skill]);
                }
            }
        }
    }
}

TEST(SkillKnowledgeOnTheServer, WrapsBelowZeroIntoAByte)
{
    EXPECT_EQ(knowledge_on_server(RACE_HUMAN, SKILL_TRAVELLING, 14, 0), 251);
    EXPECT_EQ(knowledge_on_server(RACE_HUMAN, SKILL_TRAVELLING, 14, 70), 95);
    EXPECT_EQ(knowledge_on_server(RACE_HUMAN, SKILL_TRAVELLING, 0, 0), 0);
}

// The squared shortfall no longer fits 32 bits from 227 sessions up.
TEST(SkillKnowledgeOnTheServer, WrapsAnOverflowingSquare)
{
    int shift = 0;
    while (std::string_view(skills[shift].name) != "shift") {
        ++shift;
        ASSERT_LT(shift, MAX_SKILLS);
    }
    EXPECT_EQ(knowledge_on_server(RACE_HUMAN, shift, 226, 0), 54);
    EXPECT_EQ(knowledge_on_server(RACE_HUMAN, shift, 227, 0), 145);
}

TEST(SkillKnowledgeOnTheServer, GivesASkillWithoutADifficultyTen)
{
    constexpr int UNUSED_SKILL = 200;
    const rots_tests::ScopedGlobal<int> no_difficulty(skills[UNUSED_SKILL].learn_diff, 0);
    EXPECT_EQ(knowledge_on_server(RACE_HUMAN, UNUSED_SKILL, 3, 0), 84);
    EXPECT_EQ(skills[UNUSED_SKILL].learn_diff, 10);
}

TEST(SkillKnowledgeOnTheServer, RacesKnowTheirLanguageAndTheirOwnSkill)
{
    // The knowledge of one race's languages and racial skills.
    struct Case {
        int race; // RACE_ number.
        int animal; // Knowledge of the animal language.
        int human; // Knowledge of the human language.
        int orc; // Knowledge of the orc language.
        int blink; // Knowledge of blink.
        int natural_attack; // Knowledge of natural attacks.
    };
    constexpr std::array<Case, 7> CASES = { {
        { RACE_GOD, 100, 100, 100, 0, 0 },
        { RACE_HUMAN, 0, 100, 0, 0, 0 },
        { RACE_BEORNING, 100, 0, 0, 0, 10 },
        { RACE_MAGUS, 0, 0, 100, 10, 0 },
        { RACE_URUK, 0, 0, 100, 0, 0 },
        { RACE_EASTERLING, 0, 0, 0, 0, 0 },
        { 21, 0, 0, 0, 0, 0 },
    } };
    for (const Case& expected : CASES) {
        const owned_character character;
        GET_RACE(character) = expected.race;
        recalc_skills(character);
        EXPECT_EQ(character->knowledge[LANG_ANIMAL], expected.animal) << expected.race;
        EXPECT_EQ(character->knowledge[LANG_HUMAN], expected.human) << expected.race;
        EXPECT_EQ(character->knowledge[LANG_ORC], expected.orc) << expected.race;
        EXPECT_EQ(character->knowledge[SPELL_BLINK], expected.blink) << expected.race;
        EXPECT_EQ(character->knowledge[SKILL_NATURAL_ATTACK], expected.natural_attack) << expected.race;
    }
}

// The racial skills are a player's only; a mob of the race gets just its language.
TEST(SkillKnowledgeOnTheServer, MobsGetNoRacialSkill)
{
    for (const int race : { RACE_MAGUS, RACE_BEORNING }) {
        const owned_character character;
        GET_RACE(character) = race;
        SET_BIT(character->specials2.act, MOB_ISNPC);
        recalc_skills(character);
        REMOVE_BIT(character->specials2.act, MOB_ISNPC);
        EXPECT_EQ(character->knowledge[SPELL_BLINK], 0) << race;
        EXPECT_EQ(character->knowledge[SKILL_NATURAL_ATTACK], 0) << race;
        EXPECT_EQ(character->knowledge[character->player.language], 100) << race;
    }
}
