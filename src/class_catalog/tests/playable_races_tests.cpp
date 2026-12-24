#include "rots/class_catalog/playable_races.h"

#include "rots/class_catalog/race_traits.h"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>

namespace class_catalog = rots::class_catalog;
using class_catalog::PlayableRace;

TEST(ClassCatalogPlayableRaces, ListsTheTenRacesInMenuOrder)
{
    constexpr std::array<PlayableRace, 10> expected_races = { {
        { 'h', "Human", 1 },
        { 'd', "Dwarf", 2 },
        { 'w', "Wood Elf", 3 },
        { 'b', "Hobbit", 4 },
        { 'n', "Beorning", 6 },
        { 'u', "Uruk-Hai", 11 },
        { 'c', "Orc", 13 },
        { 'l', "Uruk-Lhuth", 15 },
        { 'o', "Olog-Hai", 17 },
        { 'r', "Haradrim", 18 },
    } };
    const std::array<PlayableRace, 10>& races = class_catalog::playable_races();
    for (std::size_t race_index = 0; race_index < expected_races.size(); ++race_index) {
        EXPECT_EQ(races[race_index].letter, expected_races[race_index].letter) << race_index;
        EXPECT_EQ(races[race_index].name, expected_races[race_index].name) << race_index;
        EXPECT_EQ(races[race_index].race, expected_races[race_index].race) << race_index;
    }
}

TEST(ClassCatalogPlayableRaces, FindsEachRaceByItsLetterAndByItsName)
{
    const std::array<PlayableRace, 10>& races = class_catalog::playable_races();
    for (const PlayableRace& playable : races) {
        EXPECT_EQ(class_catalog::find_playable_race(playable.letter), &playable) << playable.name;
        EXPECT_EQ(class_catalog::find_playable_race_named(playable.name), &playable) << playable.name;
    }
    EXPECT_EQ(class_catalog::find_playable_race_named("wOOD eLF"), class_catalog::find_playable_race('w'));
}

TEST(ClassCatalogPlayableRaces, FindsNothingForAnythingElse)
{
    for (const char letter : { 'H', 'e', 'a', '?', ' ', '\0' }) {
        EXPECT_EQ(class_catalog::find_playable_race(letter), nullptr) << letter;
    }

    for (const char* name : { "", "High Elf", "Troll", "Wood", "Humans" }) {
        EXPECT_EQ(class_catalog::find_playable_race_named(name), nullptr) << name;
    }
}
