#include "rots/persistence_codec/saved_names.h"
#include <cstddef>
#include <cstdint>
#include <gtest/gtest.h>
#include <string>
#include <string_view>
#include <vector>

namespace rots::persistence_codec {
namespace {
    using Names = std::vector<std::string>;

    TEST(SavedNameLookups, ListsTheNamedBitsOfEachFieldInSavedOrder)
    {
        EXPECT_EQ(player_flag_names((1u << 2) | (1u << 1)), (Names { "is_nchanged", "frozen" }));
        // msdp_standard has a lower bit than msdp and follows it in a save.
        EXPECT_EQ(preference_flag_names((1u << 10) | (1u << 24)), (Names { "msdp", "msdp_standard" }));
        EXPECT_EQ(affected_flag_names((1u << 31) | 1u), (Names { "detect_hidden", "hallucinate" }));
        EXPECT_EQ(player_flag_names(0), Names { });
    }

    TEST(SavedNameLookups, LeavesOutBitsWithoutASavedName)
    {
        EXPECT_EQ(player_flag_names(1u), Names { });
        EXPECT_EQ(preference_flag_names(1u << 6), Names { });
        EXPECT_EQ(affected_flag_names(1u << 14), Names { });
    }

    TEST(SavedNameLookups, SupportsExactlyTheAffectsItCanName)
    {
        for (unsigned bit = 0; bit < 32; ++bit) {
            const std::uint32_t mask = 1u << bit;
            const bool is_supported = (supported_affects() & mask) != 0;
            const Names names = affected_flag_names(mask);
            EXPECT_EQ(is_supported, !names.empty()) << "bit " << bit;
        }
    }

    TEST(SavedNameLookups, NamesTheSixteenColorSlotsAndNoOthers)
    {
        constexpr std::size_t SLOT_COUNT = 16;
        EXPECT_EQ(color_slot_name(0), "narrate");
        EXPECT_EQ(color_slot_name(SLOT_COUNT - 1), "mob");
        EXPECT_EQ(color_slot_name(SLOT_COUNT), std::string_view { });
    }
} // namespace
} // namespace rots::persistence_codec
