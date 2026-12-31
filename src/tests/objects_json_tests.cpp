#include "../objects_json.h"

#include <gtest/gtest.h>

#include <cstring>
#include <functional>
#include <limits>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {

objects_json::ObjectRecord make_object_record(int item_number, int wear_pos)
{
    objects_json::ObjectRecord record;
    record.item_number = item_number;
    record.values = { 1, 2, 3, 4, 5 };
    record.extra_flags = 42;
    record.weight = 8;
    record.timer = 9;
    record.bitvector = 1234;
    record.affects[0].location = APPLY_STR;
    record.affects[0].modifier = 2;
    record.affects[1].location = APPLY_OB;
    record.affects[1].modifier = 5;
    record.wear_pos = wear_pos;
    record.loaded_by = 101;
    return record;
}

objects_json::ObjectSaveData make_object_save_data()
{
    objects_json::ObjectSaveData data;
    data.rent.time = 1700000000;
    data.rent.rentcode = RENT_CRASH;
    data.rent.net_cost_per_hour = 25;
    data.rent.gold = 500;
    data.rent.nitems = 2;
    data.rent.spare0 = 1;
    data.rent.spare7 = 7;
    data.objects.push_back(make_object_record(1200, WEAR_HEAD));
    data.objects.push_back(make_object_record(1201, MAX_WEAR));
    data.board_points[0] = 11;
    data.board_points[1] = 22;
    data.aliases.push_back({ "assist", "kill orc" });
    data.aliases.push_back({ "retreat", "flee" });

    objects_json::FollowerData follower;
    follower.fol_vnum = 4001;
    follower.mount_vnum = 0;
    follower.wimpy = 12;
    follower.exp = 3456;
    follower.flag_config = 2;
    follower.objects.push_back(make_object_record(2200, WEAR_BODY));
    data.followers.push_back(std::move(follower));
    return data;
}

void expect_object_save_data_equal(const objects_json::ObjectSaveData& expected, const objects_json::ObjectSaveData& actual)
{
    EXPECT_EQ(actual.version, expected.version);
    EXPECT_EQ(actual.rent.time, expected.rent.time);
    EXPECT_EQ(actual.rent.rentcode, expected.rent.rentcode);
    EXPECT_EQ(actual.rent.net_cost_per_hour, expected.rent.net_cost_per_hour);
    EXPECT_EQ(actual.rent.gold, expected.rent.gold);
    EXPECT_EQ(actual.rent.nitems, expected.rent.nitems);
    EXPECT_EQ(actual.rent.spare0, expected.rent.spare0);
    EXPECT_EQ(actual.rent.spare7, expected.rent.spare7);
    EXPECT_EQ(actual.board_points, expected.board_points);

    ASSERT_EQ(actual.objects.size(), expected.objects.size());
    for (size_t index = 0; index < expected.objects.size(); ++index) {
        const auto& expected_object = expected.objects[index];
        const auto& actual_object = actual.objects[index];
        EXPECT_EQ(actual_object.item_number, expected_object.item_number);
        EXPECT_EQ(actual_object.values, expected_object.values);
        EXPECT_EQ(actual_object.extra_flags, expected_object.extra_flags);
        EXPECT_EQ(actual_object.weight, expected_object.weight);
        EXPECT_EQ(actual_object.timer, expected_object.timer);
        EXPECT_EQ(actual_object.bitvector, expected_object.bitvector);
        EXPECT_EQ(actual_object.wear_pos, expected_object.wear_pos);
        EXPECT_EQ(actual_object.loaded_by, expected_object.loaded_by);
        EXPECT_EQ(actual_object.version, expected_object.version);
        ASSERT_EQ(actual_object.enchants.size(), expected_object.enchants.size());
        for (size_t enchant_index = 0; enchant_index < expected_object.enchants.size(); ++enchant_index) {
            EXPECT_EQ(actual_object.enchants[enchant_index].type, expected_object.enchants[enchant_index].type);
            EXPECT_EQ(actual_object.enchants[enchant_index].align, expected_object.enchants[enchant_index].align);
            EXPECT_EQ(actual_object.enchants[enchant_index].amount, expected_object.enchants[enchant_index].amount);
        }
        EXPECT_EQ(actual_object.affects.size(), expected_object.affects.size());
        for (size_t affect_index = 0; affect_index < expected_object.affects.size(); ++affect_index) {
            EXPECT_EQ(actual_object.affects[affect_index].location, expected_object.affects[affect_index].location);
            EXPECT_EQ(actual_object.affects[affect_index].modifier, expected_object.affects[affect_index].modifier);
        }
    }

    ASSERT_EQ(actual.aliases.size(), expected.aliases.size());
    for (size_t index = 0; index < expected.aliases.size(); ++index) {
        EXPECT_EQ(actual.aliases[index].keyword, expected.aliases[index].keyword);
        EXPECT_EQ(actual.aliases[index].command, expected.aliases[index].command);
    }

    ASSERT_EQ(actual.followers.size(), expected.followers.size());
    for (size_t index = 0; index < expected.followers.size(); ++index) {
        const auto& expected_follower = expected.followers[index];
        const auto& actual_follower = actual.followers[index];
        EXPECT_EQ(actual_follower.fol_vnum, expected_follower.fol_vnum);
        EXPECT_EQ(actual_follower.mount_vnum, expected_follower.mount_vnum);
        EXPECT_EQ(actual_follower.wimpy, expected_follower.wimpy);
        EXPECT_EQ(actual_follower.exp, expected_follower.exp);
        EXPECT_EQ(actual_follower.flag_config, expected_follower.flag_config);
        EXPECT_EQ(actual_follower.spare1, expected_follower.spare1);
        EXPECT_EQ(actual_follower.spare2, expected_follower.spare2);
        ASSERT_EQ(actual_follower.objects.size(), expected_follower.objects.size());
        for (size_t object_index = 0; object_index < expected_follower.objects.size(); ++object_index) {
            EXPECT_EQ(actual_follower.objects[object_index].item_number, expected_follower.objects[object_index].item_number);
            EXPECT_EQ(actual_follower.objects[object_index].wear_pos, expected_follower.objects[object_index].wear_pos);
            EXPECT_EQ(actual_follower.objects[object_index].version, expected_follower.objects[object_index].version);
            EXPECT_EQ(actual_follower.objects[object_index].enchants.size(), expected_follower.objects[object_index].enchants.size());
        }
    }
}

} // namespace

TEST(ObjectsJson, SerializesAndDeserializesBinaryRoundTrip)
{
    const objects_json::ObjectSaveData original = make_object_save_data();

    std::string bytes;
    std::string error_message;
    ASSERT_TRUE(objects_json::object_save_data_to_binary(original, &bytes, &error_message)) << error_message;

    objects_json::ObjectSaveData parsed;
    ASSERT_TRUE(objects_json::object_save_data_from_binary(bytes, &parsed, &error_message)) << error_message;

    EXPECT_EQ(parsed.rent.rentcode, RENT_CRASH);
    ASSERT_EQ(parsed.objects.size(), 2u);
    EXPECT_EQ(parsed.objects[0].item_number, 1200);
    EXPECT_EQ(parsed.objects[0].wear_pos, WEAR_HEAD);
    EXPECT_EQ(parsed.board_points[1], 22);
    ASSERT_EQ(parsed.aliases.size(), 2u);
    EXPECT_EQ(parsed.aliases[0].keyword, "assist");
    EXPECT_EQ(parsed.aliases[0].command, "kill orc");
    ASSERT_EQ(parsed.followers.size(), 1u);
    EXPECT_EQ(parsed.followers[0].fol_vnum, 4001);
    ASSERT_EQ(parsed.followers[0].objects.size(), 1u);
    EXPECT_EQ(parsed.followers[0].objects[0].item_number, 2200);
}

TEST(ObjectsJson, SerializesAndDeserializesJsonRoundTrip)
{
    const objects_json::ObjectSaveData original = make_object_save_data();
    const std::string json = objects_json::serialize_objects_to_json(original);

    objects_json::ObjectSaveData parsed;
    std::string error_message;
    ASSERT_TRUE(objects_json::deserialize_objects_from_json(json, &parsed, &error_message)) << error_message;

    EXPECT_EQ(parsed.rent.time, original.rent.time);
    EXPECT_EQ(parsed.rent.net_cost_per_hour, original.rent.net_cost_per_hour);
    ASSERT_EQ(parsed.objects.size(), original.objects.size());
    EXPECT_EQ(parsed.objects[1].item_number, original.objects[1].item_number);
    EXPECT_EQ(parsed.aliases[1].command, original.aliases[1].command);
    EXPECT_EQ(parsed.followers[0].objects[0].wear_pos, original.followers[0].objects[0].wear_pos);
}

TEST(ObjectsJson, PreservesObjectAliasAndFollowerOrderingAcrossJsonRoundTrip)
{
    const objects_json::ObjectSaveData original = make_object_save_data();
    const std::string json = objects_json::serialize_objects_to_json(original);

    objects_json::ObjectSaveData parsed;
    std::string error_message;
    ASSERT_TRUE(objects_json::deserialize_objects_from_json(json, &parsed, &error_message)) << error_message;

    expect_object_save_data_equal(original, parsed);
}

TEST(ObjectsJson, SerializesAndDeserializesEmptyObjectSaveData)
{
    objects_json::ObjectSaveData original;
    std::string error_message;

    std::string bytes;
    ASSERT_TRUE(objects_json::object_save_data_to_binary(original, &bytes, &error_message)) << error_message;

    objects_json::ObjectSaveData parsed_from_binary;
    ASSERT_TRUE(objects_json::object_save_data_from_binary(bytes, &parsed_from_binary, &error_message)) << error_message;
    expect_object_save_data_equal(original, parsed_from_binary);

    const std::string json = objects_json::serialize_objects_to_json(original);
    objects_json::ObjectSaveData parsed_from_json;
    ASSERT_TRUE(objects_json::deserialize_objects_from_json(json, &parsed_from_json, &error_message)) << error_message;
    expect_object_save_data_equal(original, parsed_from_json);
}

TEST(ObjectsJson, DeserializesLegacyBinaryWithoutFollowerSectionAsNoFollowers)
{
    objects_json::ObjectSaveData original = make_object_save_data();
    original.followers.clear();

    std::string bytes;
    std::string error_message;
    ASSERT_TRUE(objects_json::object_save_data_to_binary(original, &bytes, &error_message)) << error_message;
    ASSERT_GT(bytes.size(), sizeof(follower_file_elem));
    bytes.erase(bytes.size() - sizeof(follower_file_elem));

    objects_json::ObjectSaveData parsed;
    EXPECT_FALSE(objects_json::object_save_data_from_binary(bytes, &parsed, &error_message));
    EXPECT_NE(error_message.find("Truncated objects data while reading follower record"), std::string::npos);

    bool accepted_missing_follower_section = false;
    ASSERT_TRUE(objects_json::legacy_object_save_data_from_binary(bytes, &parsed, &accepted_missing_follower_section, &error_message)) << error_message;
    EXPECT_TRUE(accepted_missing_follower_section);

    EXPECT_TRUE(parsed.followers.empty())
        << "Older object saves may end after aliases before follower persistence existed.";
    ASSERT_EQ(parsed.objects.size(), original.objects.size());
    EXPECT_EQ(parsed.objects[0].item_number, original.objects[0].item_number);
    ASSERT_EQ(parsed.aliases.size(), original.aliases.size());
    EXPECT_EQ(parsed.aliases[0].keyword, original.aliases[0].keyword);
    EXPECT_EQ(parsed.aliases[0].command, original.aliases[0].command);
}

TEST(ObjectsJson, LegacyBinaryStillRejectsMissingFollowerSentinelAfterFollowerRecords)
{
    objects_json::ObjectSaveData original = make_object_save_data();

    std::string bytes;
    std::string error_message;
    ASSERT_TRUE(objects_json::object_save_data_to_binary(original, &bytes, &error_message)) << error_message;
    ASSERT_GT(bytes.size(), sizeof(follower_file_elem));
    bytes.erase(bytes.size() - sizeof(follower_file_elem));

    objects_json::ObjectSaveData parsed;
    bool accepted_missing_follower_section = false;
    EXPECT_FALSE(objects_json::legacy_object_save_data_from_binary(bytes, &parsed, &accepted_missing_follower_section, &error_message));
    EXPECT_FALSE(accepted_missing_follower_section);
    EXPECT_NE(error_message.find("Truncated objects data while reading follower record"), std::string::npos);
}

TEST(ObjectsJson, LegacyShortIdsOverrideTheWideFieldForPlayerAndFollowerObjects)
{
    objects_json::ObjectSaveData expected = make_object_save_data();
    std::string bytes;
    std::string error;
    ASSERT_TRUE(objects_json::object_save_data_to_binary(expected, &bytes, &error)) << error;

    // This fixture has no extra version or enchant records. The last follower
    // object precedes the object sentinel and the final follower sentinel.
    constexpr size_t tail = sizeof(follower_file_elem) + 2 * sizeof(obj_file_elem);
    ASSERT_GE(bytes.size(), sizeof(rent_info) + sizeof(obj_file_elem) + tail);
    const auto replace_short_id = [&](size_t offset, sh_int short_id, int wide_id) {
        obj_file_elem record {};
        std::memcpy(&record, bytes.data() + offset, sizeof(record));
        ASSERT_EQ(wide_id, record.item_number);
        record.item_number_deprecated = short_id;
        std::memcpy(bytes.data() + offset, &record, sizeof(record));
    };
    ASSERT_NO_FATAL_FAILURE(replace_short_id(sizeof(rent_info), 123, 1200));
    ASSERT_NO_FATAL_FAILURE(replace_short_id(bytes.size() - tail, 456, 2200));
    expected.objects.front().item_number = 123;
    expected.followers.front().objects.front().item_number = 456;

    objects_json::ObjectSaveData strict;
    ASSERT_TRUE(objects_json::object_save_data_from_binary(bytes, &strict, &error)) << error;
    expect_object_save_data_equal(expected, strict);
    objects_json::ObjectSaveData legacy;
    bool missing = true;
    ASSERT_TRUE(objects_json::legacy_object_save_data_from_binary(bytes, &legacy, &missing, &error)) << error;
    EXPECT_FALSE(missing);
    expect_object_save_data_equal(expected, legacy);
}

TEST(ObjectsJson, FailedBinaryReadsPreserveThePreviousSaveInBothModes)
{
    objects_json::ObjectSaveData previous = make_object_save_data();
    previous.rent.gold = 777;
    previous.aliases.clear();
    previous.followers.clear();
    std::string bytes;
    std::string error;
    ASSERT_TRUE(objects_json::object_save_data_to_binary(make_object_save_data(), &bytes, &error)) << error;
    const auto reject = [&](const std::string& input, const char* diagnostic) {
        SCOPED_TRACE(diagnostic);
        objects_json::ObjectSaveData parsed = previous;
        error.clear();
        EXPECT_FALSE(objects_json::object_save_data_from_binary(input, &parsed, &error));
        EXPECT_NE(std::string::npos, error.find(diagnostic)) << error;
        expect_object_save_data_equal(previous, parsed);
        bool missing = true;
        error.clear();
        parsed = previous;
        EXPECT_FALSE(objects_json::legacy_object_save_data_from_binary(input, &parsed, &missing, &error));
        EXPECT_FALSE(missing);
        EXPECT_NE(std::string::npos, error.find(diagnostic)) << error;
        expect_object_save_data_equal(previous, parsed);
    };
    reject(bytes + "!", "unexpected trailing bytes");
    reject(bytes.substr(0, bytes.size() - 1), "Truncated objects data while reading follower record");
    const std::size_t command = bytes.find("kill orc");
    ASSERT_NE(std::string::npos, command);
    const int invalid_length = -1;
    ASSERT_GE(command, sizeof(invalid_length));
    std::memcpy(bytes.data() + command - sizeof(invalid_length), &invalid_length, sizeof(invalid_length));
    reject(bytes, "Alias command length is malformed");
}

TEST(ObjectsJson, RejectsTruncatedBinaryObjectPayload)
{
    const objects_json::ObjectSaveData original = make_object_save_data();

    std::string bytes;
    std::string error_message;
    ASSERT_TRUE(objects_json::object_save_data_to_binary(original, &bytes, &error_message)) << error_message;
    bytes.pop_back();

    objects_json::ObjectSaveData parsed;
    EXPECT_FALSE(objects_json::object_save_data_from_binary(bytes, &parsed, &error_message));
    EXPECT_NE(error_message.find("Truncated objects data"), std::string::npos);
}

TEST(ObjectsJson, RejectsTruncatedBinaryInsideAliasAndFollowerSections)
{
    const objects_json::ObjectSaveData original = make_object_save_data();

    std::string bytes;
    std::string error_message;
    ASSERT_TRUE(objects_json::object_save_data_to_binary(original, &bytes, &error_message)) << error_message;

    const size_t alias_offset = bytes.find("kill orc");
    ASSERT_NE(alias_offset, std::string::npos);
    std::string alias_truncated = bytes.substr(0, alias_offset + 2);

    objects_json::ObjectSaveData parsed;
    EXPECT_FALSE(objects_json::object_save_data_from_binary(alias_truncated, &parsed, &error_message));
    EXPECT_FALSE(error_message.empty());

    const size_t follower_offset = bytes.find(reinterpret_cast<const char*>(&original.followers[0].fol_vnum), sizeof(original.followers[0].fol_vnum));
    ASSERT_NE(follower_offset, std::string::npos);
    std::string follower_truncated = bytes.substr(0, bytes.size() - sizeof(obj_file_elem) / 2);

    EXPECT_FALSE(objects_json::object_save_data_from_binary(follower_truncated, &parsed, &error_message));
    EXPECT_FALSE(error_message.empty());

    objects_json::ObjectSaveData no_followers = make_object_save_data();
    no_followers.followers.clear();
    ASSERT_TRUE(objects_json::object_save_data_to_binary(no_followers, &bytes, &error_message)) << error_message;
    std::string partial_follower_sentinel = bytes.substr(0, bytes.size() - sizeof(follower_file_elem) / 2);

    EXPECT_FALSE(objects_json::object_save_data_from_binary(partial_follower_sentinel, &parsed, &error_message));
    EXPECT_NE(error_message.find("Truncated objects data while reading follower record"), std::string::npos);
}

TEST(ObjectsJson, RejectsMissingRequiredSectionsInJson)
{
    std::string error_message;
    objects_json::ObjectSaveData parsed;

    const std::string valid_json = objects_json::serialize_objects_to_json(objects_json::ObjectSaveData {});

    std::string missing_board_points_json = valid_json;
    const size_t board_points_start = missing_board_points_json.find("  \"board_points\": [");
    ASSERT_NE(board_points_start, std::string::npos);
    const size_t board_points_end = missing_board_points_json.find("],\n", board_points_start);
    ASSERT_NE(board_points_end, std::string::npos);
    missing_board_points_json.erase(board_points_start, (board_points_end + 3) - board_points_start);

    EXPECT_FALSE(objects_json::deserialize_objects_from_json(missing_board_points_json, &parsed, &error_message));
    EXPECT_NE(error_message.find("required sections"), std::string::npos);

    std::string missing_rent_json = valid_json;
    const size_t rent_start = missing_rent_json.find("  \"rent\": {\n");
    ASSERT_NE(rent_start, std::string::npos);
    const size_t rent_end = missing_rent_json.find("  },\n", rent_start);
    ASSERT_NE(rent_end, std::string::npos);
    missing_rent_json.erase(rent_start, (rent_end + 5) - rent_start);

    EXPECT_FALSE(objects_json::deserialize_objects_from_json(missing_rent_json, &parsed, &error_message));
    EXPECT_NE(error_message.find("required sections"), std::string::npos);
}

TEST(ObjectsJson, RejectsOverlongAliasKeywords)
{
    objects_json::ObjectSaveData data = make_object_save_data();
    data.aliases[0].keyword = "this_alias_keyword_is_too_long";

    std::string bytes;
    std::string error_message;
    EXPECT_FALSE(objects_json::object_save_data_to_binary(data, &bytes, &error_message));
    EXPECT_NE(error_message.find("Alias keyword"), std::string::npos);
}

TEST(ObjectsJson, KeepsALegacyAliasKeywordThatFillsTheEntireFieldReadable)
{
    objects_json::ObjectSaveData data = make_object_save_data();
    data.aliases[0].keyword = "nineteen_characters";

    std::string bytes;
    std::string error_message;
    ASSERT_TRUE(objects_json::object_save_data_to_binary(data, &bytes, &error_message)) << error_message;

    // The legacy save writes the keyword as 20 raw bytes, so an in-game alias of
    // exactly 20 characters leaves no room for a terminator.
    const size_t keyword_offset = bytes.find("nineteen_characters");
    ASSERT_NE(keyword_offset, std::string::npos);
    ASSERT_EQ(bytes[keyword_offset + 19], '\0');
    bytes[keyword_offset + 19] = 'x';

    objects_json::ObjectSaveData parsed;
    ASSERT_TRUE(objects_json::object_save_data_from_binary(bytes, &parsed, &error_message)) << error_message;
    ASSERT_EQ(parsed.aliases.size(), data.aliases.size());
    EXPECT_EQ(parsed.aliases[0].keyword, "nineteen_characters");

    const std::string json = objects_json::serialize_objects_to_json(parsed);
    objects_json::ObjectSaveData round_tripped;
    ASSERT_TRUE(objects_json::deserialize_objects_from_json(json, &round_tripped, &error_message)) << error_message;
    ASSERT_EQ(round_tripped.aliases.size(), data.aliases.size());
    EXPECT_EQ(round_tripped.aliases[0].keyword, "nineteen_characters");
}

TEST(ObjectsJson, ReadsBackAnObjectsFileWrittenWithAnOverlongAliasKeyword)
{
    // The binary reader clamps to 19 now, so nothing NEW can produce this. A file written before
    // that fix can: the JSON writer never length-checked, and migration deleted the legacy .obj
    // behind it. Refusing the file here costs the character its rent, gold, inventory and worn
    // equipment for good, when the only thing wrong is one keyword being a character too long.
    objects_json::ObjectSaveData data = make_object_save_data();
    data.aliases[0].keyword = "nineteen_characters";

    std::string json = objects_json::serialize_objects_to_json(data);
    const std::string written = "\"keyword\": \"nineteen_characters\"";
    const size_t at = json.find(written);
    ASSERT_NE(at, std::string::npos);
    json.replace(at, written.size(), "\"keyword\": \"nineteen_characters_x\"");

    objects_json::ObjectSaveData parsed;
    std::string error_message;
    ASSERT_TRUE(objects_json::deserialize_objects_from_json(json, &parsed, &error_message)) << error_message;
    ASSERT_FALSE(parsed.aliases.empty());
    EXPECT_EQ(parsed.aliases[0].keyword, "nineteen_characters")
        << "kept to what the game can store, rather than losing the whole file";
}

TEST(ObjectsJson, RejectsOutOfRangeNarrowedFields)
{
    objects_json::ObjectSaveData data = make_object_save_data();
    data.objects[0].values[0] = std::numeric_limits<sh_int>::max() + 1;

    std::string bytes;
    std::string error_message;
    EXPECT_FALSE(objects_json::object_save_data_to_binary(data, &bytes, &error_message));
    EXPECT_NE(error_message.find("object.value"), std::string::npos);

    data = make_object_save_data();
    data.objects[0].affects[0].location = 999;
    EXPECT_FALSE(objects_json::object_save_data_to_binary(data, &bytes, &error_message));
    EXPECT_NE(error_message.find("object.affects.location"), std::string::npos);

    data = make_object_save_data();
    data.board_points[0] = std::numeric_limits<sh_int>::min() - 1;
    EXPECT_FALSE(objects_json::object_save_data_to_binary(data, &bytes, &error_message));
    EXPECT_NE(error_message.find("board_point"), std::string::npos);

    data = make_object_save_data();
    data.rent.spare1 = std::numeric_limits<sh_int>::max() + 1;
    EXPECT_FALSE(objects_json::object_save_data_to_binary(data, &bytes, &error_message));
    EXPECT_NE(error_message.find("rent.spare1"), std::string::npos);

    data = make_object_save_data();
    data.rent.spare2 = std::numeric_limits<sh_int>::min() - 1;
    EXPECT_FALSE(objects_json::object_save_data_to_binary(data, &bytes, &error_message));
    EXPECT_NE(error_message.find("rent.spare2"), std::string::npos);

    data = make_object_save_data();
    data.objects[0].wear_pos = std::numeric_limits<sh_int>::max() + 1;
    EXPECT_FALSE(objects_json::object_save_data_to_binary(data, &bytes, &error_message));
    EXPECT_NE(error_message.find("object.wear_pos"), std::string::npos);
}

TEST(ObjectsJson, RejectsWrongTypedNestedJsonForAliasFollowerAndObjectFields)
{
    objects_json::ObjectSaveData parsed;
    std::string error_message;

    EXPECT_FALSE(objects_json::deserialize_objects_from_json(
        "{\n"
        "  \"version\": 1,\n"
        "  \"rent\": {},\n"
        "  \"objects\": {},\n"
        "  \"board_points\": [0, 0, 0, 0, 0],\n"
        "  \"aliases\": [],\n"
        "  \"followers\": []\n"
        "}\n",
        &parsed, &error_message));
    EXPECT_FALSE(error_message.empty());

    EXPECT_FALSE(objects_json::deserialize_objects_from_json(
        "{\n"
        "  \"version\": 1,\n"
        "  \"rent\": {},\n"
        "  \"objects\": [],\n"
        "  \"board_points\": [0, 0, 0, 0, 0],\n"
        "  \"aliases\": {\"keyword\": \"assist\"},\n"
        "  \"followers\": []\n"
        "}\n",
        &parsed, &error_message));
    EXPECT_FALSE(error_message.empty());

    EXPECT_FALSE(objects_json::deserialize_objects_from_json(
        "{\n"
        "  \"version\": 1,\n"
        "  \"rent\": {},\n"
        "  \"objects\": [],\n"
        "  \"board_points\": [0, 0, 0, 0, 0],\n"
        "  \"aliases\": [],\n"
        "  \"followers\": {\"fol_vnum\": 1}\n"
        "}\n",
        &parsed, &error_message));
    EXPECT_FALSE(error_message.empty());
}

TEST(ObjectsJson, RejectsMissingRequiredNestedAliasObjectAndFollowerFields)
{
    objects_json::ObjectSaveData parsed;
    std::string error_message;

    EXPECT_FALSE(objects_json::deserialize_objects_from_json(
        "{\n"
        "  \"version\": 1,\n"
        "  \"rent\": {\n"
        "    \"time\": 1,\n"
        "    \"net_cost_per_diem\": 2,\n"
        "    \"gold\": 3,\n"
        "    \"account\": 4,\n"
        "    \"nitems\": 5,\n"
        "    \"spare0\": 6,\n"
        "    \"spare1\": 7,\n"
        "    \"spare2\": 8\n"
        "  },\n"
        "  \"objects\": [],\n"
        "  \"board_points\": [0, 0, 0, 0, 0],\n"
        "  \"aliases\": [{\"keyword\": \"assist\"}],\n"
        "  \"followers\": []\n"
        "}\n",
        &parsed, &error_message));
    EXPECT_FALSE(error_message.empty());

    EXPECT_FALSE(objects_json::deserialize_objects_from_json(
        "{\n"
        "  \"version\": 1,\n"
        "  \"rent\": {\n"
        "    \"time\": 1,\n"
        "    \"net_cost_per_diem\": 2,\n"
        "    \"gold\": 3,\n"
        "    \"account\": 4,\n"
        "    \"nitems\": 5,\n"
        "    \"spare0\": 6,\n"
        "    \"spare1\": 7,\n"
        "    \"spare2\": 8\n"
        "  },\n"
        "  \"objects\": [{\n"
        "    \"values\": [0, 0, 0, 0],\n"
        "    \"extra_flags\": 1,\n"
        "    \"weight\": 2,\n"
        "    \"timer\": 3,\n"
        "    \"bitvector\": 4,\n"
        "    \"wear_pos\": 5,\n"
        "    \"loaded_by\": 6,\n"
        "    \"affects\": [{\"location\": 0, \"modifier\": 0}, {\"location\": 0, \"modifier\": 0}, {\"location\": 0, \"modifier\": 0}]\n"
        "  }],\n"
        "  \"board_points\": [0, 0, 0, 0, 0],\n"
        "  \"aliases\": [],\n"
        "  \"followers\": []\n"
        "}\n",
        &parsed, &error_message));
    EXPECT_FALSE(error_message.empty());

    EXPECT_FALSE(objects_json::deserialize_objects_from_json(
        "{\n"
        "  \"version\": 1,\n"
        "  \"rent\": {\n"
        "    \"time\": 1,\n"
        "    \"net_cost_per_diem\": 2,\n"
        "    \"gold\": 3,\n"
        "    \"account\": 4,\n"
        "    \"nitems\": 5,\n"
        "    \"spare0\": 6,\n"
        "    \"spare1\": 7,\n"
        "    \"spare2\": 8\n"
        "  },\n"
        "  \"objects\": [],\n"
        "  \"board_points\": [0, 0, 0, 0, 0],\n"
        "  \"aliases\": [],\n"
        "  \"followers\": [{\n"
        "    \"mount_vnum\": 2,\n"
        "    \"wimpy\": 3,\n"
        "    \"exp\": 4,\n"
        "    \"flag_config\": 5,\n"
        "    \"spare1\": 6,\n"
        "    \"spare2\": 7\n"
        "  }]\n"
        "}\n",
        &parsed, &error_message));
    EXPECT_FALSE(error_message.empty());
}

TEST(ObjectsJson, RejectsMissingRequiredObjectAffectFields)
{
    objects_json::ObjectSaveData parsed;
    std::string error_message;

    EXPECT_FALSE(objects_json::deserialize_objects_from_json(
        "{\n"
        "  \"version\": 1,\n"
        "  \"rent\": {\n"
        "    \"time\": 1,\n"
        "    \"net_cost_per_diem\": 2,\n"
        "    \"gold\": 3,\n"
        "    \"account\": 4,\n"
        "    \"nitems\": 5,\n"
        "    \"spare0\": 6,\n"
        "    \"spare1\": 7,\n"
        "    \"spare2\": 8\n"
        "  },\n"
        "  \"objects\": [{\n"
        "    \"item_number\": 100,\n"
        "    \"values\": [0, 0, 0, 0],\n"
        "    \"extra_flags\": 1,\n"
        "    \"weight\": 2,\n"
        "    \"timer\": 3,\n"
        "    \"bitvector\": 4,\n"
        "    \"wear_pos\": 5,\n"
        "    \"loaded_by\": 6,\n"
        "    \"affects\": [{\"location\": 0}, {\"location\": 0, \"modifier\": 0}, {\"location\": 0, \"modifier\": 0}]\n"
        "  }],\n"
        "  \"board_points\": [0, 0, 0, 0, 0],\n"
        "  \"aliases\": [],\n"
        "  \"followers\": []\n"
        "}\n",
        &parsed, &error_message));
    EXPECT_FALSE(error_message.empty());

    EXPECT_FALSE(objects_json::deserialize_objects_from_json(
        "{\n"
        "  \"version\": 1,\n"
        "  \"rent\": {\n"
        "    \"time\": 1,\n"
        "    \"net_cost_per_diem\": 2,\n"
        "    \"gold\": 3,\n"
        "    \"account\": 4,\n"
        "    \"nitems\": 5,\n"
        "    \"spare0\": 6,\n"
        "    \"spare1\": 7,\n"
        "    \"spare2\": 8\n"
        "  },\n"
        "  \"objects\": [{\n"
        "    \"item_number\": 100,\n"
        "    \"values\": [0, 0, 0, 0],\n"
        "    \"extra_flags\": 1,\n"
        "    \"weight\": 2,\n"
        "    \"timer\": 3,\n"
        "    \"bitvector\": 4,\n"
        "    \"wear_pos\": 5,\n"
        "    \"loaded_by\": 6,\n"
        "    \"affects\": [{\"modifier\": 1}, {\"location\": 0, \"modifier\": 0}, {\"location\": 0, \"modifier\": 0}]\n"
        "  }],\n"
        "  \"board_points\": [0, 0, 0, 0, 0],\n"
        "  \"aliases\": [],\n"
        "  \"followers\": []\n"
        "}\n",
        &parsed, &error_message));
    EXPECT_FALSE(error_message.empty());
}

TEST(ObjectsJson, FirstDifferingFieldIsEmptyForIdenticalData)
{
    const objects_json::ObjectSaveData data = make_object_save_data();
    EXPECT_EQ(objects_json::first_differing_field(data, data), "");
}

TEST(ObjectsJson, FirstDifferingFieldNamesEveryStoredField)
{
    // Migration deletes the legacy .obj once the converted file compares equal, so a field this
    // comparison skips is a field a conversion could drop unnoticed. One case per stored field.
    using Data = objects_json::ObjectSaveData;
    const std::vector<std::pair<std::string, std::function<void(Data*)>>> cases = {
        { "version", [](Data* d) { d->version += 1; } },
        { "rent.time", [](Data* d) { d->rent.time += 1; } },
        { "rent.rentcode", [](Data* d) { d->rent.rentcode += 1; } },
        { "rent.net_cost_per_hour", [](Data* d) { d->rent.net_cost_per_hour += 1; } },
        { "rent.gold", [](Data* d) { d->rent.gold += 1; } },
        { "rent.nitems", [](Data* d) { d->rent.nitems += 1; } },
        { "rent.spare0", [](Data* d) { d->rent.spare0 += 1; } },
        { "rent.spare1", [](Data* d) { d->rent.spare1 += 1; } },
        { "rent.spare2", [](Data* d) { d->rent.spare2 += 1; } },
        { "rent.spare3", [](Data* d) { d->rent.spare3 += 1; } },
        { "rent.spare4", [](Data* d) { d->rent.spare4 += 1; } },
        { "rent.spare5", [](Data* d) { d->rent.spare5 += 1; } },
        { "rent.spare6", [](Data* d) { d->rent.spare6 += 1; } },
        { "rent.spare7", [](Data* d) { d->rent.spare7 += 1; } },
        { "objects.size", [](Data* d) { d->objects.pop_back(); } },
        { "objects[1].item_number", [](Data* d) { d->objects[1].item_number += 1; } },
        { "objects[1].values[4]", [](Data* d) { d->objects[1].values[4] += 1; } },
        { "objects[1].extra_flags", [](Data* d) { d->objects[1].extra_flags += 1; } },
        { "objects[1].weight", [](Data* d) { d->objects[1].weight += 1; } },
        { "objects[1].timer", [](Data* d) { d->objects[1].timer += 1; } },
        { "objects[1].bitvector", [](Data* d) { d->objects[1].bitvector += 1; } },
        { "objects[1].affects[1].location", [](Data* d) { d->objects[1].affects[1].location += 1; } },
        { "objects[1].affects[1].modifier", [](Data* d) { d->objects[1].affects[1].modifier += 1; } },
        { "objects[1].wear_pos", [](Data* d) { d->objects[1].wear_pos += 1; } },
        { "objects[1].loaded_by", [](Data* d) { d->objects[1].loaded_by += 1; } },
        { "objects[1].version", [](Data* d) { d->objects[1].version += 1; } },
        { "objects[0].enchants.size", [](Data* d) { d->objects[0].enchants.clear(); } },
        { "objects[0].enchants[0].type", [](Data* d) { d->objects[0].enchants[0].type += 1; } },
        { "objects[0].enchants[0].amount", [](Data* d) { d->objects[0].enchants[0].amount += 1; } },
        { "objects[0].enchants[0].align", [](Data* d) { d->objects[0].enchants[0].align += 1; } },
        { "board_points[1]", [](Data* d) { d->board_points[1] += 1; } },
        { "aliases.size", [](Data* d) { d->aliases.pop_back(); } },
        { "aliases[1].keyword", [](Data* d) { d->aliases[1].keyword += "x"; } },
        { "aliases[1].command", [](Data* d) { d->aliases[1].command += "x"; } },
        { "followers.size", [](Data* d) { d->followers.clear(); } },
        { "followers[0].fol_vnum", [](Data* d) { d->followers[0].fol_vnum += 1; } },
        { "followers[0].mount_vnum", [](Data* d) { d->followers[0].mount_vnum += 1; } },
        { "followers[0].wimpy", [](Data* d) { d->followers[0].wimpy += 1; } },
        { "followers[0].exp", [](Data* d) { d->followers[0].exp += 1; } },
        { "followers[0].flag_config", [](Data* d) { d->followers[0].flag_config += 1; } },
        { "followers[0].spare1", [](Data* d) { d->followers[0].spare1 += 1; } },
        { "followers[0].spare2", [](Data* d) { d->followers[0].spare2 += 1; } },
        { "followers[0].objects.size", [](Data* d) { d->followers[0].objects.clear(); } },
        { "followers[0].objects[0].timer", [](Data* d) { d->followers[0].objects[0].timer += 1; } },
        { "followers[0].objects[0].affects[0].modifier", [](Data* d) { d->followers[0].objects[0].affects[0].modifier += 1; } },
    };

    objects_json::ObjectSaveData source = make_object_save_data();
    source.objects[0].enchants.push_back({ ENCHANT_OB, ENCHANT_ALIGN_GOOD, 6 });
    for (const auto& test_case : cases) {
        objects_json::ObjectSaveData changed = source;
        test_case.second(&changed);
        EXPECT_EQ(objects_json::first_differing_field(source, changed), test_case.first);
    }
}

TEST(ObjectsJson, UnversionedObjectsKeepTheirOldJsonAndBinaryShape)
{
    // Object versions are optional: a save holding no versioned object must come out exactly as
    // it did before versions existed, in both formats.
    const objects_json::ObjectSaveData data = make_object_save_data();

    const std::string json = objects_json::serialize_objects_to_json(data);
    EXPECT_EQ(json.find("\"version\": 0"), std::string::npos);
    EXPECT_EQ(json.find("\"version\"", json.find("\"objects\"")), std::string::npos)
        << "no object in the save has a version, so no object should carry the key";

    std::string bytes;
    ASSERT_TRUE(objects_json::object_save_data_to_binary(data, &bytes));
    obj_file_elem first {};
    std::memcpy(&first, bytes.data() + sizeof(rent_info), sizeof(first));
    EXPECT_EQ(first.item_number_deprecated, DEPRECATED_ID_VALUE);

    // A version adds exactly its own int to the record it belongs to, nothing else.
    objects_json::ObjectSaveData versioned = data;
    versioned.objects[0].version = 5;
    std::string versioned_bytes;
    ASSERT_TRUE(objects_json::object_save_data_to_binary(versioned, &versioned_bytes));
    EXPECT_EQ(versioned_bytes.size(), bytes.size() + sizeof(int));
}

TEST(ObjectsJson, ObjectVersionSurvivesJsonAndBinaryRoundTrips)
{
    objects_json::ObjectSaveData data = make_object_save_data();
    data.objects[1].version = 7;
    data.followers[0].objects[0].version = -3;

    const std::string json = objects_json::serialize_objects_to_json(data);
    objects_json::ObjectSaveData from_json;
    std::string error_message;
    ASSERT_TRUE(objects_json::deserialize_objects_from_json(json, &from_json, &error_message)) << error_message;
    expect_object_save_data_equal(data, from_json);

    std::string bytes;
    ASSERT_TRUE(objects_json::object_save_data_to_binary(data, &bytes, &error_message)) << error_message;
    objects_json::ObjectSaveData from_binary;
    ASSERT_TRUE(objects_json::object_save_data_from_binary(bytes, &from_binary, &error_message)) << error_message;
    expect_object_save_data_equal(data, from_binary);
    EXPECT_EQ(objects_json::first_differing_field(data, from_binary), "");

    // The legacy reader (migration, and the tolerant idle-save refresh) reads the same records.
    objects_json::ObjectSaveData from_legacy_reader;
    ASSERT_TRUE(objects_json::legacy_object_save_data_from_binary(bytes, &from_legacy_reader, nullptr, &error_message)) << error_message;
    expect_object_save_data_equal(data, from_legacy_reader);
}

TEST(ObjectsJson, VersionedObjectRecordIsMarkedAndFollowedByItsVersion)
{
    objects_json::ObjectSaveData data;
    data.rent.rentcode = RENT_CRASH;
    data.objects.push_back(make_object_record(1200, WEAR_HEAD));
    data.objects[0].version = 12;

    std::string bytes;
    ASSERT_TRUE(objects_json::object_save_data_to_binary(data, &bytes));

    obj_file_elem record {};
    std::memcpy(&record, bytes.data() + sizeof(rent_info), sizeof(record));
    EXPECT_EQ(record.item_number_deprecated, VERSIONED_ID_VALUE);
    EXPECT_EQ(record.item_number, 1200);
    int version = 0;
    std::memcpy(&version, bytes.data() + sizeof(rent_info) + sizeof(record), sizeof(version));
    EXPECT_EQ(version, 12);

    obj_file_elem sentinel {};
    std::memcpy(&sentinel, bytes.data() + sizeof(rent_info) + sizeof(record) + sizeof(int), sizeof(sentinel));
    EXPECT_EQ(sentinel.item_number, SENTINEL_ITEM_ID_VALUE);
}

TEST(ObjectsJson, RejectsAVersionedRecordCutOffBeforeItsVersion)
{
    objects_json::ObjectSaveData data;
    data.rent.rentcode = RENT_CRASH;
    data.objects.push_back(make_object_record(1200, WEAR_HEAD));
    data.objects[0].version = 12;

    std::string bytes;
    ASSERT_TRUE(objects_json::object_save_data_to_binary(data, &bytes));
    bytes.resize(sizeof(rent_info) + sizeof(obj_file_elem) + 2);

    objects_json::ObjectSaveData parsed;
    std::string error_message;
    EXPECT_FALSE(objects_json::object_save_data_from_binary(bytes, &parsed, &error_message));
    EXPECT_NE(error_message.find("Truncated"), std::string::npos) << error_message;
}

TEST(ObjectsJson, RejectsAnEnchantedRecordCutOffBeforeItsEnchants)
{
    objects_json::ObjectSaveData data;
    data.rent.rentcode = RENT_CRASH;
    data.objects.push_back(make_object_record(1200, WEAR_HEAD));
    data.objects[0].enchants.push_back({ ENCHANT_OB, ENCHANT_ALIGN_GOOD, 6 });

    std::string bytes;
    ASSERT_TRUE(objects_json::object_save_data_to_binary(data, &bytes));
    bytes.resize(sizeof(rent_info) + sizeof(obj_file_elem) + sizeof(obj_file_extra) - 2);

    objects_json::ObjectSaveData parsed;
    std::string error_message;
    EXPECT_FALSE(objects_json::object_save_data_from_binary(bytes, &parsed, &error_message));
    EXPECT_NE(error_message.find("Truncated"), std::string::npos) << error_message;
}

TEST(ObjectsJson, EnchantsSurviveJsonAndBinaryRoundTrips)
{
    objects_json::ObjectSaveData data = make_object_save_data();
    data.objects[0].enchants.push_back({ ENCHANT_OB, ENCHANT_ALIGN_GOOD, 6 });
    data.objects[1].version = 7;
    data.objects[1].enchants.push_back({ ENCHANT_OB, ENCHANT_ALIGN_EVIL, 6 });
    data.followers[0].objects[0].enchants.push_back({ ENCHANT_OB, ENCHANT_ALIGN_NEUTRAL, 6 });

    const std::string json = objects_json::serialize_objects_to_json(data);
    EXPECT_NE(json.find("{\"type\": \"ob\", \"amount\": 6, \"align\": \"good\"}"), std::string::npos) << json;
    objects_json::ObjectSaveData from_json;
    std::string error_message;
    ASSERT_TRUE(objects_json::deserialize_objects_from_json(json, &from_json, &error_message)) << error_message;
    expect_object_save_data_equal(data, from_json);
    EXPECT_EQ(objects_json::first_differing_field(data, from_json), "");

    std::string bytes;
    ASSERT_TRUE(objects_json::object_save_data_to_binary(data, &bytes, &error_message)) << error_message;
    objects_json::ObjectSaveData from_binary;
    ASSERT_TRUE(objects_json::object_save_data_from_binary(bytes, &from_binary, &error_message)) << error_message;
    EXPECT_EQ(objects_json::first_differing_field(data, from_binary), "");

    objects_json::ObjectSaveData from_legacy_reader;
    ASSERT_TRUE(objects_json::legacy_object_save_data_from_binary(bytes, &from_legacy_reader, nullptr, &error_message)) << error_message;
    EXPECT_EQ(objects_json::first_differing_field(data, from_legacy_reader), "");
}

TEST(ObjectsJson, OnlyAnEnchantedObjectCarriesTheListOrTheMarker)
{
    objects_json::ObjectSaveData data = make_object_save_data();
    EXPECT_EQ(objects_json::serialize_objects_to_json(data).find("\"enchants\""), std::string::npos);

    std::string plain_bytes;
    ASSERT_TRUE(objects_json::object_save_data_to_binary(data, &plain_bytes));

    data.objects[0].version = 3;
    data.objects[0].enchants.push_back({ ENCHANT_OB, ENCHANT_ALIGN_EVIL, 6 });
    std::string bytes;
    ASSERT_TRUE(objects_json::object_save_data_to_binary(data, &bytes));
    EXPECT_EQ(bytes.size(), plain_bytes.size() + sizeof(obj_file_extra));

    obj_file_elem record {};
    std::memcpy(&record, bytes.data() + sizeof(rent_info), sizeof(record));
    EXPECT_EQ(record.item_number_deprecated, ENCHANTED_ID_VALUE);
    obj_file_extra extra {};
    std::memcpy(&extra, bytes.data() + sizeof(rent_info) + sizeof(record), sizeof(extra));
    EXPECT_EQ(extra.version, 3);
    EXPECT_EQ(extra.enchants[0].type, ENCHANT_OB);
    EXPECT_EQ(extra.enchants[0].align, ENCHANT_ALIGN_EVIL);
    EXPECT_EQ(extra.enchants[0].amount, 6);
    EXPECT_EQ(extra.enchants[1].type, ENCHANT_NONE);

    obj_file_elem next {};
    std::memcpy(&next, bytes.data() + sizeof(rent_info) + sizeof(record) + sizeof(extra), sizeof(next));
    EXPECT_EQ(next.item_number_deprecated, DEPRECATED_ID_VALUE) << "the record after it is a plain one";
    EXPECT_EQ(next.item_number, 1201);
}

TEST(ObjectsJson, RejectsAnEnchantItCannotHold)
{
    objects_json::ObjectSaveData data = make_object_save_data();
    for (int count = 0; count <= MAX_OBJ_ENCHANT; ++count)
        data.objects[0].enchants.push_back({ ENCHANT_OB, ENCHANT_ALIGN_NEUTRAL, 6 });
    std::string bytes;
    std::string error_message;
    EXPECT_FALSE(objects_json::object_save_data_to_binary(data, &bytes, &error_message));
    EXPECT_NE(error_message.find("MAX_OBJ_ENCHANT"), std::string::npos) << error_message;

    // A kind of enchant this build does not know is refused, not dropped: the next save would
    // write the object back without it.
    data = make_object_save_data();
    data.objects[0].enchants.push_back({ ENCHANT_OB, ENCHANT_ALIGN_GOOD, 6 });
    std::string json = objects_json::serialize_objects_to_json(data);
    const std::string known = "\"type\": \"ob\"";
    json.replace(json.find(known), known.size(), "\"type\": \"frost\"");
    objects_json::ObjectSaveData parsed;
    EXPECT_FALSE(objects_json::deserialize_objects_from_json(json, &parsed, &error_message));
    EXPECT_NE(error_message.find("frost"), std::string::npos) << error_message;
}

// One edit to a valid objects file and the whole message its load must fail with.
struct RefusedEdit {
    // Text of the valid file to replace, at its last occurrence.
    std::string original;
    // What replaces it.
    std::string replacement;
    // The complete message, not a fragment of it.
    std::string message;
};

TEST(ObjectsJson, ReportsTheWholeMessageOfAFailureInsideANestedRecord)
{
    objects_json::ObjectSaveData data = make_object_save_data();
    data.followers[0].objects[0].enchants.push_back({ ENCHANT_OB, ENCHANT_ALIGN_GOOD, 6 });
    const std::string valid_json = objects_json::serialize_objects_to_json(data);
    // The last item in the file is the follower's, so these fail three records deep.
    const std::vector<RefusedEdit> refused_edits = {
        { "\"gold\": 500", "\"gold\": true", "Expected integer value." },
        { "\"weight\": 8", "\"weight\": 2147483648", "Integer value is out of range." },
        { "\"weight\": 8,", "", "Object record was missing one or more required fields." },
        { "\"values\": [1, 2, 3, 4, 5]", "\"values\": [1, 2, 3, 4]", "Objects JSON array length did not match the expected size." },
        { ", \"modifier\": 5", "", "Object affect record was missing one or more required fields." },
        { "\"amount\": 6, ", "", "Object enchant record was missing one or more required fields." },
        { "\"type\": \"ob\"", "\"type\": \"frost\"", "Object enchant type 'frost' is not known." },
        { "\"align\": \"good\"", "\"align\": 1", "Expected string value." },
        { ", \"command\": \"flee\"", "", "Alias record was missing one or more required fields." },
        { "\"wimpy\": 12,", "", "Follower record was missing one or more required fields." },
    };

    for (const RefusedEdit& edit : refused_edits) {
        SCOPED_TRACE(edit.original + " -> " + edit.replacement);
        const std::size_t position = valid_json.rfind(edit.original);
        ASSERT_NE(std::string::npos, position) << "the fixture no longer holds the text this case edits";
        std::string json = valid_json;
        json.replace(position, edit.original.size(), edit.replacement);

        objects_json::ObjectSaveData parsed;
        parsed.rent.gold = 77;
        std::string error_message;
        EXPECT_FALSE(objects_json::deserialize_objects_from_json(json, &parsed, &error_message));
        EXPECT_EQ(edit.message, error_message);
        EXPECT_EQ(77, parsed.rent.gold) << "a refused file must not reach the output";
        EXPECT_FALSE(objects_json::deserialize_objects_from_json(json, &parsed))
            << "the message is optional";
    }
}

TEST(ObjectsJson, StandaloneRecordParserReportsFailuresAndClearsTheMessageOnSuccess)
{
    std::ostringstream output;
    objects_json::write_object_record_json(output, make_object_record(1200, WEAR_HEAD), "");
    const std::string json = output.str();

    objects_json::ObjectRecord parsed;
    std::string error_message = "earlier message";
    rots::json::JsonReader reader(json);
    EXPECT_FALSE(objects_json::parse_object_record_json(&reader, nullptr, &error_message));
    EXPECT_EQ("Object record output parameter must not be null.", error_message);

    ASSERT_TRUE(objects_json::parse_object_record_json(&reader, &parsed, &error_message)) << error_message;
    EXPECT_EQ("", error_message);
    EXPECT_EQ(1200, parsed.item_number);

    EXPECT_FALSE(objects_json::parse_object_record_json(&reader, &parsed, &error_message))
        << "the reader is at the end of the text";
    EXPECT_EQ("Expected JSON object.", error_message);
    EXPECT_EQ(1200, parsed.item_number) << "a refused record must not reach the output";
}

TEST(ObjectsJson, ReadsBothSchemaVersionsAndWritesTheCurrentOne)
{
    const objects_json::ObjectSaveData data = make_object_save_data();
    EXPECT_EQ(data.version, objects_json::OBJECTS_SCHEMA_VERSION);
    const std::string json = objects_json::serialize_objects_to_json(data);
    const std::string current = "\"version\": " + std::to_string(objects_json::OBJECTS_SCHEMA_VERSION) + ",";
    ASSERT_EQ(json.find(current), json.find("\"version\"")) << json;

    auto with_version = [&](int version) {
        std::string changed = json;
        changed.replace(changed.find(current), current.size(), "\"version\": " + std::to_string(version) + ",");
        return changed;
    };
    objects_json::ObjectSaveData parsed;
    std::string error_message;
    ASSERT_TRUE(objects_json::deserialize_objects_from_json(
        with_version(objects_json::OBJECTS_SCHEMA_VERSION_UNRECORDED_ENCHANTS), &parsed, &error_message))
        << error_message;
    EXPECT_EQ(parsed.version, objects_json::OBJECTS_SCHEMA_VERSION_UNRECORDED_ENCHANTS)
        << "the reader reports which one it read: the login decides what that means";
    ASSERT_TRUE(objects_json::deserialize_objects_from_json(json, &parsed, &error_message)) << error_message;
    EXPECT_EQ(parsed.version, objects_json::OBJECTS_SCHEMA_VERSION);
    EXPECT_FALSE(objects_json::deserialize_objects_from_json(
        with_version(objects_json::OBJECTS_SCHEMA_VERSION + 1), &parsed, &error_message));

    // The schema version is the file's alone: a save read back from its binary form is current.
    std::string bytes;
    ASSERT_TRUE(objects_json::object_save_data_to_binary(parsed, &bytes));
    objects_json::ObjectSaveData from_binary;
    from_binary.version = objects_json::OBJECTS_SCHEMA_VERSION_UNRECORDED_ENCHANTS;
    ASSERT_TRUE(objects_json::object_save_data_from_binary(bytes, &from_binary));
    EXPECT_EQ(from_binary.version, objects_json::OBJECTS_SCHEMA_VERSION);
}
