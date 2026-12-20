#include "rots/character_creation/character_progression.h"

#include "rots/character_creation/ability_rolls.h"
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

constexpr int MAX_STATSUM = 99;
constexpr int REROLL_MIN_SUM = 80;
constexpr int REROLL_MAX_SUM = 93;
constexpr int STAT_HIKE_BASE_CHANCE = 14;
constexpr int STAT_HIKE_LEFTOVER_POINTS = 16;
constexpr int IMMORTAL_CONDITION_OFF = 255; // (unsigned char)-1
constexpr int FREE_PRACTICES = 10;
constexpr int PRACTICES_PER_LEVEL = 3;
constexpr int LEARNING_PER_PRACTICE = 5;
constexpr double HIT_POINT_CHANCE_THRESHOLD = 0.98;

int profession_coeff(const persistence_dto::CharacterRecord &character, int profession) {
    if (profession == class_catalog::PROFESSION_GENERAL) {
        return 1000;
    }
    if (profession < class_catalog::PROFESSION_MAGE ||
        profession > class_catalog::PROFESSION_WARRIOR) {
        return 0;
    }
    const auto &prof = character.professions[static_cast<std::size_t>(profession - 1)];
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

int statsum_probability_modifier(int current_statsum) {
    if (current_statsum > 97) {
        return 7;
    }
    if (current_statsum > 96) {
        return 10;
    }
    if (current_statsum > 95) {
        return 13;
    }
    if (current_statsum > 93) {
        return 16;
    }
    if (current_statsum > 91) {
        return 19;
    }
    if (current_statsum > 86) {
        return 22;
    }
    return 25;
}

int hike_bonus(const persistence_dto::CharacterRecord &character, int profession) {
    const int target_coeff = profession_coeff(character, profession);
    int tied_count = 0;
    for (int prof = class_catalog::PROFESSION_MAGE; prof <= class_catalog::PROFESSION_WARRIOR;
         ++prof) {
        const int candidate = profession_coeff(character, prof);
        if (candidate > target_coeff) {
            return 0;
        }
        if (candidate == target_coeff) {
            ++tied_count;
        }
    }
    return tied_count > 0 ? STAT_HIKE_LEFTOVER_POINTS / tied_count : 0;
}

void check_stat_increase(persistence_dto::CharacterRecord &character, dice::RandomSource &random) {
    if (character.level <= 6) {
        return;
    }

    const int statsum = base_ability_sum(character.rolled_abilities) -
                        class_catalog::ability_modifiers(character.race).total();
    if (statsum > MAX_STATSUM) {
        return;
    }

    const int statsum_roll = random.next_int(0, 99);
    const int target_number =
        (MAX_STATSUM - statsum) * 3 / 2 + statsum_probability_modifier(statsum);
    if (statsum_roll > target_number) {
        return;
    }

    int roll = random.next_int(0, 99);

    roll -= STAT_HIKE_BASE_CHANCE + hike_bonus(character, class_catalog::PROFESSION_WARRIOR);
    if (roll < 0) {
        ++character.rolled_abilities.strength;
        ++character.temporary_abilities.strength;
        return;
    }

    roll -= STAT_HIKE_BASE_CHANCE + hike_bonus(character, class_catalog::PROFESSION_RANGER);
    if (roll < 0) {
        ++character.rolled_abilities.dexterity;
        ++character.temporary_abilities.dexterity;
        return;
    }

    roll -= STAT_HIKE_BASE_CHANCE + hike_bonus(character, class_catalog::PROFESSION_MYSTIC);
    if (roll < 0) {
        ++character.rolled_abilities.will;
        ++character.temporary_abilities.will;
        return;
    }

    roll -= STAT_HIKE_BASE_CHANCE + hike_bonus(character, class_catalog::PROFESSION_MAGE);
    if (roll < 0) {
        ++character.rolled_abilities.intelligence;
        ++character.temporary_abilities.intelligence;
        return;
    }

    roll -= STAT_HIKE_BASE_CHANCE;
    if (roll < 0) {
        ++character.rolled_abilities.constitution;
        ++character.temporary_abilities.constitution;
        return;
    }

    roll -= STAT_HIKE_BASE_CHANCE;
    if (roll < 0) {
        ++character.rolled_abilities.learning;
        ++character.temporary_abilities.learning;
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
        character.level * PRACTICES_PER_LEVEL +
        character.level * character.rolled_abilities.learning / LEARNING_PER_PRACTICE +
        FREE_PRACTICES;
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

int xp_to_level(int level) {
    if (level <= 0) {
        return 0;
    }
    constexpr int MAX_XP_LEVEL = 1196; // 1196^2 * 1500 = 2,145,624,000 <= INT32_MAX.
    if (level > MAX_XP_LEVEL) {
        return std::numeric_limits<int>::max();
    }
    return level * level * 1500;
}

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
            if (random.unit() >= HIT_POINT_CHANCE_THRESHOLD) {
                ++in_out_character.rolled_abilities.hit;
            }
        }

        if (xp_to_level(in_out_character.level + 1) <= in_out_character.points.experience) {
            ++in_out_character.level;
            advance_level(in_out_character, empty_knowledge, current_max, random);
        }

        for (int prof = class_catalog::PROFESSION_MAGE; prof <= class_catalog::PROFESSION_WARRIOR;
             ++prof) {
            auto &entry = in_out_character.professions[static_cast<std::size_t>(prof - 1)];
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
    const auto skill_value = [&character](std::size_t slot) -> int {
        return slot < character.skills.size() ? character.skills[slot] : 0;
    };

    for (std::size_t skill_no = 1; skill_no < class_catalog::MAX_SKILLS; ++skill_no) {
        const class_catalog::SkillEntry *entry =
            class_catalog::skill_at(static_cast<int>(skill_no));
        if (entry == nullptr) {
            continue;
        }

        std::int64_t pracs_used = static_cast<std::int64_t>(skill_value(skill_no)) * 20;
        if (skill_no < 10 && skill_no != 8 && skill_no != 7) {
            pracs_used += static_cast<std::int64_t>(skill_value(
                              static_cast<std::size_t>(class_catalog::SKILL_WEAPON_MASTERY))) *
                          20 * 3 / 8;
        }

        const std::int64_t difficulty = entry->learn_diff > 0 ? entry->learn_diff : 10;
        const int skill_level = entry->level;
        if (entry->profession != class_catalog::PROFESSION_WARRIOR) {
            const int coeff = profession_coeff(character, entry->profession);
            int scaled = coeff - skill_level * (1000 - coeff) / 30;
            if (skill_level < 20) {
                scaled = scaled * (80 + skill_level) / 100 + 200 - skill_level * 10;
            }
            scaled = std::min(1000, scaled);
            pracs_used = pracs_used * static_cast<std::int64_t>(scaled) * 10;
        } else {
            pracs_used = pracs_used * 10000;
        }

        const std::int64_t remaining = 1000 - pracs_used / (difficulty * 100);
        if (remaining < 0) {
            knowledge[skill_no] = 100;
        } else {
            const std::int64_t squared = remaining * remaining;
            knowledge[skill_no] = static_cast<int>((10000 - squared / 100) / 99);
        }
    }

    const int language = class_catalog::spoken_language(character.race);
    if (language != class_catalog::LANGUAGE_COMMON) {
        knowledge[static_cast<std::size_t>(language)] = 100;
    }
    if (character.race == class_catalog::RACE_GOD) {
        knowledge[static_cast<std::size_t>(class_catalog::LANGUAGE_ANIMAL)] = 100;
        knowledge[static_cast<std::size_t>(class_catalog::LANGUAGE_HUMAN)] = 100;
        knowledge[static_cast<std::size_t>(class_catalog::LANGUAGE_ORC)] = 100;
    }
    if (character.race == class_catalog::RACE_URUK_LHUTH &&
        knowledge[static_cast<std::size_t>(class_catalog::SPELL_BLINK)] == 0) {
        knowledge[static_cast<std::size_t>(class_catalog::SPELL_BLINK)] = 10;
    }
    if (character.race == class_catalog::RACE_BEORNING &&
        knowledge[static_cast<std::size_t>(class_catalog::SKILL_NATURAL_ATTACK)] == 0) {
        knowledge[static_cast<std::size_t>(class_catalog::SKILL_NATURAL_ATTACK)] = 10;
    }

    return knowledge;
}

SkillKnowledge recalculate_skills(persistence_dto::CharacterRecord &in_out_character) {
    in_out_character.language = class_catalog::spoken_language(in_out_character.race);
    return compute_knowledge(in_out_character);
}

DerivedMaximums compute_derived_maximums(const persistence_dto::CharacterRecord &character,
                                         const SkillKnowledge &knowledge) {
    const int capped_level = std::min(class_catalog::LEVEL_MAX, character.level);
    const int capped_mini_level = std::min(class_catalog::LEVEL_MAX * 100, character.mini_level);
    const int con = character.temporary_abilities.constitution;
    const int intel = character.temporary_abilities.intelligence;
    const int wil = character.temporary_abilities.will;
    const int dex = character.temporary_abilities.dexterity;

    const int hp_coeff =
        class_catalog::hit_point_coefficient(profession_split(character), character.race);
    int max_hit = 10 + capped_level + character.rolled_abilities.hit * con / 20 +
                  (hp_coeff * (con + 20) / 14) * capped_mini_level / 100000;
    if (character.specialization == class_catalog::SPECIALIZATION_DEFENDER) {
        max_hit += max_hit / 10;
    }
    const int stealth = character.bodytype == 2
                            ? 0
                            : knowledge[static_cast<std::size_t>(class_catalog::SKILL_STEALTH)];
    max_hit = std::max(max_hit - (stealth * capped_level + stealth * 3) / 33, 10);

    const int mage_level =
        character.professions[static_cast<std::size_t>(class_catalog::PROFESSION_MAGE - 1)].level;
    const int mystic_level =
        character.professions[static_cast<std::size_t>(class_catalog::PROFESSION_MYSTIC - 1)].level;
    const int ranger_level =
        character.professions[static_cast<std::size_t>(class_catalog::PROFESSION_RANGER - 1)].level;

    const int max_mana = character.rolled_abilities.mana + intel + wil / 2 + mage_level * 2;
    int max_move = character.rolled_abilities.move + con + 20 + ranger_level +
                   knowledge[static_cast<std::size_t>(class_catalog::SKILL_TRAVELLING)] / 4;
    if (character.race == class_catalog::RACE_WOOD_ELF ||
        character.race == class_catalog::RACE_HIGH_ELF) {
        max_move += 15;
    }
    if (character.race == class_catalog::RACE_BEORNING) {
        max_move += 50;
    }

    return {
        max_hit,
        max_mana,
        max_move,
        60 + 5 * dex,
        class_catalog::base_perception(character.race) + mystic_level * 2,
        mystic_level + wil,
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
