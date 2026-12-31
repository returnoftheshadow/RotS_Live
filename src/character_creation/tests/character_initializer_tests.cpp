#include "rots/character_creation/character_initializer.h"
#include "rots/class_catalog/playable_races.h"
#include "rots/class_catalog/race_traits.h"
#include "rots/class_catalog/standard_classes.h"
#include "scripted_random_source.h"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using namespace rots::character_creation;
using namespace rots::class_catalog;
using rots::domain_ids::PersistentId;
using rots::domain_ids::RoomVnum;
using rots::persistence_dto::CharacterRecord;
using rots::persistence_dto::InitialCharacterBundle;

constexpr std::int64_t CREATED_AT = 1700010200;
constexpr std::string_view CREATED_AT_TEXT = "Wed Nov 15 01:03:20 2023";
constexpr PersistentId CHARACTER_ID { 42u };
constexpr RoomVnum START_ROOM { 3001 };

// The base hit point draws: one for each hundredth of a level from 100 to 141.
constexpr int HIT_POINT_DRAWS = 42;

// Builds a male draft for race using the named standard class.
CharacterCreationDraft make_draft(int race, std::string_view class_name)
{
    const StandardClass* const standard_class = find_standard_class_named(class_name);
    if (standard_class == nullptr) {
        ADD_FAILURE() << "No standard class is named " << class_name;
        return { "Aragorn", SEX_MALE, race, standard_classes().front().points };
    }
    return { "Aragorn", SEX_MALE, race, standard_class->points };
}

// Scripts every draw of one creation of a class without equal professions: hometown 3, 92 percent
// of the usual weight, 107 percent of the usual height, distinct ability rolls and 257 gold.
void script_creation(ScriptedRandomSource& random, int hit_point_coin, int lucky_draws)
{
    random.add_int(1, 4, 3);
    random.add_int(0, 30, 7);
    random.add_int(0, 30, 22);
    random.add_ability_dice({ 14, 18, 10, 16, 12, 13 });
    random.add_int(0, 1, hit_point_coin);
    random.add_int(200, 300, 257);
    for (int draw = 0; draw < HIT_POINT_DRAWS; ++draw) {
        double value = 0.979999;
        if (draw < lucky_draws) {
            value = 0.980001;
        }
        random.add_unit(value);
    }
}

// Returns the records of draft from the draws script_creation makes.
InitialCharacterBundle create(
    const CharacterCreationDraft& draft, int hit_point_coin = 1, int lucky_draws = 0)
{
    ScriptedRandomSource random;
    script_creation(random, hit_point_coin, lucky_draws);
    CharacterInitializer initializer(random);
    const rots::outcome::Outcome<InitialCharacterBundle, CreationError> created
        = initializer.materialize(draft, CHARACTER_ID, START_ROOM, CREATED_AT, CREATED_AT_TEXT);
    EXPECT_EQ(0u, random.unused_draws());
    if (!created) {
        ADD_FAILURE() << "The draft was refused.";
        return { };
    }
    return *created.value();
}

// Returns the reason draft is refused, after checking that the refusal drew nothing.
CreationError refusal_of(const CharacterCreationDraft& draft)
{
    ScriptedRandomSource random;
    CharacterInitializer initializer(random);
    const rots::outcome::Outcome<InitialCharacterBundle, CreationError> refused
        = initializer.materialize(draft, CHARACTER_ID, START_ROOM, CREATED_AT, CREATED_AT_TEXT);
    if (refused) {
        ADD_FAILURE() << "The draft was accepted.";
        return { };
    }
    return *refused.error();
}

// Formats a character's abilities, resource pools, profession levels, and practice sessions.
std::string describe_scores(const CharacterRecord& character)
{
    const CharacterRecord::Abilities& scores = character.temporary_abilities;
    std::ostringstream text;
    text << "str " << scores.strength << " int " << scores.intelligence << " wil " << scores.will
         << " dex " << scores.dexterity << " con " << scores.constitution << " lea "
         << scores.learning << "\nhit " << scores.hit << " mana " << scores.mana << " move "
         << scores.move << " energy " << character.points.energy_regen << " willpower "
         << character.points.willpower << " perception " << character.raw_perception << "/"
         << character.perception << "\nprofession levels";
    for (const CharacterRecord::Profession& profession : character.professions) {
        text << " " << profession.level;
    }
    text << " practices " << character.spells_to_learn;
    return text.str();
}

// What a race and class start with.
struct ExpectedStart {
    int race; // The race number.
    const char* class_name; // The standard class.
    const char* title; // The title after the name.
    int weight; // 92 percent of a male's usual weight.
    int height; // 107 percent of a male's usual height.
    int bodytype; // The body.
    int language; // The spoken language.
    const char* scores; // As describe_scores writes them.
};

// One class per race, none with equal professions. Together they reach level 1 as a mage, as a
// mystic and in no profession.
constexpr std::array<ExpectedStart, 10> EXPECTED_STARTS = { {
    { RACE_HUMAN, "Mage", "the Human", 15640, 192, 1, 122,
        "str 11 int 19 wil 17 dex 14 con 13 lea 15\n"
        "hit 23 mana 69 move 113 energy 130 willpower 17 perception 30/30\n"
        "profession levels 1 0 0 0 practices 16" },
    { RACE_DWARF, "Healer", "the Dwarf", 18400, 139, 1, 122,
        "str 16 int 17 wil 17 dex 8 con 17 lea 14\n"
        "hit 27 mana 65 move 117 energy 100 willpower 18 perception 2/2\n"
        "profession levels 0 1 0 0 practices 15" },
    { RACE_WOOD_ELF, "Wizard", "the Elf", 11040, 214, 1, 122,
        "str 10 int 20 wil 17 dex 16 con 11 lea 15\n"
        "hit 20 mana 70 move 126 energy 140 willpower 17 perception 50/50\n"
        "profession levels 1 0 0 0 practices 16" },
    { RACE_HOBBIT, "Healer", "the Hobbit", 6440, 117, 1, 122,
        "str 11 int 16 wil 19 dex 13 con 15 lea 15\n"
        "hit 26 mana 65 move 115 energy 125 willpower 20 perception 32/32\n"
        "profession levels 0 1 0 0 practices 16" },
    { RACE_BEORNING, "Mage", "the Beorning", 73600, 240, 15, 121,
        "str 15 int 15 wil 15 dex 14 con 17 lea 13\n"
        "hit 25 mana 64 move 167 energy 130 willpower 15 perception 30/30\n"
        "profession levels 1 0 0 0 practices 15" },
    { RACE_URUK_HAI, "Wizard", "the Uruk-hai", 14720, 181, 1, 123,
        "str 11 int 15 wil 14 dex 14 con 15 lea 12\n"
        "hit 22 mana 64 move 115 energy 130 willpower 14 perception 30/30\n"
        "profession levels 1 0 0 0 practices 15" },
    { RACE_ORC, "Mage", "the Orc", 8280, 128, 1, 123,
        "str 10 int 16 wil 14 dex 13 con 12 lea 10\n"
        "hit 21 mana 63 move 112 energy 125 willpower 14 perception 10/10\n"
        "profession levels 0 0 0 0 practices 15" },
    { RACE_URUK_LHUTH, "Mage", "the Uruk-lhuth", 14720, 181, 1, 123,
        "str 10 int 18 wil 14 dex 14 con 14 lea 13\n"
        "hit 24 mana 67 move 114 energy 130 willpower 14 perception 30/30\n"
        "profession levels 1 0 0 0 practices 15" },
    { RACE_OLOG_HAI, "Healer", "the Olog-hai", 36800, 214, 1, 123,
        "str 18 int 13 wil 15 dex 8 con 17 lea 12\n"
        "hit 27 mana 60 move 117 energy 100 willpower 16 perception 32/32\n"
        "profession levels 0 1 0 0 practices 15" },
    { RACE_HARADRIM, "Wizard", "the Haradrim", 15640, 192, 1, 123,
        "str 11 int 17 wil 15 dex 16 con 13 lea 12\n"
        "hit 21 mana 66 move 113 energy 140 willpower 15 perception 30/30\n"
        "profession levels 1 0 0 0 practices 15" },
} };

} // namespace

TEST(CharacterInitializer, GivesEveryRaceItsBodyAndScores)
{
    for (const ExpectedStart& expected : EXPECTED_STARTS) {
        SCOPED_TRACE(expected.title);
        const CharacterCreationDraft draft = make_draft(expected.race, expected.class_name);
        const InitialCharacterBundle bundle = create(draft);
        const CharacterRecord& character = bundle.character;
        EXPECT_EQ(expected.race, character.race);
        EXPECT_EQ(expected.title, character.title);
        EXPECT_EQ(expected.weight, character.weight);
        EXPECT_EQ(expected.height, character.height);
        EXPECT_EQ(expected.bodytype, character.bodytype);
        EXPECT_EQ(expected.language, character.language);
        EXPECT_EQ(expected.scores, describe_scores(character));
    }
}

TEST(CharacterInitializer, WarriorAndRangerPointsGiveTheirLevels)
{
    ScriptedRandomSource random;
    random.add_int(1, 4, 3);
    random.add_int(0, 30, 7);
    random.add_int(0, 30, 22);
    random.add_int(0, 1, 0);
    random.add_ability_dice({ 14, 18, 10, 16, 12, 13 });
    random.add_int(0, 1, 1);
    random.add_int(200, 300, 257);
    for (int draw = 0; draw < HIT_POINT_DRAWS; ++draw) {
        random.add_unit(0.0);
    }
    const CharacterCreationDraft draft = make_draft(RACE_HUMAN, "Swashbuckler");
    CharacterInitializer initializer(random);
    const rots::outcome::Outcome<InitialCharacterBundle, CreationError> created
        = initializer.materialize(draft, CHARACTER_ID, START_ROOM, CREATED_AT, CREATED_AT_TEXT);
    ASSERT_TRUE(created);
    EXPECT_EQ(0u, random.unused_draws());
    EXPECT_EQ("str 19 int 11 wil 14 dex 17 con 15 lea 13\n"
              "hit 30 mana 58 move 116 energy 145 willpower 14 perception 30/30\n"
              "profession levels 0 0 1 1 practices 15",
        describe_scores(created.value()->character));
}

TEST(CharacterInitializer, FillsInTheValuesEveryCharacterStartsWith)
{
    const CharacterCreationDraft draft = make_draft(RACE_HUMAN, "Mage");
    const InitialCharacterBundle bundle = create(draft);
    const CharacterRecord& character = bundle.character;
    EXPECT_EQ(1u, character.schema_version);
    EXPECT_EQ(CHARACTER_ID, character.persistent_id);
    EXPECT_EQ("Aragorn", character.name);
    EXPECT_EQ("", character.description);
    EXPECT_EQ(START_ROOM, character.load_room);
    EXPECT_EQ(SEX_MALE, character.sex);
    EXPECT_EQ(3, character.hometown);
    EXPECT_EQ(CREATED_AT, character.birth);
    EXPECT_EQ(CREATED_AT, character.last_logon);
    EXPECT_EQ(0, character.played_seconds);
    EXPECT_EQ(1, character.level);
    EXPECT_EQ(141, character.mini_level);
    EXPECT_EQ(141, character.max_mini_level);
    EXPECT_EQ(3000, character.points.experience);
    EXPECT_EQ(9, character.points.spirit);
    EXPECT_EQ(257, character.points.gold);
    EXPECT_EQ(0, character.drunk);
    EXPECT_EQ(48, character.full);
    EXPECT_EQ(48, character.thirst);
    EXPECT_EQ(10, character.wimp_level);
    EXPECT_EQ(3, character.tactics);
    EXPECT_EQ(2, character.shooting);
    EXPECT_EQ(2, character.casting);
    EXPECT_EQ(0, character.specialization);
    EXPECT_EQ(std::vector<std::int32_t>(256), character.skills);
    EXPECT_EQ(std::vector<std::int32_t>(3), character.talks);
    EXPECT_EQ((std::vector<std::string> { "narrate", "prompt", "echo", "sing", "wiz", "chat",
                  "spam", "msdp", "msdp_standard", "spinner" }),
        character.preference_flags);
    EXPECT_TRUE(character.player_flags.empty());
    EXPECT_TRUE(character.affects.empty());
    EXPECT_EQ(16u, character.colors.size());
    for (const auto& [slot, color] : character.colors) {
        EXPECT_EQ("ansi16", color.foreground.mode) << slot;
        EXPECT_EQ(0, color.foreground.value) << slot;
        EXPECT_EQ("default", color.background.mode) << slot;
    }
    EXPECT_EQ("", character.source_json);
}

TEST(CharacterInitializer, KeepsTheChosenPointsPerProfession)
{
    std::string error_message;
    const std::optional<ProfessionPoints> points = ProfessionPoints::create({ 0, 10, 20, 30, 90 }, error_message);
    ASSERT_TRUE(points) << error_message;
    const CharacterRecord character
        = create({ "Aragorn", SEX_FEMALE, RACE_HUMAN, *points }).character;
    ASSERT_EQ(4u, character.professions.size());
    const std::array<int, 4> expected_points = { 10, 20, 30, 90 };
    for (std::size_t profession = 0; profession < expected_points.size(); ++profession) {
        EXPECT_EQ(expected_points[profession], character.professions[profession].points);
        EXPECT_EQ(expected_points[profession], character.professions[profession].coeff);
        EXPECT_EQ(0, character.professions[profession].experience);
    }
    EXPECT_EQ(SEX_FEMALE, character.sex);
    EXPECT_EQ(12512, character.weight);
    EXPECT_EQ(173, character.height);
}

TEST(CharacterInitializer, TheCoinAndEachLuckyDrawGiveOneBaseHitPoint)
{
    const CharacterCreationDraft draft = make_draft(RACE_HUMAN, "Mage");
    EXPECT_EQ(10, create(draft, 1, 0).character.rolled_abilities.hit);
    EXPECT_EQ(11, create(draft, 0, 0).character.rolled_abilities.hit);
    EXPECT_EQ(15, create(draft, 1, 5).character.rolled_abilities.hit);

    const CharacterRecord luckiest = create(draft, 0, HIT_POINT_DRAWS).character;
    EXPECT_EQ(53, luckiest.rolled_abilities.hit);
    EXPECT_EQ(40, luckiest.rolled_abilities.mana);
    EXPECT_EQ(80, luckiest.rolled_abilities.move);
    EXPECT_EQ(51, luckiest.temporary_abilities.hit);
}

TEST(CharacterInitializer, StartsWithNoBelongingsAndOneBirthExploit)
{
    const CharacterCreationDraft draft = make_draft(RACE_HUMAN, "Mage");
    const InitialCharacterBundle bundle = create(draft);
    EXPECT_EQ(2u, bundle.inventory.schema_version);
    EXPECT_EQ(0, bundle.inventory.saved_at);
    EXPECT_EQ(1, bundle.inventory.rent_code);
    EXPECT_EQ(0, bundle.inventory.item_count);
    EXPECT_TRUE(bundle.inventory.objects.empty());
    EXPECT_TRUE(bundle.inventory.aliases.empty());
    EXPECT_TRUE(bundle.inventory.followers.empty());

    ASSERT_EQ(1u, bundle.exploits.entries.size());
    const rots::persistence_dto::ExploitEntry& birth = bundle.exploits.entries.front();
    EXPECT_EQ(4, birth.type);
    EXPECT_EQ(CREATED_AT_TEXT, birth.time_text);
    EXPECT_EQ(0u, rots::persistence_dto::referenced_id(birth.victim));
    EXPECT_EQ("", birth.victim_name);
    EXPECT_EQ(0, birth.victim_level);
    EXPECT_EQ(0, birth.killer_level);
    EXPECT_EQ(0, birth.detail);
}

TEST(CharacterInitializer, StartsTheNameWithACapital)
{
    CharacterCreationDraft draft = make_draft(RACE_HUMAN, "Mage");
    draft.name = "aRAGORN";
    EXPECT_EQ("ARAGORN", create(draft).character.name);
}

TEST(CharacterInitializer, TakesNamesOfThreeToTwelveLetters)
{
    CharacterCreationDraft draft = make_draft(RACE_HUMAN, "Mage");
    constexpr std::array<const char*, 2> VALID_NAMES = { "Bob", "Abcdefghijkl" };
    for (const char* const name : VALID_NAMES) {
        draft.name = name;
        EXPECT_EQ(name, create(draft).character.name);
    }

    constexpr std::array<const char*, 8> INVALID_NAMES = { "", "Bo", "Abcdefghijklm", "Ara gorn",
        "Aragorn1", " Aragorn", "Ara-gorn", "Arag\xf3rn" };
    for (const char* const name : INVALID_NAMES) {
        draft.name = name;
        EXPECT_EQ(CreationError::INVALID_NAME, refusal_of(draft)) << name;
    }
}

TEST(CharacterInitializer, TakesExactlyThePlayableRaces)
{
    const std::array<PlayableRace, 10>& races = playable_races();
    for (int race = -1; race <= 40; ++race) {
        SCOPED_TRACE(race);
        bool is_playable = false;
        for (const PlayableRace& playable : races) {
            is_playable = is_playable || playable.race == race;
        }
        // No race has equal professions as a Wizard, so the script needs no tie draws.
        const CharacterCreationDraft draft = make_draft(race, "Wizard");
        if (is_playable) {
            EXPECT_EQ(race, create(draft).character.race);
        } else {
            EXPECT_EQ(CreationError::RACE_NOT_PLAYABLE, refusal_of(draft));
        }
    }
}

TEST(CharacterInitializer, TakesOnlyMalesAndFemales)
{
    CharacterCreationDraft draft = make_draft(RACE_HUMAN, "Mage");
    constexpr std::array<int, 3> INVALID_SEXES = { -1, SEX_NEUTRAL, SEX_FEMALE + 1 };
    for (const int sex : INVALID_SEXES) {
        draft.sex = sex;
        EXPECT_EQ(CreationError::INVALID_SEX, refusal_of(draft)) << sex;
    }
}
