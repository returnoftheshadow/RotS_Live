#include "rots/class_catalog/playable_races.h"

#include "rots/class_catalog/race_traits.h"
#include "rots/text_formatting/ascii.h"

#include <algorithm>

namespace rots::class_catalog {

namespace {

    // Playable races in creation-menu order (free peoples, then evil races).
    constexpr std::array<PlayableRace, 10> PLAYABLE_RACES = { {
        { 'h', "Human", RACE_HUMAN },
        { 'd', "Dwarf", RACE_DWARF },
        { 'w', "Wood Elf", RACE_WOOD_ELF },
        { 'b', "Hobbit", RACE_HOBBIT },
        { 'n', "Beorning", RACE_BEORNING },
        { 'u', "Uruk-Hai", RACE_URUK_HAI },
        { 'c', "Orc", RACE_ORC },
        { 'l', "Uruk-Lhuth", RACE_URUK_LHUTH },
        { 'o', "Olog-Hai", RACE_OLOG_HAI },
        { 'r', "Haradrim", RACE_HARADRIM },
    } };

    // Returns the first playable race that matches, or null.
    template <typename Predicate>
    const PlayableRace* find_playable_race_where(Predicate matches)
    {
        const auto found = std::find_if(PLAYABLE_RACES.begin(), PLAYABLE_RACES.end(), matches);
        if (found == PLAYABLE_RACES.end()) {
            return nullptr;
        }
        return &*found;
    }

} // namespace

const std::array<PlayableRace, 10>& playable_races()
{
    return PLAYABLE_RACES;
}

const PlayableRace* find_playable_race(char letter)
{
    return find_playable_race_where(
        [letter](const PlayableRace& playable) -> bool { return playable.letter == letter; });
}

const PlayableRace* find_playable_race_named(std::string_view name)
{
    return find_playable_race_where([name](const PlayableRace& playable) -> bool {
        return ascii::equals_ignoring_case(playable.name, name);
    });
}

} // namespace rots::class_catalog
