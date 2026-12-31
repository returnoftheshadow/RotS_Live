#include "rots/class_catalog/playable_races.h"

#include "rots/class_catalog/race_traits.h"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>

namespace class_catalog = rots::class_catalog;
using class_catalog::PlayableRace;

TEST(ClassCatalogPlayableRaces, ListsTheTenRacesInMenuOrder)
{
    constexpr std::array<PlayableRace, 10> EXPECTED_RACES = { {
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
    for (std::size_t race_index = 0; race_index < EXPECTED_RACES.size(); ++race_index) {
        EXPECT_EQ(races[race_index].letter, EXPECTED_RACES[race_index].letter) << race_index;
        EXPECT_EQ(races[race_index].name, EXPECTED_RACES[race_index].name) << race_index;
        EXPECT_EQ(races[race_index].race, EXPECTED_RACES[race_index].race) << race_index;
    }
}

TEST(ClassCatalogPlayableRaces, FindsEachRaceByItsLetterAndByItsName)
{
    const std::array<PlayableRace, 10>& races = class_catalog::playable_races();
    for (const PlayableRace& playable : races) {
        EXPECT_EQ(class_catalog::find_playable_race(playable.letter), &playable) << playable.name;
        EXPECT_EQ(class_catalog::find_playable_race_named(playable.name), &playable) << playable.name;
    }
    const PlayableRace* const by_name = class_catalog::find_playable_race_named("wOOD eLF");
    const PlayableRace* const by_letter = class_catalog::find_playable_race('w');
    EXPECT_EQ(by_name, by_letter);
}

TEST(ClassCatalogPlayableRaces, FindsNothingForAnythingElse)
{
    constexpr std::array<char, 6> UNKNOWN_LETTERS = { 'H', 'e', 'a', '?', ' ', '\0' };
    for (const char letter : UNKNOWN_LETTERS) {
        EXPECT_EQ(class_catalog::find_playable_race(letter), nullptr) << letter;
    }

    constexpr std::array<const char*, 5> UNKNOWN_NAMES = { "", "High Elf", "Troll", "Wood", "Humans" };
    for (const char* const name : UNKNOWN_NAMES) {
        EXPECT_EQ(class_catalog::find_playable_race_named(name), nullptr) << name;
    }
}
