#include "rots/legacy_player_codec/legacy_migration_adapter.h"
#include <cstddef>
#include <cstdint>
#include <gtest/gtest.h>
#include <string>

namespace rots::legacy_player_codec {
namespace {
    // Byte sizes in the 32-bit server's .obj file.
    constexpr std::size_t RENT_HEADER_SIZE = 48;
    constexpr std::size_t OBJECT_SIZE = 56;
    constexpr std::size_t BOARD_POINTS_SIZE = 44;
    constexpr std::size_t ALIAS_KEYWORD_SIZE = 20;
    constexpr std::size_t FOLLOWER_SIZE = 28;
    constexpr std::int32_t END_RECORD = -17;

    // Writes the low width bytes of value into out_bytes at offset, least significant first.
    void put(std::string& out_bytes, std::size_t offset, std::int32_t value, int width = 4)
    {
        for (int index = 0; index < width; ++index) {
            const std::uint32_t octet = static_cast<std::uint32_t>(value) >> (8 * index);
            out_bytes[offset + index] = static_cast<char>(octet & 0xFF);
        }
    }

    // Returns one object record. END_RECORD ends a list of objects.
    std::string object(std::int32_t number)
    {
        std::string record(OBJECT_SIZE, '\0');
        put(record, 0, number, 2);
        return record;
    }

    // One complete save: two objects, a board point, an alias and a follower wearing one object.
    struct Save {
        // Rent header followed by objects 101 and 102 and their end marker.
        std::string owned;
        // Board-point section whose first entry is 9.
        std::string points;
        // Alias section mapping "k" to "kill".
        std::string aliases;
        // Follower section holding mobile 300 with object 103 and both end markers.
        std::string followers;

        // Builds a valid binary inventory save across all four sections.
        Save()
        {
            owned.assign(RENT_HEADER_SIZE, '\0');
            const std::string first_object = object(101);
            const std::string second_object = object(102);
            const std::string end_object = object(END_RECORD);
            owned += first_object + second_object + end_object;
            points.assign(BOARD_POINTS_SIZE, '\0');
            put(points, 0, 9, 2);
            std::string keyword(ALIAS_KEYWORD_SIZE, '\0');
            aliases = keyword;
            aliases[0] = 'k';
            aliases += std::string("\4\0\0\0kill", 8) + keyword;
            std::string follower(FOLLOWER_SIZE, '\0');
            put(follower, 0, 300);
            std::string end(FOLLOWER_SIZE, '\0');
            put(end, 0, END_RECORD);
            const std::string follower_object = object(103);
            followers = follower + follower_object + end_object + end;
        }

        // Returns the concatenated binary inventory save covering all sections.
        std::string bytes() const
        {
            return owned + points + aliases + followers;
        }
    };

    TEST(RescuedInventory, KeepsTheCharactersObjectsWhereverALaterSectionIsCut)
    {
        const Save save;
        const std::string whole = save.bytes();
        ASSERT_TRUE(LegacyMigrationAdapter::inventory(whole));
        const std::size_t points_end = save.owned.size() + save.points.size();
        const std::size_t aliases_end = points_end + save.aliases.size();
        for (std::size_t length = save.owned.size(); length < whole.size(); ++length) {
            const std::string cut = whole.substr(0, length);
            if (length == aliases_end) {
                EXPECT_TRUE(LegacyMigrationAdapter::inventory(cut));
                EXPECT_FALSE(LegacyMigrationAdapter::rescue_inventory(cut));
                continue;
            }

            ASSERT_FALSE(LegacyMigrationAdapter::inventory(cut)) << length;
            const Result<RescuedInventory> rescued = LegacyMigrationAdapter::rescue_inventory(cut);
            ASSERT_TRUE(rescued) << length;
            const persistence_dto::InventoryBundleRecord& record = rescued.value()->record;
            ASSERT_EQ(record.objects.size(), 2u) << length;
            EXPECT_EQ(record.objects[0].prototype.value(), 101);
            EXPECT_EQ(record.objects[1].prototype.value(), 102);
            EXPECT_TRUE(record.followers.empty()) << length;

            InventorySection expected = InventorySection::FOLLOWERS;
            if (length < points_end) {
                expected = InventorySection::BOARD_POINTS;
            } else if (length < aliases_end) {
                expected = InventorySection::ALIASES;
            }
            EXPECT_EQ(rescued.value()->first_lost, expected) << length;
            EXPECT_EQ(record.board_points[0] == 9, length >= points_end) << length;
            std::size_t expected_aliases = 0;
            if (length > aliases_end) {
                expected_aliases = 1;
            }
            EXPECT_EQ(record.aliases.size(), expected_aliases) << length;
        }
    }

    TEST(RescuedInventory, NeverRescuesASaveWhoseOwnObjectsAreCut)
    {
        const Save save;
        for (std::size_t length = 0; length < save.owned.size(); ++length) {
            const std::string cut = save.owned.substr(0, length);
            const Result<RescuedInventory> rescued = LegacyMigrationAdapter::rescue_inventory(cut);
            ASSERT_FALSE(rescued) << length;
            EXPECT_EQ(*rescued.error(), CodecError::MALFORMED) << length;
        }
    }

    TEST(RescuedInventory, RefusesASaveThatNeedsNoRescue)
    {
        const Save save;
        const std::string whole = save.bytes();
        const Result<RescuedInventory> rescued = LegacyMigrationAdapter::rescue_inventory(whole);
        ASSERT_FALSE(rescued);
        EXPECT_EQ(*rescued.error(), CodecError::INVALID_RECORD);
    }

    TEST(RescuedInventory, DropsFollowersThatDoNotEndWhereTheFileEnds)
    {
        const Save save;
        const std::string with_trailing = save.bytes() + "x";
        const Result<RescuedInventory> rescued = LegacyMigrationAdapter::rescue_inventory(with_trailing);
        ASSERT_TRUE(rescued);
        EXPECT_EQ(rescued.value()->first_lost, InventorySection::FOLLOWERS);
        EXPECT_TRUE(rescued.value()->record.followers.empty());
        EXPECT_EQ(rescued.value()->record.aliases.size(), 1u);
    }
} // namespace
} // namespace rots::legacy_player_codec
