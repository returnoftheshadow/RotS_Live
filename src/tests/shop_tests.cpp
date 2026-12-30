// What a shopkeeper answers a customer, read from the shop file the game boots.

#include "scripted_room_fixture.h"

#include <gtest/gtest.h>

#include <cstdio>
#include <string>

struct shop_data;

extern struct shop_data* shop_index;
extern int number_of_shops;
extern struct index_data* mob_index;
extern int top_of_mobt;
extern struct social_messg* soc_mess_list;
extern int social_list_top;

void boot_the_shops(FILE* shop_f, const char* filename);
void shopping_buy(char* arg, struct char_data* ch, struct char_data* keeper, int shop_nr);
void shopping_sell(char* arg, struct char_data* ch, struct char_data* keeper, int shop_nr);
void shopping_value(char* arg, struct char_data* ch, struct char_data* keeper, int shop_nr);

namespace {

using namespace scripted_room;

// The vnum of the test keeper's mob prototype.
constexpr int KEEPER_VNUM = 5110;
// What the stone on sale costs, which no test customer can pay.
constexpr int STONE_PRICE = 100;

// One shop that is open all day, keeps its stock in room 0 and has temper1 0, as every shop in the
// world does. Its fields are in the order boot_the_shops reads them.
constexpr char SHOP_FILE[] = "#1~\n"
                             "-1 -1 -1 -1 -1\n" // makes nothing
                             "100 100\n" // buys and sells at cost
                             "0 0 0 0 0\n" // trades in nothing
                             "%s I have no such thing.~\n"
                             "%s You have no such thing.~\n"
                             "%s I do not buy that.~\n"
                             "%s I cannot pay for that.~\n"
                             "%s You cannot afford that.~\n"
                             "%s That will be %s.~\n"
                             "%s Here is %s.~\n"
                             "0 0\n" // temper1, temper2
                             "5110\n" // KEEPER_VNUM
                             "0 5100 0\n" // materials, ROOM_VNUM, stock room index
                             "0 28 0 28\n" // opening hours
                             "$~\n";

// A keeper beside a stone for sale, and "adore", the one social the game knows.
class ShopTest : public ScriptedRoomFixture {
protected:
    void SetUp() override
    {
        ScriptedRoomFixture::SetUp();
        m_saved_shop_index = shop_index;
        m_saved_number_of_shops = number_of_shops;
        m_saved_mob_index = mob_index;
        m_saved_top_of_mobt = top_of_mobt;
        m_saved_social_list = soc_mess_list;
        m_saved_social_list_top = social_list_top;

        m_mob_index.virt = KEEPER_VNUM;
        mob_index = &m_mob_index;
        top_of_mobt = 0;
        m_adore.command = m_adore_command;
        m_adore.char_no_arg = m_adore.others_no_arg = m_adores_nobody;
        m_adore.char_found = m_adore.others_found = m_adore.vict_found = m_adores_target;
        soc_mess_list = &m_adore;
        social_list_top = 0;
        ASSERT_NO_FATAL_FAILURE(open_shop());

        m_keeper = make_mob("shopkeeper", 0);
        obj_data* stone = make_object(STONE_VNUM, 0);
        stone->obj_flags.cost = STONE_PRICE;
        obj_to_room(stone, 0);
    }

    void TearDown() override
    {
        ScriptedRoomFixture::TearDown();
        shop_index = m_saved_shop_index;
        number_of_shops = m_saved_number_of_shops;
        mob_index = m_saved_mob_index;
        top_of_mobt = m_saved_top_of_mobt;
        soc_mess_list = m_saved_social_list;
        social_list_top = m_saved_social_list_top;
    }

    // Has customer ask the keeper for the stone.
    void ask_for_the_stone(char_data* customer) { ask(shopping_buy, customer, "stone"); }

    // Has customer give the keeper one of the shop's orders. The player is on the character list only
    // meanwhile, because the keeper's tell looks its target up there.
    void ask(void (*order)(char*, char_data*, char_data*, int), char_data* customer, std::string request)
    {
        m_player.next = character_list;
        character_list = &m_player;
        order(request.data(), customer, m_keeper, 0);
        character_list = m_player.next;
        m_player.next = nullptr;
    }

    // The mob that keeps the shop.
    char_data* m_keeper = nullptr;

private:
    // Makes the test shop the only one. It is read once and kept for every test, since the game
    // never frees a shop.
    static void open_shop()
    {
        static shop_data* test_shop = nullptr;
        if (test_shop == nullptr) {
            FILE* file = std::tmpfile();
            ASSERT_NE(nullptr, file);
            std::fputs(SHOP_FILE, file);
            std::rewind(file);
            shop_index = nullptr;
            number_of_shops = 0;
            boot_the_shops(file, "the test shop");
            std::fclose(file);
            ASSERT_EQ(1, number_of_shops);
            test_shop = shop_index;
        }
        shop_index = test_shop;
        number_of_shops = 1;
    }

    // The mob table, holding only the keeper's prototype number.
    index_data m_mob_index {};
    // The social table's one entry and its texts.
    social_messg m_adore {};
    char m_adore_command[8] = "adore";
    char m_adores_nobody[16] = "$n adores.";
    char m_adores_target[16] = "$n adores $N.";

    // The game's tables before the test, put back when it ends.
    shop_data* m_saved_shop_index = nullptr;
    int m_saved_number_of_shops = 0;
    index_data* m_saved_mob_index = nullptr;
    int m_saved_top_of_mobt = 0;
    social_messg* m_saved_social_list = nullptr;
    int m_saved_social_list_top = 0;
};

TEST_F(ShopTest, APlayerWhoCannotPayHearsOnlyTheShopsLine)
{
    ask_for_the_stone(&m_player);

    EXPECT_EQ("Shopkeeper tells you 'You cannot afford that.'\n\r", output());
    EXPECT_EQ(nullptr, m_player.carrying);
}

// "a" starts the follower's name and the social "adore".
TEST_F(ShopTest, AFollowerWhoCannotPayGetsNoSocialFromTheKeeper)
{
    char_data* follower = make_mob("a wolf", 0);

    ask_for_the_stone(follower);

    EXPECT_EQ("", output()) << "the player watching sees nothing";
    EXPECT_EQ(nullptr, follower->carrying);
}

// The word used to be copied to a space of 100 characters.
TEST_F(ShopTest, AVeryLongWordIsOnlyAThingNobodyHas)
{
    const std::string long_word(MAX_INPUT_LENGTH - 10, 'a');
    std::string expected_output;
    struct Order {
        void (*give)(char*, char_data*, char_data*, int);
        const char* answer;
    };
    for (const Order& order : { Order { shopping_buy, "I have no such thing." },
             Order { shopping_sell, "You have no such thing." }, Order { shopping_value, "You have no such thing." } }) {
        ask(order.give, &m_player, long_word);

        expected_output += std::string("Shopkeeper tells you '") + order.answer + "'\n\r";
        EXPECT_EQ(output(), expected_output);
    }
}

} // namespace
