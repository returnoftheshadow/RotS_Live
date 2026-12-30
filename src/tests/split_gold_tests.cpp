// Splitting money with a group, and a receptionist's offer to someone it left below zero.
#include "../handler.h"
#include "../interpre.h"
#include "../structs.h"
#include "../utils.h"

#include "scripted_room_fixture.h"

#include <gtest/gtest.h>

#include <memory>
#include <string>

ACMD(do_split);
int Crash_offer_rent(struct char_data* ch, struct char_data* receptionist, int factor, char mode);

namespace {

// The copper the player splits from, and the copper their friend has.
constexpr int PLAYER_COPPER = 10000;
constexpr int FRIEND_COPPER = 50;

// A player grouped with a friend in the same room.
class SplitGoldTest : public scripted_room::ScriptedRoomFixture {
protected:
    void SetUp() override
    {
        ScriptedRoomFixture::SetUp();
        m_friend = make_mob("friend", 0);
        m_mob_flags = m_friend->specials2.act;
        m_friend->specials2.act = 0;
        ASSERT_FALSE(IS_NPC(m_friend));
        m_group = std::make_unique<group_data>(&m_player);
        m_player.group = m_group.get();
        m_group->add_member(m_friend);
        GET_GOLD(&m_player) = PLAYER_COPPER;
        GET_GOLD(m_friend) = FRIEND_COPPER;
    }

    void TearDown() override
    {
        m_group->remove_member(m_friend);
        m_player.group = nullptr;
        // The fixture clears the room as mobs.
        m_friend->specials2.act = m_mob_flags;
        ScriptedRoomFixture::TearDown();
    }

    // The other member of the group.
    char_data* m_friend = nullptr;

private:
    std::unique_ptr<group_data> m_group;
    // The friend's flags as the mob they were made as.
    long m_mob_flags = 0;
};

TEST_F(SplitGoldTest, SharesEveryKindOfCoin)
{
    run_command(do_split, "4 gold");
    EXPECT_EQ(GET_GOLD(&m_player), PLAYER_COPPER - 2000);
    EXPECT_EQ(GET_GOLD(m_friend), FRIEND_COPPER + 2000);

    run_command(do_split, "2 silver");
    EXPECT_EQ(GET_GOLD(&m_player), PLAYER_COPPER - 2100);
    EXPECT_EQ(GET_GOLD(m_friend), FRIEND_COPPER + 2100);

    run_command(do_split, "6 copper");
    EXPECT_EQ(GET_GOLD(&m_player), PLAYER_COPPER - 2103);
    EXPECT_EQ(GET_GOLD(m_friend), FRIEND_COPPER + 2103);
}

TEST_F(SplitGoldTest, SharesAllThePlayerHasAndNoMore)
{
    run_command(do_split, "10001 copper");
    EXPECT_EQ(output(), "You don't have that much coin to split.\n\r");
    EXPECT_EQ(GET_GOLD(&m_player), PLAYER_COPPER);

    run_command(do_split, "10 gold");
    EXPECT_EQ(GET_GOLD(&m_player), PLAYER_COPPER / 2);
    EXPECT_EQ(GET_GOLD(m_friend), FRIEND_COPPER + PLAYER_COPPER / 2);
}

// An amount of copper too big to count used to wrap round, below zero or to a sum the player had:
// 3000000 gold took 647,483 gold from each friend, and 4294968 gold split 704 copper.
TEST_F(SplitGoldTest, RefusesAnAmountTooBigToCount)
{
    const std::string refusal = "You don't have that much coin to split.\n\r";
    std::string expected_output;
    for (const char* amount : { "2147484 gold", "3000000 gold", "4294968 gold", "21474837 silver", "42949673 silver",
             "2147483647 copper", "2147483648 copper", "4294967297 copper", "99999999999999999999 gold" }) {
        run_command(do_split, amount);

        expected_output += refusal;
        EXPECT_EQ(output(), expected_output) << amount;
        EXPECT_EQ(GET_GOLD(&m_player), PLAYER_COPPER) << amount;
        EXPECT_EQ(GET_GOLD(m_friend), FRIEND_COPPER) << amount;
    }
}

// The money used to be split as copper after the player was told it was not.
TEST_F(SplitGoldTest, SplitsNothingWithoutAKindOfCoin)
{
    const std::string refusal = "You must specify what type of coin to split.\r\n";
    std::string expected_output;
    for (const char* amount : { "500", "5 beans", "5 g", "5 coins" }) {
        run_command(do_split, amount);

        expected_output += refusal;
        EXPECT_EQ(output(), expected_output) << amount;
        EXPECT_EQ(GET_GOLD(&m_player), PLAYER_COPPER) << amount;
        EXPECT_EQ(GET_GOLD(m_friend), FRIEND_COPPER) << amount;
    }
}

// A receptionist's offer to a player who carries something.
class RentOfferTest : public scripted_room::ScriptedRoomFixture {
protected:
    // Has the receptionist make an offer to the player, who has this much copper.
    int offer_with(int copper)
    {
        obj_to_char(make_object(scripted_room::STONE_VNUM, 0), &m_player);
        GET_GOLD(&m_player) = copper;
        constexpr int ORDINARY_RENT = 1;
        return Crash_offer_rent(&m_player, make_mob("clerk", 0), ORDINARY_RENT, TRUE);
    }
};

constexpr const char* LIFETIME_OFFER = "You have enough gold for a lifetime of rent.";

TEST_F(RentOfferTest, IsForALifetimeWithNoMoneyAtAll)
{
    EXPECT_EQ(offer_with(0), 0);

    EXPECT_TRUE(output_has(LIFETIME_OFFER)) << output();
}

// The offer used to divide by the cost of rent, which is 0, and stop the server.
TEST_F(RentOfferTest, IsTheSameBelowZero)
{
    EXPECT_EQ(offer_with(-647483648), 0);

    EXPECT_TRUE(output_has(LIFETIME_OFFER)) << output();
    EXPECT_EQ(GET_GOLD(&m_player), -647483648);
}

} // namespace
