/* The walks that set off a trigger on everyone or everything in a room (script.cpp): each mob or
 * item runs once for one entry, say or signal, whatever the scripts move, make or remove. */
#include "scripted_room_fixture.h"

#include <string>
#include <vector>

ACMD(do_say);
ACMD(do_remove);
ACMD(do_wear);
int run_script(struct info_script* info, struct script_data* position);
int trigger_room_event(int trigger_type, room_data* room, char_data* ch);

extern struct index_data* mob_index;
extern struct char_data* mob_proto;
extern int top_of_mobt;

namespace {

using scripted_room::body_line;
using scripted_room::OTHER_SCRIPT_VNUM;
using scripted_room::ROOM_VNUM;
using scripted_room::SCRIPT_VNUM;
using scripted_room::ScriptedRoomFixture;
using scripted_room::SECOND_ROOM;
using scripted_room::SECOND_ROOM_VNUM;
using scripted_room::trigger_block;

/* The mob LOAD_MOB makes in these tests; it runs OTHER_SCRIPT_VNUM. */
constexpr int LOADED_MOB_VNUM = 1100;
/* A walk that has not ended after a mob ran this often never would: the scripts then remove it. */
constexpr int RUNAWAY_RUNS = 200;

class ScriptRoomWalk : public ScriptedRoomFixture {
protected:
    void SetUp() override
    {
        ScriptedRoomFixture::SetUp();
        link_second_room();
        m_saved_mob_index = mob_index;
        m_saved_mob_proto = mob_proto;
        m_saved_top_of_mobt = top_of_mobt;
        clear_char(&m_loaded_mob_prototype, MOB_ISNPC);
        SET_BIT(MOB_FLAGS(&m_loaded_mob_prototype), MOB_ISNPC);
        m_loaded_mob_prototype.nr = 0;
        m_loaded_mob_prototype.player.name = m_loaded_mob_name;
        m_loaded_mob_prototype.player.short_descr = m_loaded_mob_name;
        m_loaded_mob_prototype.player.race = RACE_HUMAN;
        m_loaded_mob_prototype.player.level = 10;
        m_loaded_mob_prototype.abilities.hit = scripted_room::MOB_HIT_POINTS;
        m_loaded_mob_prototype.tmpabilities.hit = scripted_room::MOB_HIT_POINTS;
        m_loaded_mob_prototype.specials.position = POSITION_STANDING;
        m_loaded_mob_prototype.specials.default_pos = POSITION_STANDING;
        m_loaded_mob_prototype.specials.script_number = OTHER_SCRIPT_VNUM;
        m_loaded_mob_index.virt = LOADED_MOB_VNUM;
        mob_index = &m_loaded_mob_index;
        mob_proto = &m_loaded_mob_prototype;
        top_of_mobt = 0;
    }

    void TearDown() override
    {
        // The loaded mobs share the prototype, so they go while it is still there.
        while (character_list != nullptr) {
            extract_char(character_list);
        }
        mob_index = m_saved_mob_index;
        mob_proto = m_saved_mob_proto;
        top_of_mobt = m_saved_top_of_mobt;
        release_cleared_character(&m_loaded_mob_prototype);
        ScriptedRoomFixture::TearDown();
    }

    /* A block that says which mob or item runs it, runs <body>, and removes a mob whose walk never
     * ends. */
    static trigger_block counted(int trigger_type, std::vector<body_line> body)
    {
        body.insert(body.begin(), { SCRIPT_SEND_TO_ROOM, "<%s>", { ROOM_VNUM, SCRIPT_PARAM_CH1_NAME } });
        body.push_back({ SCRIPT_SET_INT_SUM, nullptr, { SCRIPT_PARAM_INT1, SCRIPT_PARAM_INT1, script_typed_number(1) } });
        body.push_back({ SCRIPT_IF_INT_GREATER, nullptr, { SCRIPT_PARAM_INT1, script_typed_number(RUNAWAY_RUNS) } });
        body.push_back({ SCRIPT_EXTRACT_CHAR, nullptr, { SCRIPT_PARAM_CH1 } });
        return { trigger_type, body };
    }

    /* The names in the output's <> marks, in order. */
    std::string ran() const
    {
        const std::string text = output();
        std::string names;
        for (std::size_t at = text.find('<'); at != std::string::npos; at = text.find('<', at + 1)) {
            names += text.substr(at + 1, text.find('>', at) - at - 1) + " ";
        }
        return names;
    }

    void clear_output()
    {
        RELEASE(m_descriptor.large_outbuf);
        m_descriptor.output = m_descriptor.small_outbuf;
        m_descriptor.output[0] = '\0';
        m_descriptor.bufptr = 0;
        m_descriptor.bufspace = SMALL_BUFSIZE - 1;
    }

    void extract_everyone()
    {
        while (character_list != nullptr) {
            extract_char(character_list);
        }
    }

private:
    char m_loaded_mob_name[8] = "loaded";
    char_data m_loaded_mob_prototype {};
    index_data m_loaded_mob_index {};
    index_data* m_saved_mob_index = nullptr;
    char_data* m_saved_mob_proto = nullptr;
    int m_saved_top_of_mobt = 0;
};

/* Guards who each call for help, and who come to whoever calls: coming puts a guard at the end of
 * the room's list, and the walk once went round them for ever. */
TEST_F(ScriptRoomWalk, GuardsWhoCallForHelpEachRunOnce)
{
    const body_line come_to_caller = { SCRIPT_TELEPORT_CHAR, nullptr, { SCRIPT_PARAM_CH2_ROOM, SCRIPT_PARAM_CH1 } };
    const body_line signal = { SCRIPT_SIGNAL_ROOM, "HELP", { SCRIPT_PARAM_CH1, SCRIPT_PARAM_CH1_ROOM } };
    for (const int trigger_type : { ON_ENTER, ON_BEFORE_ENTER, ON_HEAR_SAY }) {
        for (const int guard_count : { 2, 3, 4 }) {
            const std::string context = "trigger " + std::to_string(trigger_type) + ", guards " + std::to_string(guard_count);
            install_scripts({ { SCRIPT_VNUM, { counted(trigger_type, { signal }), { ON_HEAR_SIGNAL, { come_to_caller } } } } });
            for (int guard = 0; guard < guard_count; ++guard) {
                make_mob("guard", SCRIPT_VNUM);
            }
            clear_output();

            if (trigger_type == ON_HEAR_SAY) {
                run_command(do_say, "hello");
            } else {
                trigger_room_event(trigger_type, &world[0], &m_player);
            }

            EXPECT_EQ(guard_count, count_in_output("<guard>")) << context;
            extract_everyone();
        }
    }
}

/* The same with words: a guard who says HELP as someone enters, and guards who come at the word. */
TEST_F(ScriptRoomWalk, GuardsWhoShoutForHelpEachRunOnce)
{
    install_scripts({ { SCRIPT_VNUM,
        { counted(ON_ENTER, { { SCRIPT_DO_SAY, "HELP", { SCRIPT_PARAM_CH1 } } }),
            { ON_HEAR_SAY, { { SCRIPT_TELEPORT_CHAR, nullptr, { SCRIPT_PARAM_CH2_ROOM, SCRIPT_PARAM_CH1 } } } } } } });
    make_mob("guard", SCRIPT_VNUM);
    make_mob("guard", SCRIPT_VNUM);

    trigger_room_event(ON_ENTER, &world[0], &m_player);

    EXPECT_EQ(2, count_in_output("<guard>"));
}

/* What the walks always did, and still do. */
TEST_F(ScriptRoomWalk, MobsRunInTheOrderTheyStand)
{
    install_scripts({ { SCRIPT_VNUM, { counted(ON_ENTER, {}), counted(ON_HEAR_SAY, {}) } } });
    make_mob("one", SCRIPT_VNUM);
    make_mob("quiet", 0);
    make_mob("two", SCRIPT_VNUM);
    make_mob("three", SCRIPT_VNUM);

    trigger_room_event(ON_ENTER, &world[0], &m_player);
    EXPECT_EQ("one two three ", ran());
    clear_output();
    run_command(do_say, "hello");
    EXPECT_EQ("one two three ", ran());
}

TEST_F(ScriptRoomWalk, AMobLoadedAsSomeoneEntersStillRuns)
{
    install_scripts({ { SCRIPT_VNUM,
                          { counted(ON_ENTER,
                              { { SCRIPT_LOAD_MOB, nullptr, { LOADED_MOB_VNUM, SCRIPT_PARAM_CH3 } },
                                  { SCRIPT_TELEPORT_CHAR, nullptr, { ROOM_VNUM, SCRIPT_PARAM_CH3 } } }) } },
        { OTHER_SCRIPT_VNUM, { counted(ON_ENTER, {}) } } });
    make_mob("loader", SCRIPT_VNUM);

    trigger_room_event(ON_ENTER, &world[0], &m_player);

    EXPECT_EQ("loader loaded ", ran());
}

/* The new mob often gets the address of the one just removed, which had run already. */
TEST_F(ScriptRoomWalk, AMobLoadedInPlaceOfOneThatHasRunStillRuns)
{
    install_scripts({ { SCRIPT_VNUM,
                          { counted(ON_HEAR_SAY,
                              { { SCRIPT_LOAD_MOB, nullptr, { LOADED_MOB_VNUM, SCRIPT_PARAM_CH3 } },
                                  { SCRIPT_TELEPORT_CHAR, nullptr, { ROOM_VNUM, SCRIPT_PARAM_CH3 } },
                                  { SCRIPT_EXTRACT_CHAR, nullptr, { SCRIPT_PARAM_CH1 } } }) } },
        { OTHER_SCRIPT_VNUM, { counted(ON_HEAR_SAY, {}) } } });
    make_mob("a", SCRIPT_VNUM);
    make_mob("b", SCRIPT_VNUM);
    make_mob("c", SCRIPT_VNUM);

    run_command(do_say, "hello");

    EXPECT_EQ("a b c loaded loaded loaded ", ran());
}

/* A mob made after the speaker was removed hears the say, even at the speaker's address. */
TEST_F(ScriptRoomWalk, AMobLoadedInPlaceOfTheSpeakerHearsTheSay)
{
    install_scripts({ { SCRIPT_VNUM,
                          { counted(ON_HEAR_SAY,
                              { { SCRIPT_EXTRACT_CHAR, nullptr, { SCRIPT_PARAM_CH2 } },
                                  { SCRIPT_LOAD_MOB, nullptr, { LOADED_MOB_VNUM, SCRIPT_PARAM_CH3 } },
                                  { SCRIPT_TELEPORT_CHAR, nullptr, { ROOM_VNUM, SCRIPT_PARAM_CH3 } } }) } },
        { OTHER_SCRIPT_VNUM, { counted(ON_HEAR_SAY, {}) } } });
    /* So that the allocator gives the loaded mob the speaker's address (not under ASan, which holds
     * freed memory back): take every free block of a mob's size, free enough to fill the cache that
     * calloc does not look in, then free one between two still taken, which the speaker gets. */
    constexpr std::size_t TAKEN_BLOCKS = 64;
    constexpr std::size_t CACHED_BLOCKS = 7;
    constexpr std::size_t SPEAKER_BLOCK = 50;
    std::vector<std::vector<char>> blocks(TAKEN_BLOCKS, std::vector<char>(sizeof(char_data)));
    for (std::size_t block = 0; block < CACHED_BLOCKS; ++block) {
        blocks[block] = std::vector<char>();
    }
    blocks[SPEAKER_BLOCK] = std::vector<char>();
    char_data* const speaker = make_mob("speaker", 0);
    make_mob("remover", SCRIPT_VNUM);

    run_command_as(speaker, do_say, "hello");

    EXPECT_EQ("remover loaded ", ran());
}

/* A listener who leaves ends a say for the ones after it (test_scripts_known_bugs.py), as always. */
TEST_F(ScriptRoomWalk, ASayStillEndsAfterAListenerWhoLeavesTheRoom)
{
    install_scripts({ { SCRIPT_VNUM, { counted(ON_HEAR_SAY, { { SCRIPT_TELEPORT_CHAR, nullptr, { SECOND_ROOM_VNUM, SCRIPT_PARAM_CH1 } } }) } } });
    make_mob("one", SCRIPT_VNUM);
    make_mob("two", SCRIPT_VNUM);

    run_command(do_say, "hello");

    EXPECT_EQ("one ", ran());
}

/* What the helps tell builders (ON_ENTER, ON_HEAR_SAY): the mobs after one that moves itself, or that
 * removes itself and the next in line, are skipped, and a DO_WAIT before the row avoids it. */
TEST_F(ScriptRoomWalk, AWaitBeforeAMobMovesOrRemovesItselfLetsTheOthersRun)
{
    const body_line wait = { SCRIPT_DO_WAIT, nullptr, { 4 } };
    const std::vector<body_line> move_self = { { SCRIPT_TELEPORT_CHAR, nullptr, { SECOND_ROOM_VNUM, SCRIPT_PARAM_CH1 } } };
    const std::vector<body_line> remove_self = { { SCRIPT_EXTRACT_CHAR, nullptr, { SCRIPT_PARAM_CH1 } } };
    struct skip_case {
        const char* name;
        std::vector<body_line> rows;
        bool waits;
        const char* expected;
    };
    const std::vector<skip_case> cases = {
        { "moves itself", move_self, false, "first " },
        { "waits, then moves itself", move_self, true, "first second third " },
        { "removes only itself", remove_self, false, "first second third " },
    };
    for (const int trigger_type : { ON_ENTER, ON_BEFORE_ENTER, ON_HEAR_SAY }) {
        for (const skip_case& tried : cases) {
            std::vector<body_line> body = tried.rows;
            if (tried.waits) {
                body.insert(body.begin(), wait);
            }
            install_scripts({ { SCRIPT_VNUM, { counted(trigger_type, body) } }, { OTHER_SCRIPT_VNUM, { counted(trigger_type, {}) } } });
            make_mob("first", SCRIPT_VNUM);
            make_mob("second", OTHER_SCRIPT_VNUM);
            make_mob("third", OTHER_SCRIPT_VNUM);
            clear_output();

            if (trigger_type == ON_HEAR_SAY) {
                run_command(do_say, "hello");
            } else {
                trigger_room_event(trigger_type, &world[0], &m_player);
            }

            EXPECT_EQ(tried.expected, ran()) << tried.name << ", trigger " << trigger_type;
            extract_everyone();
        }
    }
}

/* What the helps tell builders of RETURN_FALSE: on an entry the mobs after it are skipped, and on
 * ON_ENTER the items too; a say goes on. In ON_BEFORE_ENTER it keeps the character out, unless a
 * DO_WAIT came first. */
TEST_F(ScriptRoomWalk, ReturnFalseEndsAnEntryButNotASay)
{
    const body_line return_false = { SCRIPT_RETURN_FALSE, nullptr, {} };
    install_scripts({ { SCRIPT_VNUM,
                          { counted(ON_ENTER, { return_false }), counted(ON_BEFORE_ENTER, { return_false }),
                              counted(ON_HEAR_SAY, { return_false }) } },
        { OTHER_SCRIPT_VNUM,
            { { ON_ENTER, { { SCRIPT_SEND_TO_ROOM, "<other>", { ROOM_VNUM } } } }, counted(ON_BEFORE_ENTER, {}),
                counted(ON_HEAR_SAY, {}) } } });
    char_data* const first = make_mob("first", SCRIPT_VNUM);
    make_mob("second", OTHER_SCRIPT_VNUM);
    obj_data* const item = make_scripted(scripted_room::STONE_VNUM);
    item->obj_flags.script_number = OTHER_SCRIPT_VNUM;
    obj_to_room(item, 0);

    trigger_room_event(ON_ENTER, &world[0], &m_player);
    EXPECT_EQ("first ", ran());
    clear_output();
    EXPECT_EQ(0, trigger_room_event(ON_BEFORE_ENTER, &world[0], &m_player));
    EXPECT_EQ("first ", ran());
    clear_output();
    run_command(do_say, "hello");
    EXPECT_EQ("first second ", ran());
    clear_output();

    // Without the RETURN_FALSE the second mob and the item both run.
    extract_char(first);
    trigger_room_event(ON_ENTER, &world[0], &m_player);
    EXPECT_EQ("other other ", ran());

    install_scripts({ { SCRIPT_VNUM, { { ON_BEFORE_ENTER, { { SCRIPT_DO_WAIT, nullptr, { 4 } }, return_false } } } } });
    extract_everyone();
    make_mob("waiter", SCRIPT_VNUM);
    EXPECT_EQ(1, trigger_room_event(ON_BEFORE_ENTER, &world[0], &m_player)) << "the wait lets the character in";
}

/* An item made during the walk was not there when it began, even at the address of one that was. */
TEST_F(ScriptRoomWalk, AnItemMadeInPlaceOfARemovedOneDoesNotRun)
{
    install_scripts({ { SCRIPT_VNUM,
                          { { ON_ENTER,
                              { { SCRIPT_ASSIGN_ROOM, nullptr, { scripted_room::STONE_VNUM, SCRIPT_PARAM_OB2, SCRIPT_PARAM_CH1_ROOM, SCRIPT_PARAM_INT1 } },
                                  { SCRIPT_EXTRACT_OBJ, nullptr, { SCRIPT_PARAM_OB2 } },
                                  { SCRIPT_LOAD_OBJ, nullptr, { scripted_room::RING_VNUM, SCRIPT_PARAM_OB3 } },
                                  { SCRIPT_OBJ_TO_ROOM, nullptr, { SCRIPT_PARAM_OB3, SCRIPT_PARAM_CH1_ROOM } } } } } },
        { OTHER_SCRIPT_VNUM, { { ON_ENTER, { { SCRIPT_SEND_TO_CHAR, "The new item ran.", { SCRIPT_PARAM_CH1 } } } } } } });
    prototype_for(scripted_room::RING_VNUM).obj_flags.script_number = OTHER_SCRIPT_VNUM;
    obj_to_room(make_scripted(scripted_room::STONE_VNUM), 0);
    obj_to_room(make_scripted(scripted_room::BREAD_VNUM), 0);

    trigger_room_event(ON_ENTER, &world[0], &m_player);

    EXPECT_EQ(2, count_contents(world[0].contents)) << "the ring in place of the stone, and the bread";
    EXPECT_FALSE(output_has("The new item ran."));
}

/* The same for a mob made while a signal runs. */
TEST_F(ScriptRoomWalk, AMobMadeInPlaceOfARemovedOneDoesNotHearTheSignal)
{
    install_scripts({ { SCRIPT_VNUM,
                          { counted(ON_HEAR_SAY, { { SCRIPT_SIGNAL_ROOM, "GO", { SCRIPT_PARAM_CH1, ROOM_VNUM } } }),
                              { ON_HEAR_SIGNAL,
                                  { { SCRIPT_LOAD_MOB, nullptr, { LOADED_MOB_VNUM, SCRIPT_PARAM_CH3 } },
                                      { SCRIPT_TELEPORT_CHAR, nullptr, { ROOM_VNUM, SCRIPT_PARAM_CH3 } },
                                      { SCRIPT_EXTRACT_CHAR, nullptr, { SCRIPT_PARAM_CH1 } } } } } },
        { OTHER_SCRIPT_VNUM, { counted(ON_HEAR_SIGNAL, {}) } } });
    char_data* const caller = make_mob("caller", SCRIPT_VNUM, SECOND_ROOM);
    make_mob("a", SCRIPT_VNUM);
    make_mob("b", SCRIPT_VNUM);
    make_mob("c", SCRIPT_VNUM);
    char_from_room(&m_player);
    char_to_room(&m_player, 0);

    call_trigger(ON_HEAR_SAY, caller, &m_player, const_cast<char*>("go"));

    EXPECT_EQ("caller ", ran());
}

/* ---- Items hung on a belt that a script takes ---- */

class ScriptBelt : public ScriptRoomWalk {
protected:
    void SetUp() override
    {
        ScriptRoomWalk::SetUp();
        prototype_for(scripted_room::STONE_VNUM).obj_flags.wear_flags = ITEM_TAKE | ITEM_WEAR_WAISTE;
        prototype_for(scripted_room::RING_VNUM).obj_flags.wear_flags = ITEM_TAKE | ITEM_WEAR_BELT;
    }

    /* A belt on the player, with two rings hung on it. */
    obj_data* wear_belt_with_rings()
    {
        obj_data* const belt = make_object(scripted_room::STONE_VNUM, 0);
        obj_to_char(belt, &m_player);
        run_command(do_wear, "stone");
        for (int ring = 0; ring < 2; ++ring) {
            obj_to_char(make_object(scripted_room::RING_VNUM, 0), &m_player);
            run_command(do_wear, "ring");
        }
        EXPECT_EQ(belt, m_player.equipment[WEAR_WAISTE]);
        EXPECT_NE(nullptr, m_player.equipment[WEAR_BELT_1]);
        EXPECT_NE(nullptr, m_player.equipment[WEAR_BELT_2]);
        clear_output();
        return belt;
    }

    void run_row(int command_type, obj_data* object, int destination)
    {
        script_data rows[2] {};
        rows[0].command_type = command_type;
        rows[0].number = 1;
        rows[0].param[0] = SCRIPT_PARAM_OB1;
        rows[0].param[1] = destination;
        rows[0].next = &rows[1];
        rows[1].command_type = SCRIPT_ABORT;
        info_script info {};
        info.ob[0] = object;
        info.ch[0] = &m_player;
        run_script(&info, rows);
    }
};

struct belt_case {
    int command_type;
    int destination;
    // What the player carries afterwards: the two rings, and the belt when it is given back.
    int carried;
};

TEST_F(ScriptBelt, ItemsHungOnABeltComeOffWithItAsForRemove)
{
    for (const belt_case& row : { belt_case { SCRIPT_OBJ_TO_ROOM, ROOM_VNUM, 2 }, belt_case { SCRIPT_OBJ_TO_CHAR, SCRIPT_PARAM_CH1, 3 },
             belt_case { SCRIPT_OBJ_FROM_CHAR, SCRIPT_PARAM_CH1, 2 } }) {
        obj_data* const belt = wear_belt_with_rings();

        run_row(row.command_type, belt, row.destination);

        EXPECT_EQ(nullptr, m_player.equipment[WEAR_WAISTE]) << row.command_type;
        EXPECT_EQ(nullptr, m_player.equipment[WEAR_BELT_1]) << row.command_type;
        EXPECT_EQ(nullptr, m_player.equipment[WEAR_BELT_2]) << row.command_type;
        EXPECT_EQ(row.carried, count_contents(m_player.carrying)) << row.command_type;
        EXPECT_EQ(row.carried, IS_CARRYING_N(&m_player)) << row.command_type;
        EXPECT_EQ(2, count_in_output("You stop using a gold ring.")) << output();
        while (object_list != nullptr) {
            extract_obj(object_list);
        }
        EXPECT_EQ(0, IS_CARRYING_W(&m_player)) << row.command_type;
    }
}

/* A script puts the hung items in the wearer's hands however full they are: nothing falls to the
 * floor for others to take. */
TEST_F(ScriptBelt, HungItemsStayWithAWearerWhoCanCarryNoMore)
{
    for (const belt_case& row : { belt_case { SCRIPT_OBJ_TO_ROOM, SECOND_ROOM_VNUM, 2 }, belt_case { SCRIPT_OBJ_TO_CHAR, SCRIPT_PARAM_CH1, 3 },
             belt_case { SCRIPT_OBJ_FROM_CHAR, SCRIPT_PARAM_CH1, 2 } }) {
        obj_data* const belt = wear_belt_with_rings();
        const int most = CAN_CARRY_N(&m_player);
        while (IS_CARRYING_N(&m_player) < most) {
            obj_to_char(make_object(scripted_room::BREAD_VNUM, 0), &m_player);
        }

        run_row(row.command_type, belt, row.destination);

        EXPECT_EQ(nullptr, world[0].contents) << row.command_type;
        EXPECT_EQ(nullptr, m_player.equipment[WEAR_BELT_1]) << row.command_type;
        EXPECT_EQ(most + row.carried, count_contents(m_player.carrying)) << row.command_type;
        while (object_list != nullptr) {
            extract_obj(object_list);
        }
    }
}

/* A mob LOAD_MOB made and no row has placed has no floor to drop anything on. */
TEST_F(ScriptBelt, HungItemsStayWithAMobInNoRoom)
{
    char_data* const mob = make_mob("mob", 0);
    obj_data* const belt = make_object(scripted_room::STONE_VNUM, 0);
    obj_data* const ring = make_object(scripted_room::RING_VNUM, 0);
    equip_char(mob, belt, WEAR_WAISTE);
    equip_char(mob, ring, WEAR_BELT_1);
    while (IS_CARRYING_N(mob) < CAN_CARRY_N(mob)) {
        obj_to_char(make_object(scripted_room::BREAD_VNUM, 0), mob);
    }
    char_from_room(mob);
    mob->in_room = NOWHERE;
    clear_output();

    run_row(SCRIPT_OBJ_TO_ROOM, belt, SECOND_ROOM_VNUM);

    EXPECT_EQ(mob, ring->carried_by);
    EXPECT_EQ(NOWHERE, ring->in_room);
    EXPECT_EQ(nullptr, mob->equipment[WEAR_BELT_1]);
    EXPECT_EQ(nullptr, world[0].contents);
    EXPECT_EQ("", output()) << "nobody in the first room sees it";
    char_to_room(mob, 0);
}

/* The remove command still leaves everything on someone who can carry no more. */
TEST_F(ScriptBelt, RemoveStillRefusesABeltWhenTheInventoryIsFull)
{
    obj_data* const belt = wear_belt_with_rings();
    while (IS_CARRYING_N(&m_player) < CAN_CARRY_N(&m_player)) {
        obj_to_char(make_object(scripted_room::BREAD_VNUM, 0), &m_player);
    }

    run_command(do_remove, "stone");

    EXPECT_EQ(belt, m_player.equipment[WEAR_WAISTE]);
    EXPECT_NE(nullptr, m_player.equipment[WEAR_BELT_1]);
    EXPECT_NE(nullptr, m_player.equipment[WEAR_BELT_2]);
}

/* With room for one more, remove takes the belt off and drops what hung on it, as it always has. */
TEST_F(ScriptBelt, RemoveStillDropsHungItemsThereIsNoRoomFor)
{
    wear_belt_with_rings();
    while (IS_CARRYING_N(&m_player) < CAN_CARRY_N(&m_player) - 1) {
        obj_to_char(make_object(scripted_room::BREAD_VNUM, 0), &m_player);
    }

    run_command(do_remove, "stone");

    EXPECT_EQ(nullptr, m_player.equipment[WEAR_WAISTE]);
    EXPECT_EQ(2, count_contents(world[0].contents));
}

/* Destroying a worn belt leaves what hung on it with the wearer; so does destroying one hung item. */
TEST_F(ScriptBelt, DestroyingABeltDestroysNothingElse)
{
    obj_data* const belt = wear_belt_with_rings();

    run_row(SCRIPT_EXTRACT_OBJ, belt, 0);

    EXPECT_FALSE(is_in_object_list(belt));
    EXPECT_EQ(nullptr, m_player.equipment[WEAR_WAISTE]);
    EXPECT_EQ(nullptr, m_player.equipment[WEAR_BELT_1]);
    EXPECT_EQ(nullptr, m_player.equipment[WEAR_BELT_2]);
    EXPECT_EQ(2, count_contents(m_player.carrying));
    EXPECT_EQ(2, IS_CARRYING_N(&m_player));
    EXPECT_EQ(2, IS_CARRYING_W(&m_player));
    EXPECT_EQ(2, count_in_output("You stop using a gold ring.")) << output();
}

TEST_F(ScriptBelt, DestroyingAnythingButAWornBeltLeavesTheRestOn)
{
    obj_data* const belt = wear_belt_with_rings();
    obj_data* const spare = make_object(scripted_room::STONE_VNUM, 0);
    obj_to_char(spare, &m_player);
    obj_data* const hung = m_player.equipment[WEAR_BELT_1];
    obj_data* const on_floor = make_object(scripted_room::STONE_VNUM, 0);
    obj_to_room(on_floor, 0);

    for (obj_data* const object : { spare, hung, on_floor }) {
        run_row(SCRIPT_EXTRACT_OBJ, object, 0);
        EXPECT_FALSE(is_in_object_list(object));
    }

    EXPECT_EQ(belt, m_player.equipment[WEAR_WAISTE]);
    EXPECT_NE(nullptr, m_player.equipment[WEAR_BELT_2]);
    EXPECT_EQ(nullptr, m_player.carrying);
}

/* The other worn items, and a belt that is only carried, take nothing with them. */
TEST_F(ScriptBelt, OnlyAWornBeltTakesTheHungItemsOff)
{
    obj_data* const belt = wear_belt_with_rings();
    obj_data* const spare = make_object(scripted_room::STONE_VNUM, 0);
    obj_to_char(spare, &m_player);
    obj_data* const hung = m_player.equipment[WEAR_BELT_1];

    run_row(SCRIPT_OBJ_TO_ROOM, spare, ROOM_VNUM);
    run_row(SCRIPT_OBJ_TO_ROOM, hung, ROOM_VNUM);

    EXPECT_EQ(belt, m_player.equipment[WEAR_WAISTE]);
    EXPECT_EQ(nullptr, m_player.equipment[WEAR_BELT_1]);
    EXPECT_NE(nullptr, m_player.equipment[WEAR_BELT_2]);
}

} // namespace
