#include "rots/character_creation/stat_rise.h"

#include "rots/class_catalog/race_traits.h"

#include <algorithm>
#include <cstddef>

namespace rots::character_creation {

namespace {

    constexpr int LAST_LEVEL_WITHOUT_RISES = 6;
    // The highest sum, without the race's modifiers, that still rises. A sum can so reach 100.
    constexpr int HIGHEST_RISING_SUM = 99;
    constexpr int ABILITY_CHANCE = 14; // Percent chance of each ability.
    constexpr int STRONGEST_PROFESSION_CHANCE = 16; // Percent shared by the strongest professions.

    // One ability a rise can pick, and the profession that favours it.
    struct AbilityChoice {
        RaisedAbility ability; // The ability picked.
        int profession; // The favouring profession, or PROFESSION_GENERAL for none.
    };

    // In the order the second draw tries them.
    constexpr std::array<AbilityChoice, 6> ABILITY_CHOICES = { {
        { RaisedAbility::STRENGTH, class_catalog::PROFESSION_WARRIOR },
        { RaisedAbility::DEXTERITY, class_catalog::PROFESSION_RANGER },
        { RaisedAbility::WILL, class_catalog::PROFESSION_MYSTIC },
        { RaisedAbility::INTELLIGENCE, class_catalog::PROFESSION_MAGE },
        { RaisedAbility::CONSTITUTION, class_catalog::PROFESSION_GENERAL },
        { RaisedAbility::LEARNING, class_catalog::PROFESSION_GENERAL },
    } };

    // Returns what a high ability sum leaves of the chance that does not depend on the shortfall.
    int base_chance(int ability_sum)
    {
        if (ability_sum > 97) {
            return 7;
        }

        if (ability_sum > 96) {
            return 10;
        }

        if (ability_sum > 95) {
            return 13;
        }

        if (ability_sum > 93) {
            return 16;
        }

        if (ability_sum > 91) {
            return 19;
        }

        if (ability_sum > 86) {
            return 22;
        }
        return 25;
    }

    // Returns the extra chance profession gives its ability: a share when no other is stronger.
    int strongest_profession_share(const ProfessionCoefficients& coefficients, int profession)
    {
        if (profession == class_catalog::PROFESSION_GENERAL) {
            return 0;
        }

        const auto first = coefficients.begin() + class_catalog::PROFESSION_MAGE;
        const auto highest_it = std::max_element(first, coefficients.end());
        const int highest = *highest_it;
        if (coefficients[static_cast<std::size_t>(profession)] < highest) {
            return 0;
        }
        const std::ptrdiff_t tied = std::count(first, coefficients.end(), highest);
        return STRONGEST_PROFESSION_CHANCE / static_cast<int>(tied);
    }

} // namespace

RaisedAbility roll_stat_rise(dice::RandomSource& random, int level, int ability_sum, int race,
    const ProfessionCoefficients& coefficients)
{
    if (level <= LAST_LEVEL_WITHOUT_RISES) {
        return RaisedAbility::NONE;
    }

    const class_catalog::AbilityModifiers modifiers = class_catalog::ability_modifiers(race);
    const int racial_sum = ability_sum - modifiers.total();
    if (racial_sum > HIGHEST_RISING_SUM) {
        return RaisedAbility::NONE;
    }

    const int base = base_chance(racial_sum);
    const int chance = (HIGHEST_RISING_SUM - racial_sum) * 3 / 2 + base;
    if (random.next_int(0, 99) > chance) {
        return RaisedAbility::NONE;
    }

    int roll = random.next_int(0, 99);
    for (const AbilityChoice& choice : ABILITY_CHOICES) {
        const int profession_bonus = strongest_profession_share(coefficients, choice.profession);
        roll -= ABILITY_CHANCE + profession_bonus;
        if (roll < 0) {
            return choice.ability;
        }
    }
    return RaisedAbility::NONE;
}

} // namespace rots::character_creation
