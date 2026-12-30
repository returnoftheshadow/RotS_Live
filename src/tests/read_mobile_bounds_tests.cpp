// read_mobile given a mob number outside the mob table, and the script command LOAD_MOB given a
// vnum no mob has: nothing is read from outside the table. The table here is on the heap, so a
// read past either end of it is one AddressSanitizer reports. A zone reset's 'M' and a pet shop
// given a mob read_mobile cannot read load nothing and charge nothing.
#include "scripted_room_fixture.h"

#include <cstring>
#include <memory>
#include <string>

extern struct char_data* mob_proto;
extern struct index_data* mob_index;
extern int top_of_mobt;

SPECIAL(pet_shops);

using namespace scripted_room;

namespace {

// The vnum of the mob table's one prototype: one past its last index, so that indexing mob_index
// by the vnum instead of the real number reads just past the table.
constexpr int PROTOTYPE_VNUM = 1;
// A vnum no mob in the table has.
constexpr int MISSING_VNUM = 9999;
// The real number of the table's one prototype, and the first real number past its end.
constexpr int PROTOTYPE_REAL_NUMBER = 0;
constexpr int PAST_THE_TABLE = 1;
// The real number real_mobile returns for a vnum it does not find.
constexpr int NOT_FOUND = -1;
// The level and every stat of the prototype.
constexpr int PROTOTYPE_LEVEL = 10;
constexpr int PROTOTYPE_STAT = 18;
// A zone reset's chance of 100 percent, and the number of commands install_zone_commands writes.
constexpr int ALWAYS = 100;
constexpr int ZONE_COMMAND_COUNT = 2;
// The gold the buyer has, and the experience of the pet on show, which sets its price at three
// times as much.
constexpr int BUYER_GOLD = 100;
constexpr int PET_EXPERIENCE = 10;
constexpr int PET_PRICE = 3 * PET_EXPERIENCE;

// A scripted room whose mob table is one prototype on the heap.
class ReadMobileBoundsTest : public ScriptedRoomFixture {
protected:
    void SetUp() override
    {
        ScriptedRoomFixture::SetUp();
        m_saved_mob_proto = mob_proto;
        m_saved_mob_index = mob_index;
        m_saved_top_of_mobt = top_of_mobt;
        m_prototypes = std::make_unique<char_data[]>(1);
        m_index = std::make_unique<index_data[]>(1);
        char_data& prototype = m_prototypes[PROTOTYPE_REAL_NUMBER];
        clear_char(&prototype, MOB_ISNPC);
        prototype.specials2.act = MOB_ISNPC;
        prototype.nr = PROTOTYPE_REAL_NUMBER;
        prototype.player.name = m_prototype_name;
        prototype.player.short_descr = m_prototype_name;
        prototype.player.level = PROTOTYPE_LEVEL;
        prototype.abilities.str = PROTOTYPE_STAT;
        prototype.abilities.intel = PROTOTYPE_STAT;
        prototype.abilities.wil = PROTOTYPE_STAT;
        prototype.abilities.dex = PROTOTYPE_STAT;
        prototype.abilities.con = PROTOTYPE_STAT;
        prototype.abilities.lea = PROTOTYPE_STAT;
        prototype.abilities.hit = MOB_HIT_POINTS;
        prototype.tmpabilities.hit = MOB_HIT_POINTS;
        prototype.specials.position = POSITION_STANDING;
        prototype.specials.default_pos = POSITION_STANDING;
        m_index[PROTOTYPE_REAL_NUMBER].virt = PROTOTYPE_VNUM;
        mob_proto = m_prototypes.get();
        mob_index = m_index.get();
        top_of_mobt = 0;
    }

    void TearDown() override
    {
        // The fixture extracts the mobs read from the table while the table is still in place.
        ScriptedRoomFixture::TearDown();
        mob_proto = m_saved_mob_proto;
        mob_index = m_saved_mob_index;
        top_of_mobt = m_saved_top_of_mobt;
        release_cleared_character(&m_prototypes[PROTOTYPE_REAL_NUMBER]);
    }

    // How many characters are in the game.
    static int count_characters()
    {
        int count = 0;
        for (const char_data* listed = character_list; listed; listed = listed->next) {
            ++count;
        }
        return count;
    }

    // The mob table's one prototype.
    char_data& prototype() { return m_prototypes[PROTOTYPE_REAL_NUMBER]; }

    // Makes the zone table one zone whose reset loads mob <real_number> into room 0 ('M') and
    // then gives the mob it loaded a stone ('G').
    void install_zone_commands(int real_number)
    {
        reset_com& load_mob = m_zone_commands[0];
        load_mob.command = 'M';
        load_mob.arg1 = real_number;
        load_mob.arg2 = 0;
        load_mob.arg4 = ALWAYS;
        reset_com& give_stone = m_zone_commands[1];
        give_stone.command = 'G';
        give_stone.arg1 = real_object(STONE_VNUM);
        give_stone.arg4 = ALWAYS;
        m_zone.cmd = m_zone_commands;
        m_zone.cmdno = ZONE_COMMAND_COUNT;
        zone_table = &m_zone;
    }

    // The 'M' command install_zone_commands wrote.
    const reset_com& zone_load_mob() const { return m_zone_commands[0]; }

    // Puts <pet> on show in the pet shop's back room, SECOND_ROOM, where pet_shops looks for it,
    // at a price of PET_PRICE, and gives the player BUYER_GOLD. Call link_second_room first.
    void show_pet(char_data* pet)
    {
        GET_EXP(pet) = PET_EXPERIENCE;
        if (pet->in_room == NOWHERE) {
            char_to_room(pet, SECOND_ROOM);
        }
        GET_GOLD(&m_player) = BUYER_GOLD;
    }

    // Runs the pet shop as the player typing "buy <argument>" in room 0.
    int buy(const char* argument)
    {
        char line[MAX_INPUT_LENGTH];
        std::strncpy(line, argument, sizeof(line) - 1);
        line[sizeof(line) - 1] = '\0';
        return pet_shops(nullptr, &m_player, CMD_BUY, line, SPECIAL_COMMAND, nullptr);
    }

private:
    // The mob table and its index, on the heap.
    std::unique_ptr<char_data[]> m_prototypes;
    std::unique_ptr<index_data[]> m_index;
    // The prototype's keywords and short description.
    char m_prototype_name[16] = "orc";
    // The game's mob table, put back by TearDown.
    char_data* m_saved_mob_proto = nullptr;
    index_data* m_saved_mob_index = nullptr;
    int m_saved_top_of_mobt = 0;
    // The zone install_zone_commands makes and its commands; they outlive the mobs the reset
    // loads, whose removal counts them off their 'M' command.
    reset_com m_zone_commands[ZONE_COMMAND_COUNT] {};
    zone_data m_zone {};
};

} // namespace

// ---- read_mobile ----

TEST_F(ReadMobileBoundsTest, ARealNumberBeforeTheTableReadsNothing)
{
    const int characters_before = count_characters();

    testing::internal::CaptureStderr();
    const char_data* mob = read_mobile(NOT_FOUND, REAL);
    const std::string logged = testing::internal::GetCapturedStderr();

    EXPECT_EQ(nullptr, mob);
    EXPECT_EQ(characters_before, count_characters());
    EXPECT_NE(std::string::npos,
        logged.find("SYSERR: read_mobile: real number -1 is outside the mob table (0 to 0)."))
        << logged;
}

TEST_F(ReadMobileBoundsTest, ARealNumberPastTheTableReadsNothing)
{
    const int characters_before = count_characters();

    testing::internal::CaptureStderr();
    const char_data* mob = read_mobile(PAST_THE_TABLE, REAL);
    const std::string logged = testing::internal::GetCapturedStderr();

    EXPECT_EQ(nullptr, mob);
    EXPECT_EQ(characters_before, count_characters());
    EXPECT_NE(std::string::npos,
        logged.find("SYSERR: read_mobile: real number 1 is outside the mob table (0 to 0)."))
        << logged;
}

TEST_F(ReadMobileBoundsTest, TheLastRealNumberInTheTableMakesAMob)
{
    const char_data* mob = read_mobile(PROTOTYPE_REAL_NUMBER, REAL);

    ASSERT_NE(nullptr, mob);
    EXPECT_EQ(PROTOTYPE_REAL_NUMBER, mob->nr);
    EXPECT_EQ(mob, character_list);
}

// A prototype with no strength is given some; the report names the prototype's vnum, looked up
// by its real number.
TEST_F(ReadMobileBoundsTest, AMobReadByVnumWithItsStatsFixedIsReportedByItsVnum)
{
    prototype().abilities.str = 0;

    testing::internal::CaptureStderr();
    const char_data* mob = read_mobile(PROTOTYPE_VNUM, VIRT);
    const std::string logged = testing::internal::GetCapturedStderr();

    ASSERT_NE(nullptr, mob);
    EXPECT_NE(std::string::npos, logged.find("Mobile 1 had its stats fixed.")) << logged;
}

// ---- the script command LOAD_MOB ----

// A mob's script loads a mob no prototype has into ch3, then tells the one entering it ran: the
// line is reported and loads nothing, and the script goes on.
TEST_F(ReadMobileBoundsTest, ALoadMobOfAMissingVnumLoadsNothingAndTheScriptGoesOn)
{
    install_script(ON_ENTER,
        { { SCRIPT_LOAD_MOB, nullptr, { MISSING_VNUM, SCRIPT_PARAM_CH3 } },
            { SCRIPT_SEND_TO_CHAR, SCRIPT_RAN_MESSAGE, { SCRIPT_PARAM_CH2 } } });
    make_mob("loader", SCRIPT_VNUM);
    const int characters_before = count_characters();

    testing::internal::CaptureStderr();
    call_trigger(ON_ENTER, &world[0], &m_player, 0);
    const std::string logged = testing::internal::GetCapturedStderr();

    EXPECT_EQ(characters_before, count_characters());
    EXPECT_TRUE(output_has(SCRIPT_RAN_MESSAGE)) << output();
    EXPECT_NE(std::string::npos, logged.find("(load mob): mobile vnum 9999 not found")) << logged;
    EXPECT_EQ(std::string::npos, logged.find("SYSERR: read_mobile")) << logged;
}

TEST_F(ReadMobileBoundsTest, ALoadMobOfAVnumInTheTableLoadsTheMob)
{
    install_script(ON_ENTER,
        { { SCRIPT_LOAD_MOB, nullptr, { PROTOTYPE_VNUM, SCRIPT_PARAM_CH3 } },
            { SCRIPT_SEND_TO_CHAR, SCRIPT_RAN_MESSAGE, { SCRIPT_PARAM_CH2 } } });
    make_mob("loader", SCRIPT_VNUM);
    const int characters_before = count_characters();

    call_trigger(ON_ENTER, &world[0], &m_player, 0);

    ASSERT_EQ(characters_before + 1, count_characters());
    EXPECT_EQ(PROTOTYPE_REAL_NUMBER, character_list->nr);
    EXPECT_TRUE(output_has(SCRIPT_RAN_MESSAGE)) << output();
}

// ---- a zone reset's 'M' ----

// A zone's 'M' names a mob past the table (renum disables any such line, so only a test reaches
// this): the reset reports it, loads nothing, and the 'G' after it has no mob to give a stone to.
TEST_F(ReadMobileBoundsTest, AZoneResetOfAMobPastTheTableLoadsNothing)
{
    install_zone_commands(PAST_THE_TABLE);
    const int characters_before = count_characters();

    testing::internal::CaptureStderr();
    reset_zone(0);
    const std::string logged = testing::internal::GetCapturedStderr();

    EXPECT_EQ(characters_before, count_characters());
    EXPECT_EQ(nullptr, object_list) << "the 'G' after a failed 'M' made a stone";
    EXPECT_EQ(0, zone_load_mob().existing);
    EXPECT_NE(std::string::npos, logged.find("SYSERR: read_mobile: real number 1")) << logged;
    EXPECT_NE(std::string::npos,
        logged.find("ZONE ERROR: zone #0, command 1 (M): mob not found - nothing loaded"))
        << logged;
}

TEST_F(ReadMobileBoundsTest, AZoneResetOfAMobInTheTableLoadsItAndItsStone)
{
    install_zone_commands(PROTOTYPE_REAL_NUMBER);
    const int characters_before = count_characters();

    reset_zone(0);

    ASSERT_EQ(characters_before + 1, count_characters());
    const char_data* loaded = character_list;
    EXPECT_EQ(PROTOTYPE_REAL_NUMBER, loaded->nr);
    EXPECT_EQ(0, loaded->in_room);
    EXPECT_EQ(1, zone_load_mob().existing);
    ASSERT_NE(nullptr, loaded->carrying) << "the 'G' gave the mob its stone";
    EXPECT_EQ(real_object(STONE_VNUM), loaded->carrying->item_number);
}

// ---- the pet shop ----

// The pet on show has no prototype, so no copy of it can be read: the player is told there is
// no such pet and pays nothing.
TEST_F(ReadMobileBoundsTest, APetWithNoPrototypeIsNotSoldAndCostsNothing)
{
    link_second_room();
    char_data* horse = make_mob("horse", 0, SECOND_ROOM);
    show_pet(horse);
    const int characters_before = count_characters();

    testing::internal::CaptureStderr();
    const int handled = buy("horse");
    const std::string logged = testing::internal::GetCapturedStderr();

    EXPECT_EQ(TRUE, handled);
    EXPECT_EQ(characters_before, count_characters());
    EXPECT_EQ(BUYER_GOLD, GET_GOLD(&m_player));
    EXPECT_EQ(nullptr, m_player.followers);
    EXPECT_TRUE(output_has("There is no such pet!")) << output();
    EXPECT_NE(std::string::npos, logged.find("SYSERR: read_mobile: real number -1")) << logged;
}

TEST_F(ReadMobileBoundsTest, APetFromTheTableIsSoldAndFollowsTheBuyer)
{
    link_second_room();
    char_data* orc = read_mobile(PROTOTYPE_REAL_NUMBER, REAL);
    show_pet(orc);
    const int characters_before = count_characters();

    const int handled = buy("orc");

    EXPECT_EQ(TRUE, handled);
    ASSERT_EQ(characters_before + 1, count_characters());
    const char_data* bought = character_list;
    EXPECT_EQ(PROTOTYPE_REAL_NUMBER, bought->nr);
    EXPECT_EQ(0, bought->in_room);
    EXPECT_TRUE(IS_SET(MOB_FLAGS(bought), MOB_PET));
    ASSERT_NE(nullptr, m_player.followers);
    EXPECT_EQ(bought, m_player.followers->follower);
    EXPECT_EQ(BUYER_GOLD - PET_PRICE, GET_GOLD(&m_player));
    EXPECT_TRUE(output_has("May you enjoy your pet.")) << output();
}
