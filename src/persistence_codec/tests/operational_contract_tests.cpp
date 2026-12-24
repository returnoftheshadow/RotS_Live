#include "../legacy_word.h"
#include "rots/persistence_codec/codec_result.h"
#include "rots/persistence_codec/decode_issues.h"
#include "rots/persistence_codec/operational_limits.h"
#include "rots/persistence_codec/player_codec.h"
#include <gtest/gtest.h>
#include <limits>

namespace {
using namespace rots::persistence_codec;

TEST(OperationalContract, ReadsSignedWordsFromUnalignedLittleEndianBytes)
{
    constexpr std::string_view BYTES("!\x00\x00\x00\x80\xff\xff\xff\x7f", 9);
    constexpr std::int32_t MIN_WORD = std::numeric_limits<std::int32_t>::min();
    constexpr std::int32_t MAX_WORD = std::numeric_limits<std::int32_t>::max();
    constexpr std::size_t MAX_OFFSET = std::numeric_limits<std::size_t>::max();
    EXPECT_EQ(legacy_word(BYTES, 1), MIN_WORD);
    EXPECT_EQ(legacy_word(BYTES, 5), MAX_WORD);
    EXPECT_FALSE(legacy_word(BYTES, 6));
    EXPECT_FALSE(legacy_word(BYTES, MAX_OFFSET));
}

TEST(OperationalContract, CountsRefusalsEvenWithoutRoomForDetails)
{
    DecodeIssues issues(1);
    issues.report({ 3, 56 }, DecodeField::VICTIM, DecodeReason::NONPOSITIVE_ID);
    issues.report({ 4, 76 }, DecodeField::KILLER, DecodeReason::NONPOSITIVE_ID);
    EXPECT_EQ(issues.observed, 2u);
    ASSERT_EQ(issues.details.size(), 1u);
    EXPECT_EQ(issues.details.front().source.item, 3u);
    EXPECT_EQ(issues.details.front().source.offset, 56u);
    EXPECT_TRUE(issues.complete);

    DecodeIssues suppressed(0);
    suppressed.report({ }, DecodeField::FILE_SIZE, DecodeReason::LIMIT);
    EXPECT_EQ(suppressed.observed, 1u);
    EXPECT_TRUE(suppressed.details.empty());
}
} // namespace
