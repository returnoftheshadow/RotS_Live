#include "rots/domain_ids/domain_ids.h"
#include <gtest/gtest.h>

using namespace rots::domain_ids;

static_assert(!std::is_constructible_v<RoomVnum, std::uint64_t>);
static_assert(!std::is_constructible_v<PersistentId, int>);
static_assert(!std::is_constructible_v<ZoneVnum, double>);
static_assert(!std::is_convertible_v<RoomVnum, RoomRnum>);
static_assert(!std::is_constructible_v<ObjVnum, MobVnum>);
static_assert(!std::is_convertible_v<ZoneVnum, int>);
static_assert(!std::is_convertible_v<ConnectionId, PersistentId>);

TEST(DomainIds, ConvertsOnlyWhenTheDestinationCanHoldTheIdentifier)
{
    constexpr PersistentId persistent { 4294967303ULL };
    EXPECT_EQ(4294967303ULL, persistent.value());
    EXPECT_FALSE(persistent.to<std::int32_t>());
    EXPECT_FALSE(RoomVnum { 32768 }.to<std::int16_t>());
    EXPECT_FALSE(RoomRnum { -32769 }.to<std::int16_t>());
    EXPECT_EQ(-32768, RoomRnum { -32768 }.to<std::int16_t>());
    EXPECT_EQ(-1, RoomRnum { -1 }.to<std::int16_t>());
    EXPECT_EQ(0u, RoomRnum { 0 }.to<unsigned>());
    EXPECT_FALSE(RoomRnum { -1 }.to<unsigned>());
    EXPECT_EQ(32767, ObjVnum { 32767 }.to<std::int16_t>());
    const ConnectionId last { UINT64_MAX };
    EXPECT_NE(ConnectionId { 0u }, last);
    EXPECT_EQ(UINT64_MAX, last.value());
    EXPECT_FALSE(last.to<std::int64_t>());
}
