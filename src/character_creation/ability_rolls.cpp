#include "rots/character_creation/ability_rolls.h"

#include "rots/class_catalog/profession_coefficient.h"
#include "rots/class_catalog/race_traits.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <numeric>
#include <utility>

namespace rots::character_creation {

namespace {

    constexpr std::size_t ABILITY_COUNT = 6;
    constexpr int DICE_PER_ABILITY = 4;
    constexpr int DIE_SIDES = 6;

    // The hit point coefficient from which constitution gets a higher roll than learning.
    constexpr int CONSTITUTION_FIRST_COEFFICIENT = 3000;

    // One of the six abilities.
    using Ability = int BaseAbilities::*;

    // A profession competing for the higher rolls.
    struct RankedProfession {
        Ability primary_ability; // The ability the profession uses most.
        int coefficient; // How strong the character is in the profession.
    };

    // Returns the professions' abilities from the weakest profession to the strongest, drawing
    // the order of equal ones.
    std::array<Ability, 4> rank_professions(
        dice::RandomSource& random, const class_catalog::ProfessionPoints::Split& points, int race)
    {
        const auto rank = [&points, race](int profession, Ability primary_ability) {
            return RankedProfession { primary_ability,
                class_catalog::profession_coefficient(points[profession], profession, race) };
        };
        std::array<RankedProfession, 4> ranked = { {
            rank(class_catalog::PROFESSION_MAGE, &BaseAbilities::intelligence),
            rank(class_catalog::PROFESSION_MYSTIC, &BaseAbilities::will),
            rank(class_catalog::PROFESSION_RANGER, &BaseAbilities::dexterity),
            rank(class_catalog::PROFESSION_WARRIOR, &BaseAbilities::strength),
        } };
        // The draws below pick equal professions by position, so equals must keep the order above
        // for a seed to give the same character with every standard library.
        std::stable_sort(ranked.begin(), ranked.end(),
            [](const RankedProfession& first, const RankedProfession& second) {
                return first.coefficient < second.coefficient;
            });

        for (auto current = ranked.begin(); current != ranked.end(); ++current) {
            const auto equals_current = [coefficient = current->coefficient](
                                            const RankedProfession& other) {
                return other.coefficient == coefficient;
            };
            const auto equal_count = std::count_if(current, ranked.end(), equals_current);
            if (equal_count > 1) {
                std::swap(*current, current[random.next_int(0, static_cast<int>(equal_count) - 1)]);
            }
        }
        return { ranked[0].primary_ability, ranked[1].primary_ability, ranked[2].primary_ability,
            ranked[3].primary_ability };
    }

    // Returns the six abilities in the order they take the rolls, from the lowest.
    std::array<Ability, ABILITY_COUNT> order_abilities(
        dice::RandomSource& random, const class_catalog::ProfessionPoints::Split& points, int race)
    {
        const std::array<Ability, 4> by_profession = rank_professions(random, points, race);
        Ability second_lowest = &BaseAbilities::constitution;
        Ability fourth_lowest = &BaseAbilities::learning;
        if (hit_point_coefficient(points, race) >= CONSTITUTION_FIRST_COEFFICIENT) {
            std::swap(second_lowest, fourth_lowest);
        }
        return { by_profession[0], second_lowest, by_profession[1], fourth_lowest, by_profession[2],
            by_profession[3] };
    }

    // Returns the sum of four dice without the lowest, from 3 to 18.
    int roll_ability(dice::RandomSource& random)
    {
        int sum = 0;
        int lowest = DIE_SIDES;
        for (int die = 0; die < DICE_PER_ABILITY; ++die) {
            const int roll = random.next_int(1, DIE_SIDES);
            sum += roll;
            lowest = std::min(lowest, roll);
        }
        return sum - lowest;
    }

    // Returns six ability rolls whose sum is in range, from the lowest to the highest.
    // Bug: loops forever when no possible sum is in range.
    std::array<int, ABILITY_COUNT> roll_sorted_abilities(
        dice::RandomSource& random, AbilitySumRange sums)
    {
        assert(sums.lowest <= sums.highest);
        std::array<int, ABILITY_COUNT> rolls { };
        int sum = 0;
        do {
            for (int& roll : rolls) {
                roll = roll_ability(random);
            }
            sum = std::accumulate(rolls.begin(), rolls.end(), 0);
        } while (sum < sums.lowest || sum > sums.highest);
        std::sort(rolls.begin(), rolls.end());
        return rolls;
    }

} // namespace

int hit_point_coefficient(const class_catalog::ProfessionPoints::Split& points, int race)
{
    double weighted_points = 3 * points[class_catalog::PROFESSION_WARRIOR]
        + 2 * points[class_catalog::PROFESSION_RANGER] + points[class_catalog::PROFESSION_MYSTIC];
    if (race == class_catalog::RACE_ORC) {
        weighted_points = weighted_points * 4.0 / 7.0;
    }
    return static_cast<int>(std::sqrt(weighted_points) * 200.0);
}

BaseAbilities roll_base_abilities(dice::RandomSource& random,
    const class_catalog::ProfessionPoints::Split& points, int race, AbilitySumRange sums)
{
    const std::array<Ability, ABILITY_COUNT> abilities = order_abilities(random, points, race);
    const std::array<int, ABILITY_COUNT> rolls = roll_sorted_abilities(random, sums);

    BaseAbilities rolled;
    for (std::size_t position = 0; position < ABILITY_COUNT; ++position) {
        rolled.*abilities[position] = rolls[position];
    }

    const class_catalog::AbilityModifiers modifiers = class_catalog::ability_modifiers(race);
    const auto adjust = [](int roll, int modifier) { return std::max(roll + 1 + modifier, 1); };
    return { adjust(rolled.strength, modifiers.strength),
        adjust(rolled.intelligence, modifiers.intelligence), adjust(rolled.will, modifiers.will),
        adjust(rolled.dexterity, modifiers.dexterity),
        adjust(rolled.constitution, modifiers.constitution),
        adjust(rolled.learning, modifiers.learning) };
}

} // namespace rots::character_creation
