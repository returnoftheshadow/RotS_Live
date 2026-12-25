#include "rots/character_creation/skill_knowledge.h"

#include "rots/class_catalog/profession_points.h"
#include "rots/class_catalog/race_traits.h"
#include "rots/class_catalog/skill_catalog.h"

#include <gtest/gtest.h>

#include <array>

namespace rots::character_creation {
namespace {

    // The numbers of travelling, a level 6 ranger skill of difficulty 30.
    PracticedSkill make_travelling(int practices, int coefficient)
    {
        PracticedSkill practiced;
        practiced.skill = class_catalog::SKILL_TRAVELLING;
        practiced.practices = practices;
        practiced.profession = class_catalog::PROFESSION_RANGER;
        const class_catalog::SkillEntry* const entry
            = class_catalog::skill_at(class_catalog::SKILL_TRAVELLING);
        practiced.level = entry->level;
        practiced.difficulty = entry->learn_diff;
        practiced.coefficient = coefficient;
        return practiced;
    }

    // Builds a warrior PracticedSkill with the given slot, practice count, and difficulty.
    PracticedSkill make_warrior_skill(int skill, int practices, int difficulty)
    {
        PracticedSkill practiced;
        practiced.skill = skill;
        practiced.practices = practices;
        practiced.profession = class_catalog::PROFESSION_WARRIOR;
        practiced.difficulty = difficulty;
        return practiced;
    }

    // Returns knowledge_percent for a warrior skill with the given parameters.
    int warrior_knowledge(int skill, int practices, int difficulty)
    {
        const PracticedSkill practiced = make_warrior_skill(skill, practices, difficulty);
        return knowledge_percent(practiced);
    }

    // Returns knowledge_percent for travelling with the given practice count and coefficient.
    int travelling_knowledge(int practices, int coefficient)
    {
        const PracticedSkill practiced = make_travelling(practices, coefficient);
        return knowledge_percent(practiced);
    }

    TEST(SkillKnowledge, GrowsFastestAtFirstAndStopsAtFull)
    {
        EXPECT_EQ(warrior_knowledge(11, 0, 30), 0);
        EXPECT_EQ(warrior_knowledge(11, 1, 30), 12);
        EXPECT_EQ(warrior_knowledge(11, 7, 30), 72);
        EXPECT_EQ(warrior_knowledge(11, 15, 30), 101);
        EXPECT_EQ(warrior_knowledge(11, 16, 30), FULL_KNOWLEDGE);
        EXPECT_EQ(warrior_knowledge(11, 1'000'000, 30), FULL_KNOWLEDGE);
    }

    TEST(SkillKnowledge, WrapsBelowZeroIntoOneByte)
    {
        EXPECT_EQ(travelling_knowledge(14, 836), 95);
        EXPECT_EQ(travelling_knowledge(14, 0), 251);
    }

    // The square of what is missing passes 32 bits between these two.
    TEST(SkillKnowledge, WrapsTheSquareAsTheServerDoes)
    {
        PracticedSkill practiced;
        practiced.skill = 70;
        practiced.profession = class_catalog::PROFESSION_MYSTIC;
        practiced.level = 30;
        practiced.difficulty = 10;
        practiced.practices = 226;
        EXPECT_EQ(knowledge_percent(practiced), 54);
        practiced.practices = 227;
        EXPECT_EQ(knowledge_percent(practiced), 145);
    }

    TEST(SkillKnowledge, WeaponMasteryTeachesTheWeaponSkillsOnly)
    {
        for (int skill = 1; skill <= 12; ++skill) {
            PracticedSkill practiced = make_warrior_skill(skill, 0, 30);
            practiced.mastery_practices = 8;
            const bool is_weapon_skill = skill <= 6 || skill == 9;
            EXPECT_EQ(knowledge_percent(practiced) > 0, is_weapon_skill) << skill;
        }
    }

    TEST(SkillKnowledge, AMissingDifficultyCountsAsTen)
    {
        const int with_default = warrior_knowledge(11, 3, 0);
        const int with_ten = warrior_knowledge(11, 3, 10);
        EXPECT_EQ(with_default, with_ten);
    }

    TEST(SkillKnowledge, RacesKnowTheirLanguage)
    {
        EXPECT_TRUE(is_native_language(class_catalog::RACE_ORC, class_catalog::LANGUAGE_ORC));
        EXPECT_FALSE(is_native_language(class_catalog::RACE_ORC, class_catalog::LANGUAGE_HUMAN));
        constexpr std::array<int, 3> LANGUAGES = { class_catalog::LANGUAGE_ANIMAL,
            class_catalog::LANGUAGE_HUMAN, class_catalog::LANGUAGE_ORC };
        for (const int language : LANGUAGES) {
            EXPECT_TRUE(is_native_language(class_catalog::RACE_GOD, language)) << language;
            EXPECT_FALSE(is_native_language(class_catalog::RACE_TROLL, language)) << language;
        }
        // The common language is no skill, and neighbours of the languages are no languages.
        constexpr std::array<int, 3> NON_LANGUAGES = { class_catalog::LANGUAGE_COMMON, 120, 124 };
        for (const int skill : NON_LANGUAGES) {
            EXPECT_FALSE(is_native_language(class_catalog::RACE_TROLL, skill)) << skill;
            EXPECT_FALSE(is_native_language(class_catalog::RACE_GOD, skill)) << skill;
        }
    }

    TEST(SkillKnowledge, TwoRacesStartWithASkill)
    {
        using class_catalog::SKILL_NATURAL_ATTACK;
        using class_catalog::SPELL_BLINK;
        EXPECT_EQ(starter_knowledge(class_catalog::RACE_URUK_LHUTH, SPELL_BLINK), 10);
        EXPECT_EQ(starter_knowledge(class_catalog::RACE_URUK_LHUTH, SKILL_NATURAL_ATTACK), 0);
        EXPECT_EQ(starter_knowledge(class_catalog::RACE_BEORNING, SKILL_NATURAL_ATTACK), 10);
        EXPECT_EQ(starter_knowledge(class_catalog::RACE_BEORNING, SPELL_BLINK), 0);
        EXPECT_EQ(starter_knowledge(class_catalog::RACE_HUMAN, SPELL_BLINK), 0);
    }

} // namespace
} // namespace rots::character_creation
