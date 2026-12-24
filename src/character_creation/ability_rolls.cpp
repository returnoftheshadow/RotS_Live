#include "rots/character_creation/ability_rolls.h"

#include "rots/class_catalog/profession_coefficient.h"
#include "rots/class_catalog/race_traits.h"

#include <algorithm>
#include <array>
#include <cassert>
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
        const auto rank
            = [&points, race](int profession, Ability primary_ability) -> RankedProfession {
            return RankedProfession { primary_ability,
                class_catalog::profession_coefficient(points[profession], profession, race) };
        };
        const RankedProfession mage
            = rank(class_catalog::PROFESSION_MAGE, &BaseAbilities::intelligence);
        const RankedProfession mystic
            = rank(class_catalog::PROFESSION_MYSTIC, &BaseAbilities::will);
        const RankedProfession ranger
            = rank(class_catalog::PROFESSION_RANGER, &BaseAbilities::dexterity);
        const RankedProfession warrior
            = rank(class_catalog::PROFESSION_WARRIOR, &BaseAbilities::strength);
        std::array<RankedProfession, 4> ranked = { { mage, mystic, ranger, warrior } };
        // The draws below pick equal professions by position, so equals must keep the order above
        // for a seed to give the same character with every standard library.
        std::stable_sort(ranked.begin(), ranked.end(),
            [](const RankedProfession& first, const RankedProfession& second) -> bool {
                return first.coefficient < second.coefficient;
            });

        for (std::size_t index = 0; index < ranked.size(); ++index) {
            const auto equals_current = [coefficient = ranked[index].coefficient](
                                            const RankedProfession& other) -> bool {
                return other.coefficient == coefficient;
            };
            const auto remaining_begin = ranked.begin() + static_cast<std::ptrdiff_t>(index);
            const std::ptrdiff_t equal_count
                = std::count_if(remaining_begin, ranked.end(), equals_current);
            if (equal_count > 1) {
                const int chosen = random.next_int(0, static_cast<int>(equal_count) - 1);
                std::swap(ranked[index], ranked[index + static_cast<std::size_t>(chosen)]);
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
        const int coefficient = class_catalog::hit_point_coefficient(points, race);
        if (coefficient >= CONSTITUTION_FIRST_COEFFICIENT) {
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

    // Returns six ability rolls whose sum is in range, from the lowest to the highest. Never
    // returns when no possible sum is in range.
    std::array<int, ABILITY_COUNT> roll_sorted_abilities(
        dice::RandomSource& random, AbilitySumRange sums)
    {
        assert(sums.lowest <= sums.highest && sums.lowest <= MAX_ABILITY_SUM
            && sums.highest >= MIN_ABILITY_SUM);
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

// Draws one value for each profession that still has equals after it, then 24 dice per attempt.
// Each final ability equals its assigned roll plus 1 plus the racial modifier, floored at 1.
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
    const auto adjust
        = [](int roll, int modifier) -> int { return std::max(roll + 1 + modifier, 1); };
    BaseAbilities adjusted;
    adjusted.strength = adjust(rolled.strength, modifiers.strength);
    adjusted.intelligence = adjust(rolled.intelligence, modifiers.intelligence);
    adjusted.will = adjust(rolled.will, modifiers.will);
    adjusted.dexterity = adjust(rolled.dexterity, modifiers.dexterity);
    adjusted.constitution = adjust(rolled.constitution, modifiers.constitution);
    adjusted.learning = adjust(rolled.learning, modifiers.learning);
    return adjusted;
}

} // namespace rots::character_creation
