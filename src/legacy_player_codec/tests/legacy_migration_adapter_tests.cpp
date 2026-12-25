#include "rots/legacy_player_codec/legacy_migration_adapter.h"
#include <cstddef>
#include <cstdint>
#include <gtest/gtest.h>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace rots::legacy_player_codec {
using namespace persistence_dto;
namespace {
    // Byte sizes in the 32-bit server's .obj file.
    constexpr std::size_t RENT_HEADER_SIZE = 48;
    constexpr std::size_t OBJECT_SIZE = 56;
    constexpr std::size_t BOARD_POINTS_SIZE = 44;
    constexpr std::size_t ALIAS_KEYWORD_SIZE = 20;
    constexpr std::size_t COMMAND_LENGTH_SIZE = 4;
    constexpr std::size_t FOLLOWER_SIZE = 28;
    // Data that follows a versioned object, and an enchanted one (version plus four enchantments).
    constexpr std::size_t VERSION_SIZE = 4;
    constexpr std::size_t ENCHANTED_DATA_SIZE = 20;
    // Where an object keeps its wide item number.
    constexpr std::size_t WIDE_NUMBER_OFFSET = 52;
    // Values of an object's leading short that are not item numbers.
    constexpr std::int32_t WIDE_NUMBER_MARKER = -255;
    constexpr std::int32_t VERSIONED_MARKER = -254;
    constexpr std::int32_t ENCHANTED_MARKER = -253;
    // Ends an object list or the follower list.
    constexpr std::int32_t END_RECORD = -17;
    // Byte size of one exploit record, and the offsets the tests fill.
    constexpr std::size_t EXPLOIT_SIZE = 80;
    constexpr std::size_t EXPLOIT_VICTIM_OFFSET = 34;
    constexpr std::size_t EXPLOIT_NAME_OFFSET = 36;
    constexpr std::size_t EXPLOIT_LEVEL_OFFSET = 68;
    constexpr std::size_t EXPLOIT_DETAIL_OFFSET = 76;

    // Overwrites width bytes at offset with the little-endian two's complement form of number.
    // out_bytes must already reach offset + width.
    void write_little_endian(std::string& out_bytes, std::size_t offset, std::int32_t number,
        unsigned width = 4)
    {
        const auto pattern = static_cast<std::uint32_t>(number);
        for (unsigned index = 0; index < width; ++index) {
            out_bytes[offset + index] = static_cast<char>((pattern >> (index * 8)) & 255);
        }
    }
} // namespace

TEST(PlayerCodec, ReadsSplitLegacyHostsAcrossTheFieldWidthBoundaryOnlyAfterHost)
{
    const std::string header = "#player\nversion     1\nname        Aux\nidnum       65000\n";
    for (const int length : { 11, 12, 13 }) {
        const std::string suffix = std::string(length, 'a') + "\nlevel       34\nend";
        EXPECT_FALSE(LegacyMigrationAdapter::player(header + suffix)) << length;
        const Result<CharacterRecord> player
            = LegacyMigrationAdapter::player(header + "host        example\n" + suffix);
        ASSERT_TRUE(player) << length;
        EXPECT_EQ(player.value()->level, 34);
    }

    EXPECT_FALSE(LegacyMigrationAdapter::player(
        header + "host        example\nend\nlevel       34\nend"));
}

TEST(PlayerCodec, RequiresCompleteLegacyTextAndAppliesOldCombatDefaults)
{
    const std::string header = "#player\r\nversion     1\r\nname        Aux\r\n"
                               "idnum       65000\r\n";
    const std::string input = header
        + "description \r\none\r\ntwo~\r\ntactics     0\r\ncasting     -2\r\n"
          "pref        -2147483648\r\naffect      4 3 1 0 0 8\r\nend";
    const Result<CharacterRecord> parsed = LegacyMigrationAdapter::player(input);
    ASSERT_TRUE(parsed);
    EXPECT_EQ(parsed.value()->description, "one\r\ntwo");
    EXPECT_EQ(parsed.value()->tactics, 3);
    EXPECT_EQ(parsed.value()->casting, 2);
    EXPECT_EQ(parsed.value()->preference_flags, std::vector<std::string> { "advanced_prompt" });
    EXPECT_EQ(parsed.value()->affected_flags, std::vector<std::string> { "hide" });
    for (std::size_t length = 0; length < input.size(); ++length) {
        const std::string_view truncated = std::string_view(input).substr(0, length);
        const Result<CharacterRecord> truncated_result = LegacyMigrationAdapter::player(truncated);
        EXPECT_FALSE(truncated_result) << length;
    }

    for (const std::string_view suffix : { "skills      256 1\nend", "description \nbroken\nend",
             "idnum       1\nend", "end\ntrailing" }) {
        SCOPED_TRACE(suffix);
        const std::string candidate = header + std::string(suffix);
        EXPECT_FALSE(LegacyMigrationAdapter::player(candidate));
    }
}

TEST(PlayerCodec, RefusesTruncatedLegacyInventoriesExceptAtTheAliasSentinel)
{
    const std::size_t enchanted_object = RENT_HEADER_SIZE;
    const std::size_t enchanted_data = enchanted_object + OBJECT_SIZE;
    const std::size_t enchantment = enchanted_data + VERSION_SIZE;
    const std::size_t objects_end = enchanted_data + ENCHANTED_DATA_SIZE;
    const std::size_t board_points = objects_end + OBJECT_SIZE;
    std::string bytes(board_points + BOARD_POINTS_SIZE, '\0');
    write_little_endian(bytes, enchanted_object, ENCHANTED_MARKER, 2);
    write_little_endian(bytes, enchanted_object + WIDE_NUMBER_OFFSET, 87009);
    write_little_endian(bytes, enchanted_data, 8);
    bytes[enchantment] = 1;
    bytes[enchantment + 1] = 2;
    write_little_endian(bytes, enchantment + 2, -25, 2);
    write_little_endian(bytes, objects_end, END_RECORD, 2);
    write_little_endian(bytes, board_points, -6, 2);

    const std::size_t command_length = bytes.size() + ALIAS_KEYWORD_SIZE;
    const std::size_t command = command_length + COMMAND_LENGTH_SIZE;
    bytes += std::string(ALIAS_KEYWORD_SIZE, 'x') + std::string(COMMAND_LENGTH_SIZE, '\0') + "say"
        + std::string(ALIAS_KEYWORD_SIZE, '\0');
    write_little_endian(bytes, command_length, 3);

    const std::size_t follower = bytes.size();
    const std::size_t follower_object = follower + FOLLOWER_SIZE;
    const std::size_t follower_object_version = follower_object + OBJECT_SIZE;
    const std::size_t follower_objects_end = follower_object_version + VERSION_SIZE;
    const std::size_t followers_end = follower_objects_end + OBJECT_SIZE;
    bytes.resize(followers_end + FOLLOWER_SIZE, '\0');
    write_little_endian(bytes, follower, 222);
    write_little_endian(bytes, follower_object, VERSIONED_MARKER, 2);
    write_little_endian(bytes, follower_object + WIDE_NUMBER_OFFSET, 777);
    write_little_endian(bytes, follower_object_version, 42);
    write_little_endian(bytes, follower_objects_end, END_RECORD, 2);
    write_little_endian(bytes, followers_end, END_RECORD);
    for (std::size_t length = 0; length < bytes.size(); ++length) {
        const std::string_view truncated = std::string_view(bytes).substr(0, length);
        const bool is_accepted = static_cast<bool>(LegacyMigrationAdapter::inventory(truncated));
        // A save may end right after the empty keyword that closes the aliases.
        EXPECT_EQ(is_accepted, length == follower) << length;
    }

    const Result<InventoryBundleRecord> parsed = LegacyMigrationAdapter::inventory(bytes);
    ASSERT_TRUE(parsed);
    const InventoryBundleRecord& record = *parsed.value();
    ASSERT_EQ(record.objects.size(), 1u);
    ASSERT_EQ(record.objects.front().enchants.size(), 1u);
    EXPECT_EQ(record.objects.front().enchants.front().amount, -25);
    EXPECT_EQ(record.objects.front().prototype.value(), 87009);
    EXPECT_EQ(record.board_points.front(), -6);
    ASSERT_EQ(record.aliases.size(), 1u);
    EXPECT_EQ(record.aliases.front().keyword, std::string(19, 'x'));
    ASSERT_EQ(record.followers.size(), 1u);
    ASSERT_EQ(record.followers.front().objects.size(), 1u);
    EXPECT_EQ(record.followers.front().objects.front().version, 42);
    EXPECT_FALSE(LegacyMigrationAdapter::inventory(bytes + "x"));
    std::string empty_command = bytes;
    empty_command.erase(command, 3);
    write_little_endian(empty_command, command_length, 0);
    EXPECT_FALSE(LegacyMigrationAdapter::inventory(empty_command));
    write_little_endian(bytes, command_length, INT32_MAX);
    EXPECT_FALSE(LegacyMigrationAdapter::inventory(bytes));
}

TEST(PlayerCodec, DecodesPaddedLittleEndianExploitRecordsAndRefusesPartialOnes)
{
    std::string bytes(EXPLOIT_SIZE, '\0');
    write_little_endian(bytes, EXPLOIT_VICTIM_OFFSET, -32768, 2);
    bytes.replace(EXPLOIT_NAME_OFFSET, 30, 30, 'x');
    write_little_endian(bytes, EXPLOIT_LEVEL_OFFSET, 8000);
    write_little_endian(bytes, EXPLOIT_DETAIL_OFFSET, -99);
    for (std::size_t length = 1; length < bytes.size(); ++length) {
        const std::string_view truncated = std::string_view(bytes).substr(0, length);
        const Result<ExploitHistory> truncated_result = LegacyMigrationAdapter::exploits(truncated);
        EXPECT_FALSE(truncated_result) << length;
    }

    const Result<ExploitHistory> result = LegacyMigrationAdapter::exploits(bytes);
    ASSERT_TRUE(result);
    ASSERT_EQ(result.value()->entries.size(), 1u);
    const ExploitEntry& entry = result.value()->entries.front();
    EXPECT_EQ(std::get<std::int64_t>(entry.victim), -32768);
    EXPECT_EQ(entry.victim_name.size(), 29u);
    EXPECT_EQ(entry.victim_level, 8000);
    EXPECT_EQ(entry.detail, -99);
}

TEST(PlayerCodec, ReadsTheWideItemNumberOnlyBehindALegacyMarker)
{
    const std::size_t plain_object = RENT_HEADER_SIZE;
    const std::size_t marked_object = plain_object + OBJECT_SIZE;
    const std::size_t objects_end = marked_object + OBJECT_SIZE;
    std::string bytes(objects_end + OBJECT_SIZE + BOARD_POINTS_SIZE + ALIAS_KEYWORD_SIZE, '\0');
    write_little_endian(bytes, plain_object, 31, 2);
    write_little_endian(bytes, plain_object + WIDE_NUMBER_OFFSET, 76);
    write_little_endian(bytes, marked_object, WIDE_NUMBER_MARKER, 2);
    write_little_endian(bytes, marked_object + WIDE_NUMBER_OFFSET, 76543);
    write_little_endian(bytes, objects_end, END_RECORD, 2);
    const Result<InventoryBundleRecord> parsed = LegacyMigrationAdapter::inventory(bytes);
    ASSERT_TRUE(parsed);
    EXPECT_EQ(parsed.value()->schema_version, 1u);
    ASSERT_EQ(parsed.value()->objects.size(), 2u);
    EXPECT_EQ(parsed.value()->objects.front().prototype.value(), 31);
    EXPECT_EQ(parsed.value()->objects.back().prototype.value(), 76543);
}

TEST(PlayerCodec, RejectsLegacyColorsWhoseSavedPaletteWouldChangeOnReload)
{
    const std::string header = "#player\nversion     1\nname        Aux\nidnum       65533\n";
    for (const char* conflict : { "colorfg     1 2 4 255 255 255\n",
             "color_mask  27\ncolorfg     1 2 4 11 22 33\n",
             "color_mask  27\ncolorfg     1 1 4 0 0 0\n" }) {
        SCOPED_TRACE(conflict);
        EXPECT_FALSE(LegacyMigrationAdapter::player(header + conflict + "end\n"));
    }
    EXPECT_TRUE(LegacyMigrationAdapter::player(header + "colorfg     1 2 14 255 255 255\nend\n"));
}

TEST(PlayerCodec, ReadsLegacyResetColorsAsAnsiAndIgnoresRetiredBankGold)
{
    const Result<CharacterRecord> parsed = LegacyMigrationAdapter::player(
        "#player\nversion     1\nname        Aux\nidnum       65533\n"
        "bank_gold   500\ncolor_mask  3\ncolorfg     1 2 4 11 22 33\nend\n");
    ASSERT_TRUE(parsed);
    const ColorSettings& colors = parsed.value()->colors;
    EXPECT_EQ(colors.size(), 16u);
    EXPECT_EQ(colors.at("narrate").foreground.value, 3);
    EXPECT_EQ(colors.at("chat").foreground.green, 22);
    EXPECT_EQ(colors.at("mob").foreground.mode, "ansi16");
    EXPECT_EQ(colors.at("mob").foreground.value, 0);
    EXPECT_EQ(parsed.value()->points.gold, 0);
}

TEST(PlayerCodec, DropsUnnamedLegacyPlayerAndPreferenceBits)
{
    const Result<CharacterRecord> player = LegacyMigrationAdapter::player(
        "#player\nversion     1\nname        Aux\nidnum       65000\n"
        "act         4194308\npref        65\nend");
    ASSERT_TRUE(player);
    EXPECT_EQ(player.value()->player_flags, std::vector<std::string> { "frozen" });
    EXPECT_EQ(player.value()->preference_flags, std::vector<std::string> { "brief" });
}

} // namespace rots::legacy_player_codec
