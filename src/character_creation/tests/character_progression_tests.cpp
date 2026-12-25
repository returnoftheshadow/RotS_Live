#include "rots/character_creation/character_progression.h"

#include "rots/character_creation/character_initializer.h"
#include "rots/character_creation/experience.h"
#include "rots/class_catalog/profession_points.h"
#include "rots/class_catalog/race_traits.h"
#include "rots/class_catalog/skill_catalog.h"
#include "rots/dice/random_source.h"
#include "rots/domain_ids/domain_ids.h"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>

namespace rots::character_creation {
namespace {

    // Deterministic random stream alternating unit samples between 0.75 and 0.625.
    class AlternatingRandomSource final : public dice::RandomSource {
    public:
        int next_int(int from, int to) override
        {
            const double sample = unit();
            return from + static_cast<int>(sample * static_cast<double>(to - from + 1));
        }

        int roll_dice(int count, int sides) override
        {
            int total = 0;
            for (int index = 0; index < count; ++index) {
                total += next_int(1, sides);
            }
            return total;
        }

        double unit() override
        {
            double value = 0.625;
            if (count % 2 == 0) {
                value = 0.75;
            }
            ++count;
            return value;
        }

        // Returns the total number of unit() draws produced so far.
        int draw_count() const { return count; }

    private:
        int count = 0; // Number of unit() draws produced so far.
    };

    // Random stream that returns a single constant sample on every draw.
    class FixedSampleRandom final : public dice::RandomSource {
    public:
        // Constructs a stream returning sample for every unit() draw.
        explicit FixedSampleRandom(double sample)
            : fixed_value(sample)
        {
        }

        int next_int(int from, int to) override
        {
            return from + static_cast<int>(fixed_value * static_cast<double>(to - from + 1));
        }

        int roll_dice(int count, int sides) override
        {
            if (sides > 0) {
                return count;
            }
            return 0;
        }

        double unit() override { return fixed_value; }

    private:
        double fixed_value = 0.0; // Constant unit sample returned by every draw.
    };

    // Creates a level-1 female human character with a 60/0/70/20 profession split.
    persistence_dto::CharacterRecord create_practised_human(AlternatingRandomSource& random)
    {
        std::string error;
        const std::optional<class_catalog::ProfessionPoints> points
            = class_catalog::ProfessionPoints::create({ 0, 60, 0, 70, 20 }, error);
        EXPECT_TRUE(points.has_value()) << error;
        const CharacterCreationDraft draft {
            "testmage",
            class_catalog::SEX_FEMALE,
            class_catalog::RACE_HUMAN,
            *points,
        };
        CharacterInitializer initializer(random);
        const outcome::Outcome<persistence_dto::InitialCharacterBundle, CreationError> bundle
            = initializer.materialize(draft, domain_ids::PersistentId { 9000001u },
                domain_ids::RoomVnum { 1101 }, 1'700'000'000, "");
        EXPECT_TRUE(static_cast<bool>(bundle));
        return bundle.value()->character;
    }

    TEST(CharacterProgression, MatchesPinnedDrawCountsAndStatsAcrossLevels)
    {
        // Expected draw count and character stats at one target level.
        struct ProgressionCase {
            int level = 0; // Target character level to advance to.
            int draws = 0; // Expected total random draws after creation and advancement.
            int experience = 0; // Expected accumulated experience points.
            int mini_level = 0; // Expected hundredths-of-a-level counter.
            int sessions = 0; // Expected unspent practice sessions.
            int mage = 0; // Expected mage profession level.
            int ranger = 0; // Expected ranger profession level.
            int warrior = 0; // Expected warrior profession level.
            int hit = 0; // Expected maximum hit points.
            int mana = 0; // Expected maximum mana points.
            int move = 0; // Expected maximum movement points.
        };
        constexpr std::array<ProgressionCase, 5> CASES = { {
            { 1, 71, 3'000, 141, 16, 1, 1, 0, 18, 64, 116 },
            { 2, 130, 6'000, 200, 22, 1, 1, 0, 22, 64, 116 },
            { 6, 554, 54'000, 600, 46, 4, 5, 2, 44, 64, 116 },
            { 30, 3'554, 1'350'000, 3'000, 190, 23, 25, 13, 182, 64, 116 },
            { class_catalog::LEVEL_IMPL, 12'304, 15'000'000, 10'000, 610, 23, 25, 13, 182, 64, 116 },
        } };

        for (const ProgressionCase& expected : CASES) {
            SCOPED_TRACE(expected.level);
            AlternatingRandomSource random;
            persistence_dto::CharacterRecord character = create_practised_human(random);
            advance_to_level(character, expected.level, random);
            character.skills[class_catalog::SKILL_TRAVELLING] = 14;
            character.skills[71] = 7; // magic missile
            character.skills[class_catalog::SKILL_STEALTH] = 9;
            const SkillKnowledge knowledge = recalculate_skills(character);
            apply_derived_maximums(character, knowledge);

            EXPECT_EQ(random.draw_count(), expected.draws);
            EXPECT_EQ(character.level, expected.level);
            EXPECT_EQ(character.points.experience, expected.experience);
            EXPECT_EQ(character.mini_level, expected.mini_level);
            EXPECT_EQ(character.max_mini_level, expected.mini_level);
            EXPECT_EQ(character.spells_to_learn, expected.sessions);
            EXPECT_EQ(character.professions[0].level, expected.mage);
            EXPECT_EQ(character.professions[1].level, 0);
            EXPECT_EQ(character.professions[2].level, expected.ranger);
            EXPECT_EQ(character.professions[3].level, expected.warrior);
            EXPECT_EQ(character.temporary_abilities.hit, expected.hit);
            EXPECT_EQ(character.temporary_abilities.mana, expected.mana);
            EXPECT_EQ(character.temporary_abilities.move, expected.move);
            EXPECT_EQ(knowledge[class_catalog::SKILL_TRAVELLING], 95);
            EXPECT_EQ(knowledge[71], 100);
            EXPECT_EQ(knowledge[class_catalog::SKILL_STEALTH], 77);
            EXPECT_EQ(character.points.gold, 275);
            EXPECT_EQ(character.rolled_abilities.hit, 10);
            EXPECT_EQ(character.rolled_abilities.mana, 40);
            EXPECT_EQ(character.rolled_abilities.move, 80);

            if (expected.level == class_catalog::LEVEL_IMPL) {
                EXPECT_EQ(character.race, class_catalog::RACE_GOD);
                EXPECT_EQ(character.full, 255);
                EXPECT_EQ(character.thirst, 255);
                EXPECT_EQ(character.drunk, 255);
            } else {
                EXPECT_EQ(character.race, class_catalog::RACE_HUMAN);
                EXPECT_EQ(character.full, 48);
                EXPECT_EQ(character.thirst, 48);
                EXPECT_EQ(character.drunk, 0);
            }
        }
    }

    TEST(CharacterProgression, AppliesDefenderBonusAndStoredOverridesToDerivedMaximums)
    {
        AlternatingRandomSource random;
        persistence_dto::CharacterRecord character = create_practised_human(random);
        advance_to_level(character, 30, random);
        character.skills[class_catalog::SKILL_TRAVELLING] = 14;
        character.skills[71] = 7;
        character.skills[class_catalog::SKILL_STEALTH] = 9;
        const SkillKnowledge knowledge = recalculate_skills(character);

        character.rolled_abilities.constitution = 25;
        character.rolled_abilities.dexterity = 20;
        character.rolled_abilities.intelligence = 22;
        character.rolled_abilities.learning = 30;
        character.rolled_abilities.mana = 300;
        character.temporary_abilities.constitution = 25;
        character.temporary_abilities.dexterity = 20;
        character.temporary_abilities.intelligence = 22;
        character.temporary_abilities.learning = 30;
        character.specialization = class_catalog::SPECIALIZATION_DEFENDER;

        const DerivedMaximums maximums = apply_derived_maximums(character, knowledge);
        EXPECT_EQ(maximums.max_hit, 279);
        EXPECT_EQ(maximums.max_mana, 375);
        EXPECT_EQ(maximums.max_move, 173);
    }

    TEST(CharacterProgression, GrantsRacialStarterSkillsAndGodLanguages)
    {
        AlternatingRandomSource random;
        persistence_dto::CharacterRecord character = create_practised_human(random);

        character.race = class_catalog::RACE_URUK_LHUTH;
        const SkillKnowledge magus_knowledge = recalculate_skills(character);
        EXPECT_EQ(magus_knowledge[class_catalog::SPELL_BLINK], 10);
        EXPECT_EQ(magus_knowledge[class_catalog::LANGUAGE_ORC], 100);

        character.race = class_catalog::RACE_BEORNING;
        const SkillKnowledge beorning_knowledge = recalculate_skills(character);
        EXPECT_EQ(beorning_knowledge[class_catalog::SKILL_NATURAL_ATTACK], 10);
        EXPECT_EQ(beorning_knowledge[class_catalog::LANGUAGE_ANIMAL], 100);

        character.race = class_catalog::RACE_GOD;
        const SkillKnowledge god_knowledge = recalculate_skills(character);
        EXPECT_EQ(god_knowledge[class_catalog::LANGUAGE_ANIMAL], 100);
        EXPECT_EQ(god_knowledge[class_catalog::LANGUAGE_HUMAN], 100);
        EXPECT_EQ(god_knowledge[class_catalog::LANGUAGE_ORC], 100);
        EXPECT_EQ(character.language, class_catalog::LANGUAGE_COMMON);

        // Existing practices are preserved rather than overwritten with 10.
        character.race = class_catalog::RACE_URUK_LHUTH;
        character.skills[class_catalog::SPELL_BLINK] = 20;
        const SkillKnowledge practised_magus = recalculate_skills(character);
        EXPECT_GT(practised_magus[class_catalog::SPELL_BLINK], 10);
        EXPECT_EQ(character.language, class_catalog::LANGUAGE_ORC);

        character.race = class_catalog::RACE_BEORNING;
        character.skills[class_catalog::SKILL_NATURAL_ATTACK] = 20;
        const SkillKnowledge practised_beorning = recalculate_skills(character);
        EXPECT_GT(practised_beorning[class_catalog::SKILL_NATURAL_ATTACK], 10);
        EXPECT_EQ(character.language, class_catalog::LANGUAGE_ANIMAL);
    }

    TEST(CharacterProgression, IgnoresTargetsAtOrBelowTheCurrentLevel)
    {
        AlternatingRandomSource random;
        persistence_dto::CharacterRecord character = create_practised_human(random);
        const int draws_after_create = random.draw_count();
        advance_to_level(character, -2, random);
        EXPECT_EQ(character.level, 1);
        EXPECT_EQ(random.draw_count(), draws_after_create);

        advance_to_level(character, 0, random);
        EXPECT_EQ(character.level, 1);
        EXPECT_EQ(random.draw_count(), draws_after_create);

        advance_to_level(character, 1, random);
        EXPECT_EQ(character.level, 1);
        EXPECT_EQ(random.draw_count(), draws_after_create);
    }

    TEST(CharacterProgression, RaisesACharacterWhoseExperienceIsFarBelowZero)
    {
        AlternatingRandomSource random;
        persistence_dto::CharacterRecord character = create_practised_human(random);
        character.points.experience = std::numeric_limits<std::int32_t>::min();
        advance_to_level(character, 2, random);
        EXPECT_EQ(character.level, 2);
        EXPECT_EQ(character.points.experience, xp_to_level(2));
    }

    TEST(CharacterProgression, StopsAtALevelWhoseExperienceDoesNotFit)
    {
        // From 1197 up, every level needs the same clamped experience.
        for (const int target_level : { 1196, 1197, 1300 }) {
            SCOPED_TRACE(target_level);
            AlternatingRandomSource random;
            persistence_dto::CharacterRecord character = create_practised_human(random);
            advance_to_level(character, target_level, random);
            EXPECT_EQ(character.level, target_level);
            EXPECT_EQ(character.points.experience, xp_to_level(target_level));
        }
    }

    TEST(CharacterProgression, CoversStatHikesHitPointGainsAndImmortalBoundary)
    {
        AlternatingRandomSource init_random;
        persistence_dto::CharacterRecord warrior = create_practised_human(init_random);
        warrior.professions = {
            { 1, 0, 0, 0 },
            { 1, 0, 0, 0 },
            { 1, 0, 0, 0 },
            { 1, 150, 150, 0 },
        };
        const int start_strength = warrior.rolled_abilities.strength;
        const int start_hit = warrior.rolled_abilities.hit;
        // 0.0 triggers stat-rise success and selects strength; 0.99 triggers base HP gain per step.
        FixedSampleRandom always_low(0.0);
        // Start at level 6 / max_mini_level 600 so level 7 triggers stat-rise without rerolling.
        warrior.level = 6;
        warrior.mini_level = 600;
        warrior.max_mini_level = 600;
        warrior.points.experience = xp_to_level(6);
        advance_to_level(warrior, 7, always_low);
        EXPECT_EQ(warrior.rolled_abilities.strength, start_strength + 1);
        EXPECT_EQ(warrior.rolled_abilities.hit, start_hit);

        FixedSampleRandom always_high(0.99);
        advance_to_level(warrior, 8, always_high);
        EXPECT_GT(warrior.rolled_abilities.hit, start_hit);

        // Immortal boundary: level 90 remains mortal; level 91 promotes to god.
        AlternatingRandomSource immortal_random;
        persistence_dto::CharacterRecord mortal = create_practised_human(immortal_random);
        advance_to_level(mortal, class_catalog::LEVEL_IMMORT - 1, immortal_random);
        EXPECT_EQ(mortal.race, class_catalog::RACE_HUMAN);
        EXPECT_EQ(mortal.full, 48);
        advance_to_level(mortal, class_catalog::LEVEL_IMMORT, immortal_random);
        EXPECT_EQ(mortal.race, class_catalog::RACE_GOD);
        EXPECT_EQ(mortal.full, 255);
        EXPECT_EQ(mortal.thirst, 255);
        EXPECT_EQ(mortal.drunk, 255);
    }

    TEST(CharacterProgression, CoversKnowledgeAndDerivedMaximumEdgeCases)
    {
        AlternatingRandomSource random;
        persistence_dto::CharacterRecord character = create_practised_human(random);

        // Warrior skill + weapon mastery synergy (slots 0..6, 9 get bonus; 7, 8 do not).
        character.skills[class_catalog::SKILL_WEAPON_MASTERY] = 8;
        const SkillKnowledge mastery_knowledge = compute_knowledge(character);
        EXPECT_GT(mastery_knowledge[1], 0); // slashing
        EXPECT_EQ(mastery_knowledge[7], 0); // natural attacks excluded
        EXPECT_EQ(mastery_knowledge[8], 0); // swimming excluded

        // Huge practice count must clamp cleanly to 100 without signed overflow.
        character.skills[1] = 1'000'000;
        const SkillKnowledge clamped = compute_knowledge(character);
        EXPECT_EQ(clamped[1], 100);

        // Derived maximums: Wood/High Elf +15 move, Beorning +50 move, HP floor 10, bodytype 2.
        const SkillKnowledge empty { };
        character.skills[class_catalog::SKILL_STEALTH] = 0;
        character.race = class_catalog::RACE_HUMAN;
        const int human_move = compute_derived_maximums(character, empty).max_move;
        character.race = class_catalog::RACE_WOOD_ELF;
        EXPECT_EQ(compute_derived_maximums(character, empty).max_move, human_move + 15);
        character.race = class_catalog::RACE_HIGH_ELF;
        EXPECT_EQ(compute_derived_maximums(character, empty).max_move, human_move + 15);
        character.race = class_catalog::RACE_BEORNING;
        EXPECT_EQ(compute_derived_maximums(character, empty).max_move, human_move + 50);

        SkillKnowledge high_stealth { };
        high_stealth[class_catalog::SKILL_STEALTH] = 250;
        character.race = class_catalog::RACE_HUMAN;
        character.level = 1;
        character.bodytype = 1;
        EXPECT_EQ(compute_derived_maximums(character, high_stealth).max_hit, 10);
        character.bodytype = 2;
        EXPECT_GT(compute_derived_maximums(character, high_stealth).max_hit, 10);
    }

} // namespace
} // namespace rots::character_creation
