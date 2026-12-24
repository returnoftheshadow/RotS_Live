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

constexpr int REROLL_MIN_SUM = 80;
constexpr int REROLL_MAX_SUM = 93;
constexpr int IMMORTAL_CONDITION_OFF = 255; // (unsigned char)-1

int profession_coeff(const persistence_dto::CharacterRecord &character, int profession) {
    if (profession == class_catalog::PROFESSION_GENERAL) {
        return 1000;
    }
    if (profession < class_catalog::PROFESSION_MAGE ||
        profession > class_catalog::PROFESSION_WARRIOR) {
        return 0;
    }
    const persistence_dto::CharacterRecord::Profession &prof = character.professions[static_cast<std::size_t>(profession - 1)];
    return class_catalog::profession_coefficient(prof.coeff, profession, character.race);
}

class_catalog::ProfessionPoints::Split
profession_split(const persistence_dto::CharacterRecord &character) {
    class_catalog::ProfessionPoints::Split split{};
    for (int prof = class_catalog::PROFESSION_MAGE; prof <= class_catalog::PROFESSION_WARRIOR;
         ++prof) {
        split[static_cast<std::size_t>(prof)] =
            character.professions[static_cast<std::size_t>(prof - 1)].points;
    }
    return split;
}

int base_ability_sum(const persistence_dto::CharacterRecord::Abilities &abilities) {
    return abilities.constitution + abilities.intelligence + abilities.will + abilities.dexterity +
           abilities.strength + abilities.learning;
}

void check_stat_increase(persistence_dto::CharacterRecord &character, dice::RandomSource &random) {
    ProfessionCoefficients coefficients{};
    for (int prof = class_catalog::PROFESSION_MAGE; prof <= class_catalog::PROFESSION_WARRIOR;
         ++prof) {
        coefficients[static_cast<std::size_t>(prof)] = profession_coeff(character, prof);
    }

    persistence_dto::CharacterRecord::Abilities &base = character.rolled_abilities;
    persistence_dto::CharacterRecord::Abilities &current = character.temporary_abilities;
    const RaisedAbility raised = roll_stat_rise(random, character.level, base_ability_sum(base),
                                                character.race, coefficients);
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

int spent_practice_count(const persistence_dto::CharacterRecord &character) {
    int total = 0;
    for (const std::int32_t value : character.skills) {
        total += value;
    }
    return total;
}

void update_available_practice_sessions(persistence_dto::CharacterRecord &character) {
    const int max_practices =
        earned_practice_sessions(character.level, character.rolled_abilities.learning);
    character.spells_to_learn = max_practices - spent_practice_count(character);
}

void apply_naked_stats(persistence_dto::CharacterRecord &character,
                       const DerivedMaximums &maximums) {
    character.points.energy_regen = maximums.energy_regen;
    character.raw_perception = maximums.perception;
    character.perception = maximums.perception;
    character.points.willpower = maximums.willpower;
}

void advance_level(persistence_dto::CharacterRecord &character, const SkillKnowledge &knowledge,
                   DerivedMaximums &in_out_max, dice::RandomSource &random) {
    if (character.level >= class_catalog::LEVEL_IMMORT) {
        character.drunk = IMMORTAL_CONDITION_OFF;
        character.full = IMMORTAL_CONDITION_OFF;
        character.thirst = IMMORTAL_CONDITION_OFF;
        character.race = class_catalog::RACE_GOD;
    }

    if (character.level > 5 && character.max_mini_level < 600) {
        ++character.rerolls;
        const BaseAbilities rolled = roll_base_abilities(
            random, profession_split(character), character.race, {REROLL_MIN_SUM, REROLL_MAX_SUM});
        character.rolled_abilities.strength = rolled.strength;
        character.rolled_abilities.intelligence = rolled.intelligence;
        character.rolled_abilities.will = rolled.will;
        character.rolled_abilities.dexterity = rolled.dexterity;
        character.rolled_abilities.constitution = rolled.constitution;
        character.rolled_abilities.learning = rolled.learning;

        in_out_max = compute_derived_maximums(character, knowledge);
        character.temporary_abilities.strength = rolled.strength;
        character.temporary_abilities.intelligence = rolled.intelligence;
        character.temporary_abilities.will = rolled.will;
        character.temporary_abilities.dexterity = rolled.dexterity;
        character.temporary_abilities.constitution = rolled.constitution;
        character.temporary_abilities.learning = rolled.learning;
        character.temporary_abilities.hit = in_out_max.max_hit;
        character.temporary_abilities.mana = in_out_max.max_mana;
        character.temporary_abilities.move = in_out_max.max_move;
        apply_naked_stats(character, in_out_max);
    }

    if (character.max_mini_level < character.mini_level) {
        check_stat_increase(character, random);
    }

    update_available_practice_sessions(character);
}

} // namespace

void advance_to_level(persistence_dto::CharacterRecord &in_out_character, int target_level,
                      dice::RandomSource &random) {
    if (target_level <= 0 || target_level < in_out_character.level) {
        return;
    }
    const int experience_needed = xp_to_level(target_level) - in_out_character.points.experience;
    if (experience_needed <= 0) {
        return;
    }

    const SkillKnowledge empty_knowledge{};
    DerivedMaximums current_max = compute_derived_maximums(in_out_character, empty_knowledge);
    bool is_altered = false;

    const std::int64_t experience = static_cast<std::int64_t>(in_out_character.points.experience) +
                                    static_cast<std::int64_t>(experience_needed);
    in_out_character.points.experience = static_cast<std::int32_t>(
        std::min<std::int64_t>(experience, std::numeric_limits<std::int32_t>::max()));
    for (std::int64_t temp_mini = in_out_character.mini_level;
         temp_mini * temp_mini * 3 / 20 <= in_out_character.points.experience; ++temp_mini) {
        if (temp_mini <= in_out_character.mini_level) {
            continue;
        }

        const int next_mini = ++in_out_character.mini_level;
        if (in_out_character.max_mini_level < in_out_character.mini_level) {
            if (random.unit() >= HIT_POINT_DRAW) {
                ++in_out_character.rolled_abilities.hit;
            }
        }

        if (xp_to_level(in_out_character.level + 1) <= in_out_character.points.experience) {
            ++in_out_character.level;
            advance_level(in_out_character, empty_knowledge, current_max, random);
        }

        for (int prof = class_catalog::PROFESSION_MAGE; prof <= class_catalog::PROFESSION_WARRIOR;
             ++prof) {
            persistence_dto::CharacterRecord::Profession &entry = in_out_character.professions[static_cast<std::size_t>(prof - 1)];
            const int coeff = profession_coeff(in_out_character, prof);
            if (next_mini * coeff >= 100000 * (entry.level + 1) &&
                coeff * class_catalog::LEVEL_MAX >= 1000 * (entry.level + 1)) {
                ++entry.level;
                if (prof == class_catalog::PROFESSION_MAGE) {
                    current_max.max_mana += 2;
                }
            }
        }

        in_out_character.max_mini_level =
            std::max(in_out_character.max_mini_level, in_out_character.mini_level);
        in_out_character.mini_level = static_cast<std::int32_t>(temp_mini);
        is_altered = true;
    }

    if (is_altered) {
        const int hp_lack = current_max.max_hit - in_out_character.temporary_abilities.hit;
        current_max = apply_derived_maximums(in_out_character, empty_knowledge);
        in_out_character.temporary_abilities.hit =
            std::max(in_out_character.temporary_abilities.hit, current_max.max_hit - hp_lack);
    }
}

SkillKnowledge compute_knowledge(const persistence_dto::CharacterRecord &character) {
    SkillKnowledge knowledge{};
    const auto practices = [&character](std::size_t slot) -> int {
        return slot < character.skills.size() ? character.skills[slot] : 0;
    };

    for (std::size_t slot = 1; slot < class_catalog::MAX_SKILLS; ++slot) {
        const int skill = static_cast<int>(slot);
        const class_catalog::SkillEntry *entry = class_catalog::skill_at(skill);
        if (entry == nullptr) {
            continue;
        }

        PracticedSkill practiced;
        practiced.skill = skill;
        practiced.practices = practices(slot);
        practiced.mastery_practices =
            practices(static_cast<std::size_t>(class_catalog::SKILL_WEAPON_MASTERY));
        practiced.profession = entry->profession;
        practiced.level = entry->level;
        practiced.difficulty = entry->learn_diff;
        practiced.coefficient = profession_coeff(character, entry->profession);

        knowledge[slot] = knowledge_percent(practiced);
        if (is_native_language(character.race, skill)) {
            knowledge[slot] = FULL_KNOWLEDGE;
        } else if (knowledge[slot] == 0) {
            knowledge[slot] = starter_knowledge(character.race, skill);
        }
    }
    return knowledge;
}

SkillKnowledge recalculate_skills(persistence_dto::CharacterRecord &in_out_character) {
    in_out_character.language = class_catalog::spoken_language(in_out_character.race);
    return compute_knowledge(in_out_character);
}

DerivedMaximums compute_derived_maximums(const persistence_dto::CharacterRecord &character,
                                         const SkillKnowledge &knowledge) {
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
        sources.stealth_knowledge =
            knowledge[static_cast<std::size_t>(class_catalog::SKILL_STEALTH)];
    }
    sources.travelling_knowledge =
        knowledge[static_cast<std::size_t>(class_catalog::SKILL_TRAVELLING)];
    sources.is_defender = character.specialization == class_catalog::SPECIALIZATION_DEFENDER;
    sources.points = profession_split(character);
    const MaximumPools maximums = maximum_pools(sources);

    return {
        maximums.hit,
        maximums.mana,
        maximums.move,
        60 + 5 * character.temporary_abilities.dexterity,
        class_catalog::base_perception(character.race) + mystic_level * 2,
        mystic_level + character.temporary_abilities.will,
    };
}

DerivedMaximums apply_derived_maximums(persistence_dto::CharacterRecord &in_out_character,
                                       const SkillKnowledge &knowledge) {
    const DerivedMaximums maximums = compute_derived_maximums(in_out_character, knowledge);
    in_out_character.temporary_abilities.hit =
        std::min(in_out_character.temporary_abilities.hit, maximums.max_hit);
    in_out_character.temporary_abilities.mana =
        std::min(in_out_character.temporary_abilities.mana, maximums.max_mana);
    in_out_character.temporary_abilities.move =
        std::min(in_out_character.temporary_abilities.move, maximums.max_move);
    apply_naked_stats(in_out_character, maximums);
    return maximums;
}

} // namespace rots::character_creation
