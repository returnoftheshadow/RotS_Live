#ifndef ROTS_CLASS_CATALOG_PLAYABLE_RACES_H
#define ROTS_CLASS_CATALOG_PLAYABLE_RACES_H

#include <array>
#include <string_view>

namespace rots::class_catalog {

// A race a player may create.
struct PlayableRace {
    // The lower-case letter that picks this race on the creation menu.
    char letter;
    // The race's name, such as "Wood Elf".
    std::string_view name;
    // The race's number in race_traits.h.
    int race;
};

// Returns every playable race, in the order the creation menu lists them: the free peoples, then
// the evil races.
[[nodiscard]] const std::array<PlayableRace, 10>& playable_races();

// Returns the playable race with this lower-case menu letter, or null if no race has it.
[[nodiscard]] const PlayableRace* find_playable_race(char letter);

// Returns the playable race with this name, ignoring ASCII case, or null if no race has it.
[[nodiscard]] const PlayableRace* find_playable_race_named(std::string_view name);

} // namespace rots::class_catalog

#endif
