#include "rots/character_creation/character_progression.h"

#include "rots/character_creation/ability_rolls.h"
#include "rots/character_creation/experience.h"
#include "rots/character_creation/maximum_pools.h"
#include "rots/character_creation/practice_sessions.h"
#include "rots/character_creation/skill_knowledge.h"
#include "rots/character_creation/stat_rise.h"
#include "rots/class_catalog/profession_coefficient.h"
#include "rots/class_catalog/profession_points.h"
#include "rots/class_catalog/race_traits.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace rots::character_creation {
namespace {

    // Inclusive bounds on the six-ability roll sum during the level-6 ability reroll.
    constexpr int REROLL_MIN_SUM = 80;
    constexpr int REROLL_MAX_SUM = 93;

    // Sentinel value disabling hunger, thirst, and drunkenness for immortals.
    constexpr int IMMORTAL_CONDITION_OFF = 255;

    // Returns the character's effective coefficient for profession (1000 for general, 0 if invalid).
    int effective_profession_coefficient(
        const persistence_dto::CharacterRecord& character, int profession)
    {
        if (profession == class_catalog::PROFESSION_GENERAL) {
            return 1000;
        }

        if (profession < class_catalog::PROFESSION_MAGE
            || profession > class_catalog::PROFESSION_WARRIOR) {
            return 0;
        }
        const persistence_dto::CharacterRecord::Profession& entry
            = character.professions[static_cast<std::size_t>(profession - 1)];
        return class_catalog::profession_coefficient(entry.coeff, profession, character.race);
    }

    // Extracts the character's four profession point counts into a ProfessionPoints::Split.
    class_catalog::ProfessionPoints::Split profession_split(
        const persistence_dto::CharacterRecord& character)
    {
        class_catalog::ProfessionPoints::Split split { };
        for (int profession = class_catalog::PROFESSION_MAGE;
            profession <= class_catalog::PROFESSION_WARRIOR; ++profession) {
            split[static_cast<std::size_t>(profession)]
                = character.professions[static_cast<std::size_t>(profession - 1)].points;
        }
        return split;
    }

    // Returns the sum of all six ability scores in abilities.
    int base_ability_sum(const persistence_dto::CharacterRecord::Abilities& abilities)
    {
        return abilities.constitution + abilities.intelligence + abilities.will
            + abilities.dexterity + abilities.strength + abilities.learning;
    }

    // Rolls for a level-up permanent ability increase and applies any gain to rolled and temporary
    // abilities on in_out_character.
    void check_stat_increase(
        persistence_dto::CharacterRecord& in_out_character, dice::RandomSource& random)
    {
        ProfessionCoefficients coefficients { };
        for (int profession = class_catalog::PROFESSION_MAGE;
            profession <= class_catalog::PROFESSION_WARRIOR; ++profession) {
            coefficients[static_cast<std::size_t>(profession)]
                = effective_profession_coefficient(in_out_character, profession);
        }

        persistence_dto::CharacterRecord::Abilities& base = in_out_character.rolled_abilities;
        persistence_dto::CharacterRecord::Abilities& current = in_out_character.temporary_abilities;
        const int ability_sum = base_ability_sum(base);
        const RaisedAbility raised = roll_stat_rise(
            random, in_out_character.level, ability_sum, in_out_character.race, coefficients);
        switch (raised) {
        case RaisedAbility::NONE:
            break;
        case RaisedAbility::STRENGTH:
            ++base.strength;
            ++current.strength;
            break;
        case RaisedAbility::DEXTERITY:
            ++base.dexterity;
            ++current.dexterity;
            break;
        case RaisedAbility::WILL:
            ++base.will;
            ++current.will;
            break;
        case RaisedAbility::INTELLIGENCE:
            ++base.intelligence;
            ++current.intelligence;
            break;
        case RaisedAbility::CONSTITUTION:
            ++base.constitution;
            ++current.constitution;
            break;
        case RaisedAbility::LEARNING:
            ++base.learning;
            ++current.learning;
            break;
        }
    }

    // Returns the total number of practice sessions already spent across all skill slots.
    int spent_practice_count(const persistence_dto::CharacterRecord& character)
    {
        int total = 0;
        for (const std::int32_t value : character.skills) {
            total += value;
        }
        return total;
    }

    // Recomputes unspent practice sessions on in_out_character from level, learning, and spent skills.
    void update_available_practice_sessions(persistence_dto::CharacterRecord& in_out_character)
    {
        const int earned_sessions = earned_practice_sessions(
            in_out_character.level, in_out_character.rolled_abilities.learning);
        const int spent_sessions = spent_practice_count(in_out_character);
        in_out_character.spells_to_learn = earned_sessions - spent_sessions;
    }

    // Writes energy regeneration, perception, and willpower from maximums onto out_character.
    void apply_naked_stats(
        persistence_dto::CharacterRecord& out_character, const DerivedMaximums& maximums)
    {
        out_character.points.energy_regen = maximums.energy_regen;
        out_character.raw_perception = maximums.perception;
        out_character.perception = maximums.perception;
        out_character.points.willpower = maximums.willpower;
    }

    // Processes a whole-level gain on in_out_character: immortal promotion, the one-time level-6
    // ability reroll, stat-rise roll, and practice-session recalculation.
    void advance_level(persistence_dto::CharacterRecord& in_out_character,
        const SkillKnowledge& knowledge, DerivedMaximums& in_out_maximums,
        dice::RandomSource& random)
    {
        if (in_out_character.level >= class_catalog::LEVEL_IMMORT) {
            in_out_character.drunk = IMMORTAL_CONDITION_OFF;
            in_out_character.full = IMMORTAL_CONDITION_OFF;
            in_out_character.thirst = IMMORTAL_CONDITION_OFF;
            in_out_character.race = class_catalog::RACE_GOD;
        }

        if (in_out_character.level > 5 && in_out_character.max_mini_level < 600) {
            ++in_out_character.rerolls;
            const class_catalog::ProfessionPoints::Split split = profession_split(in_out_character);
            const BaseAbilities rolled = roll_base_abilities(
                random, split, in_out_character.race, { REROLL_MIN_SUM, REROLL_MAX_SUM });
            in_out_character.rolled_abilities.strength = rolled.strength;
            in_out_character.rolled_abilities.intelligence = rolled.intelligence;
            in_out_character.rolled_abilities.will = rolled.will;
            in_out_character.rolled_abilities.dexterity = rolled.dexterity;
            in_out_character.rolled_abilities.constitution = rolled.constitution;
            in_out_character.rolled_abilities.learning = rolled.learning;

            in_out_maximums = compute_derived_maximums(in_out_character, knowledge);
            in_out_character.temporary_abilities.strength = rolled.strength;
            in_out_character.temporary_abilities.intelligence = rolled.intelligence;
            in_out_character.temporary_abilities.will = rolled.will;
            in_out_character.temporary_abilities.dexterity = rolled.dexterity;
            in_out_character.temporary_abilities.constitution = rolled.constitution;
            in_out_character.temporary_abilities.learning = rolled.learning;
            in_out_character.temporary_abilities.hit = in_out_maximums.max_hit;
            in_out_character.temporary_abilities.mana = in_out_maximums.max_mana;
            in_out_character.temporary_abilities.move = in_out_maximums.max_move;
            apply_naked_stats(in_out_character, in_out_maximums);
        }

        if (in_out_character.max_mini_level < in_out_character.mini_level) {
            check_stat_increase(in_out_character, random);
        }

        update_available_practice_sessions(in_out_character);
    }

} // namespace

// Steps through each mini-level up to target_level's experience threshold, drawing in order for
// lucky base hit points, the level-6 ability reroll, stat rises, and profession-level gains.
void advance_to_level(persistence_dto::CharacterRecord& in_out_character, int target_level,
    dice::RandomSource& random)
{
    if (target_level <= 0 || target_level < in_out_character.level) {
        return;
    }
    const int target_experience = xp_to_level(target_level);
    const int experience_needed = target_experience - in_out_character.points.experience;
    if (experience_needed <= 0) {
        return;
    }

    const SkillKnowledge empty_knowledge { };
    DerivedMaximums current_maximums
        = compute_derived_maximums(in_out_character, empty_knowledge);
    bool is_altered = false;

    const std::int64_t experience = static_cast<std::int64_t>(in_out_character.points.experience)
        + static_cast<std::int64_t>(experience_needed);
    constexpr std::int64_t MAX_EXPERIENCE = std::numeric_limits<std::int32_t>::max();
    const std::int64_t clamped_experience = std::min<std::int64_t>(experience, MAX_EXPERIENCE);
    in_out_character.points.experience = static_cast<std::int32_t>(clamped_experience);
    for (std::int64_t candidate_mini_level = in_out_character.mini_level;
        candidate_mini_level * candidate_mini_level * 3 / 20 <= in_out_character.points.experience;
        ++candidate_mini_level) {
        if (candidate_mini_level <= in_out_character.mini_level) {
            continue;
        }

        const int next_mini = ++in_out_character.mini_level;
        if (in_out_character.max_mini_level < in_out_character.mini_level) {
            if (random.unit() >= HIT_POINT_DRAW) {
                ++in_out_character.rolled_abilities.hit;
            }
        }

        const int next_level_experience = xp_to_level(in_out_character.level + 1);
        if (next_level_experience <= in_out_character.points.experience) {
            ++in_out_character.level;
            advance_level(in_out_character, empty_knowledge, current_maximums, random);
        }

        for (int profession = class_catalog::PROFESSION_MAGE;
            profession <= class_catalog::PROFESSION_WARRIOR; ++profession) {
            persistence_dto::CharacterRecord::Profession& entry
                = in_out_character.professions[static_cast<std::size_t>(profession - 1)];
            const int coefficient = effective_profession_coefficient(in_out_character, profession);
            const bool reached_mini_threshold = next_mini * coefficient >= 100000 * (entry.level + 1);
            const bool within_level_cap
                = coefficient * class_catalog::LEVEL_MAX >= 1000 * (entry.level + 1);
            if (reached_mini_threshold && within_level_cap) {
                ++entry.level;
                if (profession == class_catalog::PROFESSION_MAGE) {
                    current_maximums.max_mana += 2;
                }
            }
        }

        in_out_character.max_mini_level
            = std::max(in_out_character.max_mini_level, in_out_character.mini_level);
        in_out_character.mini_level = static_cast<std::int32_t>(candidate_mini_level);
        is_altered = true;
    }

    if (is_altered) {
        const int missing_hit_points
            = current_maximums.max_hit - in_out_character.temporary_abilities.hit;
        current_maximums = apply_derived_maximums(in_out_character, empty_knowledge);
        in_out_character.temporary_abilities.hit = std::max(
            in_out_character.temporary_abilities.hit, current_maximums.max_hit - missing_hit_points);
    }
}

// Combines practiced counts, profession coefficients, native racial languages, and racial starter
// skills for every defined skill slot.
SkillKnowledge compute_knowledge(const persistence_dto::CharacterRecord& character)
{
    SkillKnowledge knowledge { };
    const auto practices = [&character](std::size_t slot) -> int {
        if (slot < character.skills.size()) {
            return character.skills[slot];
        }
        return 0;
    };

    for (std::size_t slot = 1; slot < class_catalog::MAX_SKILLS; ++slot) {
        const int skill = static_cast<int>(slot);
        const class_catalog::SkillEntry* const entry = class_catalog::skill_at(skill);
        if (entry == nullptr) {
            continue;
        }

        PracticedSkill practiced;
        practiced.skill = skill;
        practiced.practices = practices(slot);
        practiced.mastery_practices
            = practices(static_cast<std::size_t>(class_catalog::SKILL_WEAPON_MASTERY));
        practiced.profession = entry->profession;
        practiced.level = entry->level;
        practiced.difficulty = entry->learn_diff;
        practiced.coefficient = effective_profession_coefficient(character, entry->profession);

        knowledge[slot] = knowledge_percent(practiced);
        if (is_native_language(character.race, skill)) {
            knowledge[slot] = FULL_KNOWLEDGE;
        } else if (knowledge[slot] == 0) {
            knowledge[slot] = starter_knowledge(character.race, skill);
        }
    }
    return knowledge;
}

SkillKnowledge recalculate_skills(persistence_dto::CharacterRecord& in_out_character)
{
    in_out_character.language = class_catalog::spoken_language(in_out_character.race);
    return compute_knowledge(in_out_character);
}

DerivedMaximums compute_derived_maximums(
    const persistence_dto::CharacterRecord& character, const SkillKnowledge& knowledge)
{
    const auto profession_level = [&character](int profession) -> int {
        return character.professions[static_cast<std::size_t>(profession - 1)].level;
    };
    const int mystic_level = profession_level(class_catalog::PROFESSION_MYSTIC);

    PoolSources sources;
    sources.race = character.race;
    sources.level = character.level;
    sources.mini_level = character.mini_level;
    sources.constitution = character.temporary_abilities.constitution;
    sources.intelligence = character.temporary_abilities.intelligence;
    sources.will = character.temporary_abilities.will;
    sources.base_hit = character.rolled_abilities.hit;
    sources.base_mana = character.rolled_abilities.mana;
    sources.base_move = character.rolled_abilities.move;
    sources.mage_level = profession_level(class_catalog::PROFESSION_MAGE);
    sources.ranger_level = profession_level(class_catalog::PROFESSION_RANGER);
    // The server hides stealth, but not travelling, from body type 2.
    if (character.bodytype != 2) {
        sources.stealth_knowledge
            = knowledge[static_cast<std::size_t>(class_catalog::SKILL_STEALTH)];
    }
    sources.travelling_knowledge
        = knowledge[static_cast<std::size_t>(class_catalog::SKILL_TRAVELLING)];
    sources.is_defender = character.specialization == class_catalog::SPECIALIZATION_DEFENDER;
    sources.points = profession_split(character);
    const MaximumPools maximums = maximum_pools(sources);
    const int perception = class_catalog::base_perception(character.race) + mystic_level * 2;

    return {
        maximums.hit,
        maximums.mana,
        maximums.move,
        60 + 5 * character.temporary_abilities.dexterity,
        perception,
        mystic_level + character.temporary_abilities.will,
    };
}

DerivedMaximums apply_derived_maximums(
    persistence_dto::CharacterRecord& in_out_character, const SkillKnowledge& knowledge)
{
    const DerivedMaximums maximums = compute_derived_maximums(in_out_character, knowledge);
    in_out_character.temporary_abilities.hit
        = std::min(in_out_character.temporary_abilities.hit, maximums.max_hit);
    in_out_character.temporary_abilities.mana
        = std::min(in_out_character.temporary_abilities.mana, maximums.max_mana);
    in_out_character.temporary_abilities.move
        = std::min(in_out_character.temporary_abilities.move, maximums.max_move);
    apply_naked_stats(in_out_character, maximums);
    return maximums;
}

} // namespace rots::character_creation
