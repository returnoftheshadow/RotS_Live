/* Crash guards in run_script (script.cpp) for two commands that used to
 * dereference a pointer they never checked.
 *
 * CHANGE_EXIT_TO wrote tmprm->dir_option[dir]->to_room with no check that the
 * exit exists (and its range check, -1 < dir < 6, is always true in C).
 * TELEPORT_CHAR_XL used tmprm->number with no check that the room is set.
 * Both crashed with SIGSEGV when reached from a mob's ON_DIE script.  A bad
 * line is now reported and skipped; a good line behaves exactly as before.
 */
#include "../db.h"
#include "../handler.h"
#include "../object_skins.h"
#include "../protos.h"
#include "../script.h"
#include "../structs.h"
#include "../utils.h"
#include "test_cleanup.h"

#include <gtest/gtest.h>

#include <cstdlib>
#include <vector>

int run_script(struct info_script* info, struct script_data* position);
void clear_object(struct obj_data* obj);
void clear_char(struct char_data* ch, int mode);

extern struct room_data world;
extern int top_of_world;
extern struct descriptor_data* descriptor_list;
extern struct script_head* script_table;
extern int top_of_script_table;
extern int rev_dir[];
extern struct index_data* obj_index;
extern struct obj_data* obj_proto;
extern struct obj_data* object_list;
extern int top_of_objt;

namespace {

const int kRoomA = 0;
const int kRoomB = 1;
const int kRoomAVnum = 9100;
const int kRoomBVnum = 9101;

/* Rooms 0 and 1 as vnums 9100 and 9101 with no exits, put back afterwards. */
class TwoRooms {
public:
    TwoRooms()
    {
        if (room_data::BASE_WORLD == nullptr)
            world.create_bulk(2);
        m_saved_top = top_of_world;
        m_saved_descriptors = descriptor_list;
        descriptor_list = nullptr; // the reports mudlog; no stale descriptors from other tests
        top_of_world = kRoomB;
        for (int r : { kRoomA, kRoomB }) {
            m_saved[r].number = world[r].number;
            m_saved[r].people = world[r].people;
            for (int d = 0; d < NUM_OF_DIRS; ++d) {
                m_saved[r].exits[d] = world[r].dir_option[d];
                world[r].dir_option[d] = nullptr;
            }
            world[r].people = nullptr;
        }
        world[kRoomA].number = kRoomAVnum;
        world[kRoomB].number = kRoomBVnum;
    }

    ~TwoRooms()
    {
        for (int r : { kRoomA, kRoomB }) {
            world[r].number = m_saved[r].number;
            world[r].people = m_saved[r].people;
            for (int d = 0; d < NUM_OF_DIRS; ++d)
                world[r].dir_option[d] = m_saved[r].exits[d];
        }
        top_of_world = m_saved_top;
        descriptor_list = m_saved_descriptors;
    }

private:
    struct Saved {
        int number;
        char_data* people;
        room_direction_data* exits[NUM_OF_DIRS];
    } m_saved[2];
    int m_saved_top;
    descriptor_data* m_saved_descriptors;
};

/* A script as a linked list of commands numbered 1..n, ending in ABORT. */
class Script {
public:
    void add(int type, int p0 = 0, int p1 = 0, int p2 = 0)
    {
        script_data cmd {};
        cmd.command_type = type;
        cmd.param[0] = p0;
        cmd.param[1] = p1;
        cmd.param[2] = p2;
        m_nodes.push_back(cmd);
    }

    void set_param(size_t index, int param, int value) { m_nodes[index].param[param] = value; }
    void set_text(size_t index, char* text) { m_nodes[index].text = text; }

    int run(info_script& info)
    {
        add(SCRIPT_ABORT);
        for (size_t i = 0; i < m_nodes.size(); ++i) {
            m_nodes[i].number = static_cast<int>(i) + 1;
            m_nodes[i].next = (i + 1 < m_nodes.size()) ? &m_nodes[i + 1] : nullptr;
            m_nodes[i].prev = (i > 0) ? &m_nodes[i - 1] : nullptr;
        }
        return run_script(&info, &m_nodes[0]);
    }

private:
    std::vector<script_data> m_nodes;
};

info_script make_info()
{
    info_script info {};
    info.index = -1; // not in script_table; reports print script #-1
    return info;
}

/* A script run before any script table is loaded is named -1 by the timer, not looked up. */
TEST(ScriptRun, WithNoScriptTableTheScriptStillRuns)
{
    script_head* const saved_table = script_table;
    const int saved_top = top_of_script_table;
    script_table = nullptr;
    top_of_script_table = 0;
    info_script info = make_info();
    info.index = 0;
    Script script;

    EXPECT_EQ(1, script.run(info));

    script_table = saved_table;
    top_of_script_table = saved_top;
}

/* ---- CHANGE_EXIT_TO: RM1's exit <dir> now leads to <vnum> ---- */

TEST(ScriptChangeExitTo, ChangesAnExitThatExists)
{
    TwoRooms rooms;
    room_direction_data north {};
    north.to_room = kRoomA;
    world[kRoomA].dir_option[0] = &north;

    info_script info = make_info();
    info.rm[0] = &world[kRoomA];
    Script s;
    s.add(SCRIPT_CHANGE_EXIT_TO, SCRIPT_PARAM_RM1, 0, kRoomBVnum);
    s.run(info);

    EXPECT_EQ(kRoomB, north.to_room);
    world[kRoomA].dir_option[0] = nullptr;
}

TEST(ScriptChangeExitTo, SkipsAnExitThatDoesNotExist)
{
    TwoRooms rooms;
    info_script info = make_info();
    info.rm[0] = &world[kRoomA];
    Script s;
    s.add(SCRIPT_CHANGE_EXIT_TO, SCRIPT_PARAM_RM1, 0, kRoomBVnum);
    s.run(info); // used to write through a null exit

    EXPECT_EQ(nullptr, world[kRoomA].dir_option[0]);
}

TEST(ScriptChangeExitTo, SkipsADirectionOutsideTheSix)
{
    TwoRooms rooms;
    info_script info = make_info();
    info.rm[0] = &world[kRoomA];
    Script s;
    s.add(SCRIPT_CHANGE_EXIT_TO, SCRIPT_PARAM_RM1, NUM_OF_DIRS, kRoomBVnum);
    s.add(SCRIPT_CHANGE_EXIT_TO, SCRIPT_PARAM_RM1, -1, kRoomBVnum);
    s.run(info); // used to index past either end of dir_option

    for (int d = 0; d < NUM_OF_DIRS; ++d)
        EXPECT_EQ(nullptr, world[kRoomA].dir_option[d]);
}

/* ---- SET_EXIT_STATE <dir> <state> <room>: open/close/lock a door and its
 * other side.  Direction 0 is north, a real direction, but the command used
 * to treat a 0 as "not set" and silently do nothing. ---- */

/* A closed door from room A to room B in <dir>, and back again. */
class DoorBetweenRooms {
public:
    explicit DoorBetweenRooms(int dir)
        : m_dir(dir)
    {
        m_there.exit_info = EX_ISDOOR | EX_CLOSED;
        m_there.to_room = kRoomB;
        m_back.exit_info = EX_ISDOOR | EX_CLOSED;
        m_back.to_room = kRoomA;
        world[kRoomA].dir_option[dir] = &m_there;
        world[kRoomB].dir_option[rev_dir[dir]] = &m_back;
    }
    ~DoorBetweenRooms()
    {
        world[kRoomA].dir_option[m_dir] = nullptr;
        world[kRoomB].dir_option[rev_dir[m_dir]] = nullptr;
    }

    room_direction_data m_there {};
    room_direction_data m_back {};

private:
    int m_dir;
};

void open_door(int dir)
{
    info_script info = make_info();
    info.rm[0] = &world[kRoomA];
    Script s;
    s.add(SCRIPT_SET_EXIT_STATE, dir, 0, SCRIPT_PARAM_RM1);
    s.run(info);
}

TEST(ScriptSetExitState, OpensADoorToTheEast)
{
    TwoRooms rooms;
    DoorBetweenRooms door(1);
    open_door(1);
    EXPECT_FALSE(IS_SET(door.m_there.exit_info, EX_CLOSED));
    EXPECT_FALSE(IS_SET(door.m_back.exit_info, EX_CLOSED));
}

TEST(ScriptSetExitState, OpensADoorToTheNorth)
{
    TwoRooms rooms;
    DoorBetweenRooms door(0);
    open_door(0);
    EXPECT_FALSE(IS_SET(door.m_there.exit_info, EX_CLOSED));
    EXPECT_FALSE(IS_SET(door.m_back.exit_info, EX_CLOSED));
}

TEST(ScriptSetExitState, SkipsADirectionOutsideTheSix)
{
    TwoRooms rooms;
    DoorBetweenRooms door(0);
    open_door(NUM_OF_DIRS);
    open_door(-1);
    EXPECT_TRUE(IS_SET(door.m_there.exit_info, EX_CLOSED));
    EXPECT_TRUE(IS_SET(door.m_back.exit_info, EX_CLOSED));
}

/* ---- DO_REMOVE <ch> <slot> and ASSIGN_EQ <ch> <obj> <slot> <int>: equipment
 * slots run 0 to MAX_WEAR - 1.  DO_REMOVE used to treat slot 0 (the light) as
 * "not set", and neither checked the slot before indexing equipment[]. ---- */

/* A character standing in room A wearing one object in <slot>. */
class WornObject : public ::testing::Test {
protected:
    void SetUp() override
    {
        clear_char(&m_ch, MOB_VOID);
        char_to_room(&m_ch, kRoomA);
        clear_object(&m_obj);
        m_obj.in_room = NOWHERE;
        m_obj.obj_flags.type_flag = ITEM_OTHER;
        m_obj.short_description = m_short;
    }
    void TearDown() override
    {
        for (int slot = 0; slot < MAX_WEAR; ++slot)
            if (m_ch.equipment[slot])
                unequip_char(&m_ch, slot);
        if (m_obj.carried_by)
            obj_from_char(&m_obj);
        char_from_room(&m_ch);
        release_cleared_character(&m_ch);
    }
    void wear(int slot) { equip_char(&m_ch, &m_obj, slot); }

    TwoRooms m_rooms;
    char_data m_ch {};
    obj_data m_obj {};
    char m_short[16] = "a test object";
};

void remove_slot(char_data* ch, int slot)
{
    info_script info = make_info();
    info.ch[0] = ch;
    Script s;
    s.add(SCRIPT_DO_REMOVE, SCRIPT_PARAM_CH1, slot);
    s.run(info);
}

TEST_F(WornObject, DoRemoveTakesOffABodySlot)
{
    wear(WEAR_BODY);
    remove_slot(&m_ch, WEAR_BODY);
    EXPECT_EQ(nullptr, m_ch.equipment[WEAR_BODY]);
    EXPECT_EQ(&m_ch, m_obj.carried_by);
}

TEST_F(WornObject, DoRemoveTakesOffTheLight)
{
    wear(WEAR_LIGHT);
    remove_slot(&m_ch, WEAR_LIGHT);
    EXPECT_EQ(nullptr, m_ch.equipment[WEAR_LIGHT]);
    EXPECT_EQ(&m_ch, m_obj.carried_by);
}

/* Taking a worn object off a character (extract_obj -> obj_from_char, e.g. a
 * zone "A 10 2" after "L 4") removes its weight once: unequip_char already
 * takes it off, so obj_from_char must not take it off again. */
TEST_F(WornObject, ObjFromCharOnAWornObjectRemovesItsWeightOnce)
{
    m_obj.obj_flags.weight = 130;
    wear(WEAR_BODY);
    ASSERT_EQ(130, IS_CARRYING_W(&m_ch));
    obj_from_char(&m_obj);
    EXPECT_EQ(nullptr, m_ch.equipment[WEAR_BODY]);
    EXPECT_EQ(nullptr, m_obj.carried_by);
    EXPECT_EQ(0, IS_CARRYING_W(&m_ch));
}

/* The same for the common extract_obj(unequip_char(ch, pos)) pattern:
 * unequip_char leaves carried_by set, so obj_from_char runs on an object
 * that is in neither list and must not take its weight off a second time. */
TEST_F(WornObject, ObjFromCharAfterUnequipCharRemovesItsWeightOnce)
{
    m_obj.obj_flags.weight = 130;
    wear(WEAR_BODY);
    unequip_char(&m_ch, WEAR_BODY);
    ASSERT_EQ(0, IS_CARRYING_W(&m_ch));
    obj_from_char(&m_obj);
    EXPECT_EQ(nullptr, m_obj.carried_by);
    EXPECT_EQ(0, IS_CARRYING_W(&m_ch));
}

TEST_F(WornObject, DoRemoveSkipsASlotOutsideTheRange)
{
    wear(WEAR_BODY);
    remove_slot(&m_ch, MAX_WEAR);
    remove_slot(&m_ch, -1);
    EXPECT_EQ(&m_obj, m_ch.equipment[WEAR_BODY]);
}

/* Runs ASSIGN_EQ ch1 -> ob1 for <slot>, with int1 recording whether it found
 * something.  int1 starts at 7 so a line that never writes it is visible: an
 * out-of-range slot is a miss and must write 0, "not found". */
info_script assign_slot(char_data* ch, int slot)
{
    info_script info = make_info();
    info.ch[0] = ch;
    info.ints[0] = 7;
    Script s;
    s.add(SCRIPT_ASSIGN_EQ, SCRIPT_PARAM_CH1, SCRIPT_PARAM_OB1, slot);
    s.set_param(0, 3, SCRIPT_PARAM_INT1);
    s.run(info);
    return info;
}

TEST_F(WornObject, AssignEqFindsTheObjectInASlot)
{
    wear(WEAR_BODY);
    info_script info = assign_slot(&m_ch, WEAR_BODY);
    EXPECT_EQ(&m_obj, info.ob[0]);
    EXPECT_EQ(1, info.ints[0]);
}

TEST_F(WornObject, AssignEqSkipsASlotOutsideTheRange)
{
    wear(WEAR_BODY);
    info_script info = assign_slot(&m_ch, MAX_WEAR);
    EXPECT_EQ(nullptr, info.ob[0]);
    EXPECT_EQ(0, info.ints[0]);
    info = assign_slot(&m_ch, -1);
    EXPECT_EQ(nullptr, info.ob[0]);
    EXPECT_EQ(0, info.ints[0]);
}

/* ASSIGN_EQ with its character variable unset must find nothing.  It used to
 * keep whatever object an earlier line of the same run had touched and hand
 * that to the script as "found".  Here DO_DROP (also with an unset character)
 * is the earlier line: it looks up ob2 and drops nothing. */
TEST_F(WornObject, AssignEqWithAnUnsetCharacterFindsNothing)
{
    info_script info = make_info();
    info.ob[1] = &m_obj;
    info.ints[0] = 7;
    Script s;
    s.add(SCRIPT_DO_DROP, SCRIPT_PARAM_CH2, SCRIPT_PARAM_OB2);
    s.add(SCRIPT_ASSIGN_EQ, SCRIPT_PARAM_CH2, SCRIPT_PARAM_OB1, WEAR_BODY);
    s.set_param(1, 3, SCRIPT_PARAM_INT1);
    s.run(info);

    EXPECT_EQ(nullptr, info.ob[0]);
    EXPECT_EQ(0, info.ints[0]);
}

/* EQUIP_CHAR <ch> <vnum1..vnum5>: a 0 slot is empty.  Real number 0 became a
 * valid lookup result (the first object in the table must be loadable), so an
 * empty slot must be skipped before it is looked up -- otherwise, if an object
 * with vnum 0 ever exists, every empty slot loads a copy of it. */
class ObjectTableWithVnumZero : public WornObject {
protected:
    void SetUp() override
    {
        WornObject::SetUp();
        m_saved_index = obj_index;
        m_saved_proto = obj_proto;
        m_saved_top = top_of_objt;
        m_saved_list = object_list;
        m_index[0].virt = 0;
        clear_object(&m_proto[0]);
        m_proto[0].in_room = NOWHERE;
        m_proto[0].obj_flags.type_flag = ITEM_OTHER;
        m_proto[0].short_description = m_short;
        m_proto[0].name = m_short;
        obj_index = m_index;
        obj_proto = m_proto;
        top_of_objt = 0;
    }
    void TearDown() override
    {
        while (obj_data* carried = m_ch.carrying) {
            obj_from_char(carried);
            delete carried;
        }
        object_list = m_saved_list;
        obj_index = m_saved_index;
        obj_proto = m_saved_proto;
        top_of_objt = m_saved_top;
        WornObject::TearDown();
    }
    int carried()
    {
        int n = 0;
        for (obj_data* o = m_ch.carrying; o; o = o->next_content)
            ++n;
        for (int slot = 0; slot < MAX_WEAR; ++slot)
            if (m_ch.equipment[slot] && m_ch.equipment[slot] != &m_obj)
                ++n;
        return n;
    }

    index_data m_index[1] {};
    obj_data m_proto[1] {};
    index_data* m_saved_index;
    obj_data* m_saved_proto;
    int m_saved_top;
    obj_data* m_saved_list;
};

TEST_F(ObjectTableWithVnumZero, EquipCharSkipsEmptySlots)
{
    info_script info = make_info();
    info.ch[0] = &m_ch;
    Script s;
    s.add(SCRIPT_EQUIP_CHAR, SCRIPT_PARAM_CH1);
    s.run(info);
    EXPECT_EQ(0, carried());
}

/* ---- TELEPORT_CHAR_XL: move CH1 to <room variable> ---- */

/* TELEPORT_CHAR_XL runs only when run_script's tmpint, left by an earlier
 * command, is not negative (an old quirk, deliberately unchanged).  A
 * TELEPORT_CHAR on an unset character looks up a room that exists and moves
 * no one, which leaves tmpint >= 0 so the XL line is reached. */
void reach_teleport_xl(Script& s)
{
    s.add(SCRIPT_TELEPORT_CHAR, kRoomBVnum, SCRIPT_PARAM_CH2);
}

class TeleportXL : public ::testing::Test {
protected:
    void SetUp() override
    {
        clear_char(&m_ch, MOB_VOID);
        char_to_room(&m_ch, kRoomA);
    }
    void TearDown() override
    {
        char_from_room(&m_ch);
        release_cleared_character(&m_ch);
    }

    TwoRooms m_rooms;
    char_data m_ch {};
};

TEST_F(TeleportXL, MovesTheCharacterToASetRoom)
{
    info_script info = make_info();
    info.ch[0] = &m_ch;
    info.rm[0] = &world[kRoomB];
    Script s;
    reach_teleport_xl(s);
    s.add(SCRIPT_TELEPORT_CHAR_XL, SCRIPT_PARAM_RM1, SCRIPT_PARAM_CH1);
    s.run(info);

    EXPECT_EQ(kRoomB, m_ch.in_room);
}

TEST_F(TeleportXL, SkipsARoomVariableThatIsNotSet)
{
    info_script info = make_info();
    info.ch[0] = &m_ch;
    Script s;
    reach_teleport_xl(s);
    s.add(SCRIPT_TELEPORT_CHAR_XL, SCRIPT_PARAM_RM1, SCRIPT_PARAM_CH1);
    s.run(info); // used to read the number of a null room

    EXPECT_EQ(kRoomA, m_ch.in_room);
}

TEST_F(TeleportXL, SkipsTheRoomOfACharacterThatIsNotSet)
{
    info_script info = make_info();
    info.ch[0] = &m_ch;
    Script s;
    reach_teleport_xl(s);
    s.add(SCRIPT_TELEPORT_CHAR_XL, SCRIPT_PARAM_CH3_ROOM, SCRIPT_PARAM_CH1);
    s.run(info);

    EXPECT_EQ(kRoomA, m_ch.in_room);
}

/* ---- SECTION: a title row for the editor's list.  It does nothing when the
 * script runs, and an IF looks past it to the command or block it guards. ---- */

TEST(ScriptSection, TheScriptRunsOnPastASection)
{
    info_script info = make_info();
    Script s;
    s.add(SCRIPT_SECTION);
    s.add(SCRIPT_SET_INT_VALUE, 7, SCRIPT_PARAM_INT2);
    s.run(info);

    EXPECT_EQ(7, info.ints[1]);
}

TEST(ScriptSection, AFalseIfSkipsTheBlockBehindASection)
{
    info_script info = make_info();
    Script s;
    s.add(SCRIPT_IF_INT_TRUE, SCRIPT_PARAM_INT1); // int1 is 0: false
    s.add(SCRIPT_SECTION);
    s.add(SCRIPT_SECTION);
    s.add(SCRIPT_BEGIN);
    s.add(SCRIPT_SET_INT_VALUE, 7, SCRIPT_PARAM_INT2);
    s.add(SCRIPT_END);
    s.add(SCRIPT_SET_INT_VALUE, 9, SCRIPT_PARAM_INT3);
    s.run(info);

    EXPECT_EQ(0, info.ints[1]); // inside the skipped block
    EXPECT_EQ(9, info.ints[2]); // after it
}

TEST(ScriptSection, ATrueIfRunsTheBlockBehindASection)
{
    info_script info = make_info();
    info.ints[0] = 1;
    Script s;
    s.add(SCRIPT_IF_INT_TRUE, SCRIPT_PARAM_INT1);
    s.add(SCRIPT_SECTION);
    s.add(SCRIPT_BEGIN);
    s.add(SCRIPT_SET_INT_VALUE, 7, SCRIPT_PARAM_INT2);
    s.add(SCRIPT_END);
    s.run(info);

    EXPECT_EQ(7, info.ints[1]);
}

TEST(ScriptSection, AFalseIfSkipsTheOneCommandBehindASection)
{
    info_script info = make_info();
    Script s;
    s.add(SCRIPT_IF_INT_TRUE, SCRIPT_PARAM_INT1); // false
    s.add(SCRIPT_SECTION);
    s.add(SCRIPT_SET_INT_VALUE, 7, SCRIPT_PARAM_INT2); // the guarded command
    s.add(SCRIPT_SET_INT_VALUE, 9, SCRIPT_PARAM_INT3);
    s.run(info);

    EXPECT_EQ(0, info.ints[1]);
    EXPECT_EQ(9, info.ints[2]);
}

/* Every IF command shares the look-past-sections rule. */
TEST(ScriptSection, EveryKindOfIfLooksPastASection)
{
    const int tests[] = { SCRIPT_IF_INT_EQUAL, SCRIPT_IF_INT_LESS, SCRIPT_IF_INT_GREATER,
        SCRIPT_IF_INT_TRUE, SCRIPT_IF_INT_FALSE, SCRIPT_IF_IS_NPC, SCRIPT_IF_STR_EQUAL,
        SCRIPT_IF_STR_CONTAINS, SCRIPT_IF_ROOM_SUNLIT };
    for (int type : tests) {
        TwoRooms rooms;
        char_data player {};
        char one[] = "one";
        char two[] = "TWO";
        info_script info = make_info();
        info.ints[0] = 1; // int1
        info.ints[2] = 5; // int3; int2 stays 0 and takes the result
        info.ch[0] = &player; // not an NPC
        info.str[0] = one;
        info.rm[0] = &world[kRoomA];
        Script s;
        switch (type) {
        case SCRIPT_IF_INT_EQUAL: // 1 == 5
        case SCRIPT_IF_INT_GREATER: // 1 > 5
            s.add(type, SCRIPT_PARAM_INT1, SCRIPT_PARAM_INT3);
            break;
        case SCRIPT_IF_INT_LESS: // 5 < 1
            s.add(type, SCRIPT_PARAM_INT3, SCRIPT_PARAM_INT1);
            break;
        case SCRIPT_IF_INT_TRUE: // 0 > 0
            s.add(type, SCRIPT_PARAM_INT2);
            break;
        case SCRIPT_IF_INT_FALSE: // 1 < 1
            s.add(type, SCRIPT_PARAM_INT1);
            break;
        case SCRIPT_IF_IS_NPC:
            s.add(type, SCRIPT_PARAM_CH1);
            break;
        case SCRIPT_IF_STR_EQUAL:
        case SCRIPT_IF_STR_CONTAINS:
            s.add(type, SCRIPT_PARAM_STR1);
            s.set_text(0, two);
            break;
        case SCRIPT_IF_ROOM_SUNLIT:
            s.add(type, SCRIPT_PARAM_RM1);
            break;
        }
        s.add(SCRIPT_SECTION);
        s.add(SCRIPT_BEGIN);
        s.add(SCRIPT_SET_INT_VALUE, 7, SCRIPT_PARAM_INT2);
        s.add(SCRIPT_END);
        s.add(SCRIPT_SET_INT_VALUE, 9, SCRIPT_PARAM_INT3);
        s.run(info);

        EXPECT_EQ(0, info.ints[1]) << "IF type " << type << " ran the block it should skip";
        EXPECT_EQ(9, info.ints[2]) << "IF type " << type << " did not carry on after the block";
    }
}

} // namespace

/* ---- ON_PATH_END: a walker mob's end-of-route trigger (mob_walker.cpp) ---- */

namespace {

/* Puts one script in the script table for the life of a test. */
class OneScriptTable {
public:
    OneScriptTable(int number, const std::vector<int>& command_types)
        : m_saved_table(script_table)
        , m_saved_top(top_of_script_table)
    {
        m_nodes.resize(command_types.size());
        for (size_t i = 0; i < command_types.size(); ++i) {
            m_nodes[i].command_type = command_types[i];
            m_nodes[i].number = static_cast<int>(i) + 1;
            m_nodes[i].next = (i + 1 < command_types.size()) ? &m_nodes[i + 1] : nullptr;
            m_nodes[i].prev = (i > 0) ? &m_nodes[i - 1] : nullptr;
        }
        m_head.number = number;
        m_head.script = m_nodes.empty() ? nullptr : &m_nodes[0];
        script_table = &m_head;
        top_of_script_table = 0;
    }

    ~OneScriptTable()
    {
        script_table = m_saved_table;
        top_of_script_table = m_saved_top;
    }

private:
    script_head m_head {};
    std::vector<script_data> m_nodes;
    script_head* m_saved_table;
    int m_saved_top;
};

} // namespace

TEST(ScriptOnPathEnd, RunsItsBlock)
{
    OneScriptTable table(9900, { ON_DIE, SCRIPT_BEGIN, SCRIPT_END, ON_PATH_END, SCRIPT_BEGIN, SCRIPT_RETURN_FALSE, SCRIPT_END });
    char_data mob {};
    clear_char(&mob, MOB_ISNPC);
    ClearedCharacterRelease mob_release(&mob);
    mob.specials.script_number = 9900;

    EXPECT_EQ(0, call_trigger(ON_PATH_END, &mob, 0, 0)); // the block ran and returned FALSE

    free(mob.specials.script_info);
}

/* The trigger is not run for a waiting mob (as ON_DIE); the walker code puts
 * the end of the path off rather than lose the script (mob_walker.cpp). */
TEST(ScriptOnPathEnd, DoesNotRunForAWaitingMob)
{
    OneScriptTable table(9900, { ON_PATH_END, SCRIPT_BEGIN, SCRIPT_RETURN_FALSE, SCRIPT_END });
    char_data mob {};
    clear_char(&mob, MOB_ISNPC);
    ClearedCharacterRelease mob_release(&mob);
    mob.specials.script_number = 9900;
    SET_BIT(mob.specials.affected_by, AFF_WAITING);
    EXPECT_EQ(1, call_trigger(ON_PATH_END, &mob, 0, 0)); // the block would have returned FALSE

    REMOVE_BIT(mob.specials.affected_by, AFF_WAITING);
    EXPECT_EQ(0, call_trigger(ON_PATH_END, &mob, 0, 0)); // and does once the mob is free

    free(mob.specials.script_info);
}

TEST(ScriptOnPathEnd, IsQuietWithoutABlockOrAScript)
{
    OneScriptTable table(9900, { ON_DIE, SCRIPT_BEGIN, SCRIPT_RETURN_FALSE, SCRIPT_END });
    char_data mob {};
    clear_char(&mob, MOB_ISNPC);
    ClearedCharacterRelease mob_release(&mob);
    mob.specials.script_number = 9900;
    EXPECT_EQ(1, call_trigger(ON_PATH_END, &mob, 0, 0)); // the script has no ON_PATH_END block

    mob.specials.script_number = 0;
    EXPECT_EQ(1, call_trigger(ON_PATH_END, &mob, 0, 0)); // no script at all

    free(mob.specials.script_info);
}

/* ---- RESTYLE_OBJ <ob1-3> <vnum, int1-3 or obN.vnum>: change the object, in place, into another look ---- */

class ScriptRestyle : public WornObject {
protected:
    static constexpr int kBase = 4512, kSkin = 4513, kKey = 4600;

    void SetUp() override
    {
        WornObject::SetUp();
        m_saved_index = obj_index;
        m_saved_proto = obj_proto;
        m_saved_top = top_of_objt;
        const int vnums[3] = { kBase, kSkin, kKey };
        for (int i = 0; i < 3; ++i) {
            m_index[i].virt = vnums[i];
            clear_object(&m_proto[i]);
            m_proto[i].item_number = i;
            m_proto[i].in_room = NOWHERE;
            m_proto[i].obj_flags.type_flag = ITEM_OTHER;
            m_proto[i].name = m_text[i];
            m_proto[i].short_description = m_text[i];
            snprintf(m_text[i], sizeof(m_text[i]), "text %d", vnums[i]);
        }
        m_proto[1].obj_flags.skin_base = kBase;
        obj_index = m_index;
        obj_proto = m_proto;
        top_of_objt = 2;
        apply_object_skins();
    }
    void TearDown() override
    {
        for (int slot = 0; slot < MAX_WEAR; ++slot)
            if (m_ch.equipment[slot])
                extract_obj(m_ch.equipment[slot]);
        obj_index = m_saved_index;
        obj_proto = m_saved_proto;
        top_of_objt = m_saved_top;
        WornObject::TearDown();
    }
    obj_data* wear_new(int vnum, int slot)
    {
        obj_data* o = read_object(real_object(vnum), REAL);
        equip_char(&m_ch, o, slot);
        return o;
    }

    index_data m_index[3] {};
    obj_data m_proto[3] {};
    char m_text[3][16] {};
    index_data* m_saved_index;
    obj_data* m_saved_proto;
    int m_saved_top;
};

TEST_F(ScriptRestyle, RestylesInPlace)
{
    obj_data* old_obj = wear_new(kBase, WEAR_BODY);
    info_script info = make_info();
    info.ob[0] = old_obj;
    info.ob[1] = old_obj;
    Script s;
    s.add(SCRIPT_RESTYLE_OBJ, SCRIPT_PARAM_OB1, kSkin);
    s.run(info);

    obj_data* now = m_ch.equipment[WEAR_BODY];
    ASSERT_NE(nullptr, now);
    EXPECT_EQ(old_obj, now) << "the same object, so a trigger's caller can keep using it";
    EXPECT_EQ(real_object(kSkin), now->item_number);
    EXPECT_EQ(now, info.ob[0]);
    EXPECT_EQ(now, info.ob[1]);
    EXPECT_EQ(&m_ch, now->carried_by);
    EXPECT_TRUE(IS_SET(PLR_FLAGS(&m_ch), PLR_CRASH) || IS_NPC(&m_ch));
}

TEST_F(ScriptRestyle, TargetFromInt1)
{
    wear_new(kBase, WEAR_BODY);
    info_script info = make_info();
    info.ob[0] = m_ch.equipment[WEAR_BODY];
    info.ints[0] = kSkin;
    Script s;
    s.add(SCRIPT_RESTYLE_OBJ, SCRIPT_PARAM_OB1, SCRIPT_PARAM_INT1);
    s.run(info);

    ASSERT_NE(nullptr, m_ch.equipment[WEAR_BODY]);
    EXPECT_EQ(real_object(kSkin), m_ch.equipment[WEAR_BODY]->item_number);
    EXPECT_EQ(m_ch.equipment[WEAR_BODY], info.ob[0]);
}

/* obN.vnum is read when the line runs too: ob2.vnum gives ob1 ob2's look. */
TEST_F(ScriptRestyle, TargetFromOb2Vnum)
{
    wear_new(kBase, WEAR_BODY);
    obj_data* look = read_object(real_object(kSkin), REAL);
    info_script info = make_info();
    info.ob[0] = m_ch.equipment[WEAR_BODY];
    info.ob[1] = look;
    Script s;
    s.add(SCRIPT_RESTYLE_OBJ, SCRIPT_PARAM_OB1, SCRIPT_PARAM_OB2_VNUM);
    s.run(info);

    ASSERT_NE(nullptr, m_ch.equipment[WEAR_BODY]);
    EXPECT_EQ(real_object(kSkin), m_ch.equipment[WEAR_BODY]->item_number);
    extract_obj(look);
}

/* Only int1-3 and obN.vnum are read as the target. Any other variable (ob2, a missing ".vnum";
 * ch1.level) is refused: the line does nothing (the editor refuses it too). */
TEST_F(ScriptRestyle, ObjectVariableIsNotATarget)
{
    EXPECT_TRUE(is_restyle_target_param(SCRIPT_PARAM_INT1));
    EXPECT_TRUE(is_restyle_target_param(SCRIPT_PARAM_INT3));
    EXPECT_TRUE(is_restyle_target_param(SCRIPT_PARAM_OB2_VNUM));
    EXPECT_FALSE(is_restyle_target_param(SCRIPT_PARAM_CH1_LEVEL));
    EXPECT_FALSE(is_restyle_target_param(SCRIPT_PARAM_OB2));
    EXPECT_FALSE(is_restyle_target_param(SCRIPT_PARAM_CH1));
    EXPECT_FALSE(is_restyle_target_param(SCRIPT_PARAM_STR1));
    EXPECT_FALSE(is_restyle_target_param(kSkin));

    wear_new(kBase, WEAR_BODY);
    obj_data* look = read_object(real_object(kSkin), REAL);
    info_script info = make_info();
    info.ob[0] = m_ch.equipment[WEAR_BODY];
    info.ob[1] = look;
    Script s;
    s.add(SCRIPT_RESTYLE_OBJ, SCRIPT_PARAM_OB1, SCRIPT_PARAM_OB2);
    s.run(info);

    EXPECT_EQ(real_object(kBase), m_ch.equipment[WEAR_BODY]->item_number);
    extract_obj(look);
}

/* A number variable other than int1-3 and obN.vnum is refused even when its value is a vnum of
 * the family: ch1.exp holding the skin's vnum does nothing. */
TEST_F(ScriptRestyle, OtherNumberVariableIsNotATarget)
{
    wear_new(kBase, WEAR_BODY);
    info_script info = make_info();
    info.ob[0] = m_ch.equipment[WEAR_BODY];
    info.ch[0] = &m_ch;
    GET_EXP(&m_ch) = kSkin;
    Script s;
    s.add(SCRIPT_RESTYLE_OBJ, SCRIPT_PARAM_OB1, SCRIPT_PARAM_CH1_EXP);
    s.add(SCRIPT_SET_INT_VALUE, 7, SCRIPT_PARAM_INT2);
    s.run(info);

    EXPECT_EQ(real_object(kBase), m_ch.equipment[WEAR_BODY]->item_number);
    EXPECT_EQ(7, info.ints[1]) << "the script carries on";
}

/* The object must be ob1-3: a character variable there does nothing, and the script carries on. */
TEST_F(ScriptRestyle, ObjectMustBeAnObjectVariable)
{
    wear_new(kBase, WEAR_BODY);
    info_script info = make_info();
    info.ob[0] = m_ch.equipment[WEAR_BODY];
    info.ch[0] = &m_ch;
    Script s;
    s.add(SCRIPT_RESTYLE_OBJ, SCRIPT_PARAM_CH1, kSkin);
    s.add(SCRIPT_SET_INT_VALUE, 7, SCRIPT_PARAM_INT2);
    s.run(info);

    EXPECT_EQ(real_object(kBase), m_ch.equipment[WEAR_BODY]->item_number);
    EXPECT_EQ(7, info.ints[1]);
}

/* A copy inside a container a player carries is restyled where it is, and the player is marked
 * for the save (the walk up through in_obj to whoever carries the outermost container). */
TEST_F(ScriptRestyle, InAContainerMarksTheCarryingPlayer)
{
    REMOVE_BIT(MOB_FLAGS(&m_ch), MOB_ISNPC); /* a player for this test */
    obj_to_char(&m_obj, &m_ch); /* the bag */
    obj_data* copy = read_object(real_object(kBase), REAL);
    obj_to_obj(copy, &m_obj);
    REMOVE_BIT(PLR_FLAGS(&m_ch), PLR_CRASH); /* obj_to_char set it; only the restyle may now */
    info_script info = make_info();
    info.ob[0] = copy;
    Script s;
    s.add(SCRIPT_RESTYLE_OBJ, SCRIPT_PARAM_OB1, kSkin);
    s.run(info);

    EXPECT_EQ(real_object(kSkin), copy->item_number);
    EXPECT_EQ(&m_obj, copy->in_obj) << "restyled where it is";
    EXPECT_TRUE(IS_SET(PLR_FLAGS(&m_ch), PLR_CRASH));
    extract_obj(copy);
    SET_BIT(MOB_FLAGS(&m_ch), MOB_ISNPC);
}

TEST_F(ScriptRestyle, OutOfFamilyDoesNothingAndContinues)
{
    obj_data* old_obj = wear_new(kBase, WEAR_BODY);
    info_script info = make_info();
    info.ob[0] = old_obj;
    Script s;
    s.add(SCRIPT_RESTYLE_OBJ, SCRIPT_PARAM_OB1, kKey);
    s.add(SCRIPT_SET_INT_VALUE, 7, SCRIPT_PARAM_INT2);
    s.run(info);

    EXPECT_EQ(old_obj, m_ch.equipment[WEAR_BODY]);
    EXPECT_EQ(old_obj, info.ob[0]);
    EXPECT_EQ(real_object(kBase), old_obj->item_number);
    EXPECT_EQ(7, info.ints[1]);
}

TEST_F(ScriptRestyle, NullObjectDoesNothing)
{
    info_script info = make_info();
    Script s;
    s.add(SCRIPT_RESTYLE_OBJ, SCRIPT_PARAM_OB1, kSkin);
    s.add(SCRIPT_SET_INT_VALUE, 7, SCRIPT_PARAM_INT2);
    s.run(info);

    EXPECT_EQ(nullptr, info.ob[0]);
    EXPECT_EQ(7, info.ints[1]);
}
