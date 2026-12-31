// Creates the same characters through the server's functions and through
// rots::character_creation::CharacterInitializer, and compares the records both save.

#include "character_json.h"
#include "login_world_test.h"
#include "rots/character_creation/character_initializer.h"
#include "rots/class_catalog/standard_classes.h"
#include "rots/dice/stdlib_random_source.h"
#include "rots/persistence_codec/player_codec.h"
#include "server_new_character.h"
#include "test_connection.h"
#include "test_random_utils.h"

#include "account_management.h"
#include "db.h"
#include "handler.h"
#include "structs.h"
#include "utils.h"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <iterator>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

[[nodiscard]] bool introduce_char(struct descriptor_data* connection);
int create_entry(const char* name);

namespace {

namespace creation = rots::character_creation;
namespace codec = rots::persistence_codec;
using namespace new_character_tests;
using rots::persistence_dto::CharacterRecord;
using rots::persistence_dto::ExploitHistory;
using rots::persistence_dto::InitialCharacterBundle;
using rots::persistence_dto::InventoryBundleRecord;

// The library's numbers are the server's.
static_assert(creation::MIN_CHARACTER_NAME_LENGTH == MIN_NAME_LENGTH);
static_assert(creation::MAX_CHARACTER_NAME_LENGTH == MAX_NAME_LENGTH);
static_assert(creation::CRASH_RENT_CODE == RENT_CRASH);
static_assert(creation::BIRTH_EXPLOIT == EXPLOIT_BIRTH);

// The wimp level the creation dialogue sets before it creates the character.
constexpr int DIALOGUE_WIMP_LEVEL = 10;

// How many seeds each race, sex and split is created from. Reading the server's documents is slow.
constexpr unsigned int SEEDS_PER_SPLIT = 2;

constexpr std::array<int, 10> CREATION_RACES = { RACE_HUMAN, RACE_DWARF, RACE_WOOD, RACE_HOBBIT, RACE_BEORNING,
    RACE_URUK, RACE_ORC, RACE_MAGUS, RACE_OLOGHAI, RACE_HARADRIM };

// Every standard class and custom splits: equal, empty, the whole budget in one profession, ties
// among the fewest, the most and the middle points, and both sides of the 225 hit point points
// from which constitution beats learning.
std::vector<ProfessionPoints::Split> splits_to_compare()
{
    const StandardClassList& classes = standard_classes();
    std::vector<ProfessionPoints::Split> splits;
    for (const StandardClass& standard_class : classes) {
        splits.push_back(standard_class.points.split());
    }

    for (const ProfessionPoints::Split& custom :
        { make_split(37, 37, 37, 37), make_split(0, 0, 0, 0), make_split(150, 0, 0, 0), make_split(0, 150, 0, 0),
            make_split(0, 0, 150, 0), make_split(0, 0, 0, 150), make_split(25, 9, 9, 25), make_split(16, 9, 9, 16),
            make_split(1, 40, 40, 69), make_split(5, 0, 1, 74), make_split(5, 0, 3, 73) }) {
        splits.push_back(custom);
    }
    return splits;
}

std::string describe_choice(int race, int sex, const ProfessionPoints::Split& points, unsigned int seed)
{
    std::ostringstream text;
    text << "race " << race << " sex " << sex << " points";
    for (int profession = PROF_MAGE; profession <= PROF_WARRIOR; ++profession) {
        text << " " << points[profession];
    }
    text << " seed " << seed;
    return text.str();
}

template <typename Values>
void describe_values(std::ostream& text, const char* name, const Values& values)
{
    text << name << " (" << values.size() << ")";
    for (const typename Values::value_type& value : values) {
        text << " " << value;
    }
    text << "\n";
}

void describe_abilities(std::ostream& text, const char* name, const CharacterRecord::Abilities& abilities)
{
    text << name << " str " << abilities.strength << " lea " << abilities.learning << " int " << abilities.intelligence
         << " wil " << abilities.will << " dex " << abilities.dexterity << " con " << abilities.constitution << " hit "
         << abilities.hit << " mana " << abilities.mana << " move " << abilities.move << "\n";
}

void describe_points(std::ostream& text, const CharacterRecord::Points& points)
{
    describe_values(text, "body part hits", points.bodypart_hit);
    text << "gold " << points.gold << " experience " << points.experience << " spirit " << points.spirit
         << "\nregeneration " << points.mana_regen << " " << points.health_regen << " " << points.move_regen
         << " energy " << points.energy_regen << "\noffense " << points.offense << " damage " << points.damage
         << " parry " << points.parry << " dodge " << points.dodge << " encumbrance " << points.encumbrance
         << "\nwillpower " << points.willpower << " spell pen " << points.spell_pen << " spell power "
         << points.spell_power << "\n";
}

void describe_color(std::ostream& text, const rots::persistence_dto::ColorValue& color)
{
    text << " " << color.mode << " " << color.value << " " << color.red << "/" << color.green << "/" << color.blue;
}

// Every field of a character record but the document it was read from.
std::string describe_record(const CharacterRecord& character)
{
    std::ostringstream text;
    text << "schema " << character.schema_version << " id " << character.persistent_id.value() << "\nname "
         << character.name << "\ntitle " << character.title << "\ndescription " << character.description
         << "\nload room " << character.load_room.value() << " race " << character.race << " level " << character.level
         << " last logon " << character.last_logon << "\n";
    for (const CharacterRecord::Profession& profession : character.professions) {
        text << "profession level " << profession.level << " points " << profession.points << " coeff "
             << profession.coeff << " experience " << profession.experience << "\n";
    }
    describe_values(text, "skills", character.skills);
    describe_values(text, "talks", character.talks);
    describe_abilities(text, "current", character.temporary_abilities);
    describe_abilities(text, "rolled", character.rolled_abilities);
    describe_points(text, character.points);
    text << "sex " << character.sex << " body type " << character.bodytype << " language " << character.language
         << " hometown " << character.hometown << "\nweight " << character.weight << " height " << character.height
         << " alignment " << character.alignment << "\nmini level " << character.mini_level << " of "
         << character.max_mini_level << " practices " << character.spells_to_learn << " rerolls " << character.rerolls
         << "\nwimp " << character.wimp_level << " freeze " << character.freeze_level << " perception "
         << character.raw_perception << "/" << character.perception << " morale " << character.morale
         << "\nowner kind " << character.owner.index() << " id "
         << rots::persistence_dto::referenced_id(character.owner) << " leg encumbrance " << character.leg_encumbrance
         << " roleplay " << character.rp_flag << "\ntactics " << character.tactics << " shooting "
         << character.shooting << " casting " << character.casting << " specialization " << character.specialization
         << "\nplayed " << character.played_seconds << " retired " << character.retired_on << " conditions "
         << character.drunk << " " << character.full << " " << character.thirst << "\nbirth " << character.birth
         << " will teach " << character.will_teach << " color mask " << character.color_mask << " two handed "
         << character.two_handed << " affects " << character.affects.size() << "\n";
    for (const auto& [slot, color] : character.colors) {
        text << "color " << slot;
        describe_color(text, color.foreground);
        describe_color(text, color.background);
        text << "\n";
    }
    describe_values(text, "player flags", character.player_flags);
    describe_values(text, "preferences", character.preference_flags);
    describe_values(text, "affected flags", character.affected_flags);
    describe_values(text, "hide flags", character.hide_flags);
    return text.str();
}

// The server's JSON document for stored.
std::string server_document(const char_file_u& stored)
{
    return character_json::serialize_character_to_json(character_json::character_data_from_store(stored));
}

// Decodes a document as a record that no longer remembers its source, so encoding it writes a
// fresh document.
template <typename Record>
Record decode_fresh(codec::Result<Record> (&decode)(std::string_view), const std::string& document)
{
    const codec::Result<Record> decoded = decode(document);
    if (!decoded) {
        ADD_FAILURE() << "The codec refused the server's document:\n"
                      << document;
        return { };
    }
    Record record = *decoded.value();
    record.source_json.clear();
    return record;
}

template <typename Record>
std::string encode(codec::Result<std::string> (&encode_record)(const Record&), const Record& record)
{
    const codec::Result<std::string> encoded = encode_record(record);
    if (!encoded) {
        ADD_FAILURE() << "The codec refused to write the record.";
        return { };
    }
    return *encoded.value();
}

// The document the server writes after reading one written by the codec.
std::string rewritten_by_server(const std::string& document)
{
    character_json::CharacterData read_back;
    std::string error_message;
    if (!character_json::deserialize_character_from_json(document, &read_back, &error_message)) {
        ADD_FAILURE() << error_message;
        return { };
    }
    return character_json::serialize_character_to_json(read_back);
}

// Creates a character through the library from this seed of the server's random stream, leaving
// the stream where creation stopped drawing.
InitialCharacterBundle create_in_library(
    const CreationChoice& choice, unsigned int seed, std::time_t created_at, const std::string& birth_time_text)
{
    std::string error_message;
    const std::optional<ProfessionPoints> points = ProfessionPoints::create(choice.points, error_message);
    if (!points) {
        ADD_FAILURE() << error_message;
        return { };
    }
    std::srand(seed);
    rots::dice::StdlibRandomSource random;
    const rots::outcome::Outcome<InitialCharacterBundle, creation::CreationError> created = creation::CharacterInitializer(random).materialize(
        { std::string(CHARACTER_NAME), choice.sex, choice.race, *points },
        rots::domain_ids::PersistentId { static_cast<std::uint32_t>(NEW_IDNUM) },
        rots::domain_ids::RoomVnum { login_tests::LOAD_ROOM_VNUM }, created_at, birth_time_text);
    if (!created) {
        ADD_FAILURE() << "The library refused the character.";
        return { };
    }
    return *created.value();
}

// What creations_agree compares. Comparing the documents is slow.
enum class Comparison {
    RECORDS, // The records both sides make.
    RECORDS_AND_DOCUMENTS // Also the documents the records save to.
};

// Compares both creations of one choice and seed, and returns whether they agree.
bool creations_agree(const CreationChoice& choice, unsigned int seed, Comparison comparison)
{
    const std::time_t started_at = std::time(nullptr);
    char_file_u stored = create_on_server_from_seed(choice.race, choice.sex, choice.points, seed);
    const int next_server_draw = std::rand();
    const std::time_t finished_at = std::time(nullptr);

    // The server samples its clock separately for each field. Compare the same creation even
    // when a second elapsed between samples, keeping the random stream from that one run.
    EXPECT_GE(stored.birth, started_at);
    EXPECT_GE(stored.last_logon, stored.birth);
    EXPECT_LE(stored.last_logon, finished_at);
    EXPECT_GE(stored.played, 0);
    EXPECT_LE(stored.played, finished_at - stored.birth);
    stored.last_logon = stored.birth;
    stored.played = 0;
    stored.specials2.wimp_level = DIALOGUE_WIMP_LEVEL;
    const CharacterRecord library_character = create_in_library(choice, seed, stored.birth, "").character;
    const int next_library_draw = std::rand();
    EXPECT_EQ(next_library_draw, next_server_draw);

    const std::string document = server_document(stored);
    const CharacterRecord server_character = decode_fresh(codec::decode_character, document);
    EXPECT_EQ(describe_record(library_character), describe_record(server_character));

    if (comparison == Comparison::RECORDS_AND_DOCUMENTS) {
        const std::string library_document = encode(codec::encode_character, library_character);
        EXPECT_EQ(library_document, encode(codec::encode_character, server_character));
        EXPECT_EQ(rewritten_by_server(library_document), document);
    }
    return !::testing::Test::HasFailure();
}

// The parameter is the race to create.
class CharacterCreationParity : public ::testing::TestWithParam<int> { };

std::string read_file(const std::string& path)
{
    std::ifstream file(path, std::ios::binary);
    EXPECT_TRUE(file.is_open()) << path;
    return { std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>() };
}

// The local time as the server writes it in exploit records.
std::string exploit_time_text(std::time_t moment)
{
    std::string text = std::asctime(std::localtime(&moment));
    text.pop_back();
    return text;
}

// Creates a character through introduce_char(), which writes its three files. The parameter is
// the race.
class IntroducedCharacterParity : public login_tests::LoginWorldTest, public ::testing::WithParamInterface<int> {
protected:
    void SetUp() override
    {
        ASSERT_NO_FATAL_FAILURE(LoginWorldTest::SetUp());
        // The first player ever would become an implementor.
        create_entry("boromir");
        create_entry("faramir");
    }

    // Runs introduce_char() for choice as the creation dialogue does.
    void introduce(const CreationChoice& choice)
    {
        login_tests::TestConnection connection(CON_LATIN);
        char_data* const character = make_chosen_character(choice).release();
        register_pc_char(character);
        character->desc = &connection.descriptor();
        connection.descriptor().character = character;
        WIMP_LEVEL(character) = DIALOGUE_WIMP_LEVEL;
        EXPECT_TRUE(introduce_char(&connection.descriptor())) << connection.output();
        EXPECT_EQ(connection.output(), login_tests::MORTAL_MOTD);
    }

    // The highest player id before the character is created.
    rots_tests::ScopedGlobal<long> highest_idnum { top_idnum, PREVIOUS_IDNUM };
};

} // namespace

TEST_P(CharacterCreationParity, EverySeedGivesTheServersCharacterAndLeavesTheStreamWhereItDoes)
{
    const ScopedRandomStream random_stream;
    const std::vector<ProfessionPoints::Split> splits = splits_to_compare();
    ASSERT_EQ(standard_classes().size(), 10u);
    unsigned int seed = 1000u * GetParam();
    for (const int sex : { SEX_MALE, SEX_FEMALE }) {
        for (const ProfessionPoints::Split& points : splits) {
            for (unsigned int count = 0; count < SEEDS_PER_SPLIT; ++count) {
                ++seed;
                Comparison comparison = Comparison::RECORDS;
                if (count == 0) {
                    comparison = Comparison::RECORDS_AND_DOCUMENTS;
                }
                ASSERT_TRUE(creations_agree({ GetParam(), sex, points }, seed, comparison))
                    << describe_choice(GetParam(), sex, points, seed);
            }
        }
    }
}

INSTANTIATE_TEST_SUITE_P(EveryRace, CharacterCreationParity, ::testing::ValuesIn(CREATION_RACES));

TEST_P(IntroducedCharacterParity, TheThreeFilesOfANewCharacterHoldTheLibrarysRecords)
{
    const ScopedRandomStream random_stream;
    const ScopedStartRooms start_rooms(GetParam());
    const CreationChoice choice { GetParam(), SEX_FEMALE, class_points("Conjurer") };
    const unsigned int seed = 77u + GetParam();
    clear_test_random_values();
    std::srand(seed);
    const std::time_t started_at = std::time(nullptr);
    introduce(choice);
    const std::time_t finished_at = std::time(nullptr);

    const std::string name(CHARACTER_NAME);
    CharacterRecord server_character = decode_fresh(codec::decode_character,
        read_file(account::account_character_player_path(".", login_tests::ACCOUNT_NAME, name)));
    const InventoryBundleRecord server_inventory = decode_fresh(codec::decode_inventory,
        read_file(account::account_character_object_path(".", login_tests::ACCOUNT_NAME, name)));
    const ExploitHistory server_exploits = decode_fresh(codec::decode_exploits,
        read_file(account::account_character_exploits_path(".", login_tests::ACCOUNT_NAME, name)));

    // The clock may tick while the server writes, so its later times are bounded rather than fixed.
    const std::int64_t birth = server_character.birth;
    ASSERT_GE(birth, started_at);
    ASSERT_LE(birth, finished_at);
    EXPECT_GE(server_character.played_seconds, 0);
    EXPECT_GE(server_character.last_logon, birth);
    EXPECT_LE(server_character.last_logon, finished_at);
    EXPECT_LE(server_character.played_seconds, finished_at - birth);
    server_character.last_logon = birth;
    server_character.played_seconds = 0;
    ASSERT_EQ(server_exploits.entries.size(), 1u);
    std::time_t recorded_at = static_cast<std::time_t>(birth);
    while (recorded_at < finished_at && exploit_time_text(recorded_at) != server_exploits.entries.front().time_text) {
        ++recorded_at;
    }

    const InitialCharacterBundle bundle
        = create_in_library(choice, seed, static_cast<std::time_t>(birth), exploit_time_text(recorded_at));
    EXPECT_EQ(describe_record(bundle.character), describe_record(server_character));
    EXPECT_EQ(encode(codec::encode_character, bundle.character), encode(codec::encode_character, server_character));

    EXPECT_EQ(server_inventory.rent_code, RENT_CRASH);
    EXPECT_TRUE(server_inventory.objects.empty());
    EXPECT_EQ(bundle.inventory.board_points, server_inventory.board_points);
    EXPECT_EQ(encode(codec::encode_inventory, bundle.inventory), encode(codec::encode_inventory, server_inventory));

    EXPECT_EQ(server_exploits.entries.front().type, EXPLOIT_BIRTH);
    EXPECT_EQ(encode(codec::encode_exploits, bundle.exploits), encode(codec::encode_exploits, server_exploits));
}

INSTANTIATE_TEST_SUITE_P(EveryRace, IntroducedCharacterParity, ::testing::ValuesIn(CREATION_RACES));
