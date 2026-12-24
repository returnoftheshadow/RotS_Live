#include "rots/character_creation/maximum_pools.h"

#include "rots/class_catalog/profession_coefficient.h"
#include "rots/class_catalog/race_traits.h"
#include "rots/class_catalog/skill_catalog.h"

#include <algorithm>

namespace rots::character_creation {

namespace {

    constexpr int LOWEST_MAXIMUM_HIT = 10;

    // Computes maximum hit points from level, constitution, profession split, defender bonus, and
    // stealth penalty.
    int maximum_hit(const PoolSources& sources)
    {
        const int level = std::min(class_catalog::LEVEL_MAX, sources.level);
        const int mini_level = std::min(class_catalog::LEVEL_MAX * 100, sources.mini_level);
        const int coefficient = class_catalog::hit_point_coefficient(sources.points, sources.race);
        const int from_professions
            = coefficient * (sources.constitution + 20) / 14 * mini_level / 100000;
        int hit = 10 + level + sources.base_hit * sources.constitution / 20 + from_professions;
        if (sources.is_defender) {
            hit += hit / 10;
        }

        const int stealth_cost = sources.stealth_knowledge * (level + 3) / 33;
        return std::max(hit - stealth_cost, LOWEST_MAXIMUM_HIT);
    }

} // namespace

MaximumPools maximum_pools(const PoolSources& sources)
{
    MaximumPools maximums;
    maximums.hit = maximum_hit(sources);
    maximums.mana
        = sources.base_mana + sources.intelligence + sources.will / 2 + sources.mage_level * 2;
    maximums.move = sources.base_move + sources.constitution + 20 + sources.ranger_level
        + sources.travelling_knowledge / 4 + class_catalog::move_bonus(sources.race);
    return maximums;
}

} // namespace rots::character_creation
