#ifndef ROTS_CLASS_CATALOG_PLAYABLE_RACES_H
#define ROTS_CLASS_CATALOG_PLAYABLE_RACES_H

#include <array>
#include <string_view>

namespace rots::class_catalog {

// A playable race available during character creation.
struct PlayableRace {
    // Lower-case menu key that picks this race during character creation.
    char letter = '\0';
    // Display name shown on the creation menu and accepted by name lookups, e.g. "Wood Elf".
    std::string_view name;
    // Canonical RACE_* identifier from race_traits.h.
    int race = 0;
};

// Returns every playable race in creation-menu order (free peoples, then evil races).
[[nodiscard]] const std::array<PlayableRace, 10>& playable_races();

// Returns the playable race matching this lower-case menu letter, or nullptr if none matches.
[[nodiscard]] const PlayableRace* find_playable_race(char letter);

// Returns the playable race matching name (ASCII case-insensitive), or nullptr if none matches.
[[nodiscard]] const PlayableRace* find_playable_race_named(std::string_view name);

} // namespace rots::class_catalog

#endif
