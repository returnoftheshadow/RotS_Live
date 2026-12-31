/* OBJ_TO_CHAR and OBJ_TO_ROOM (script.cpp): the object ends up in the one place the row names,
 * wherever it was. They once left it on the list of its old place too, which then pointed at freed
 * memory once the object was extracted. */
#include "scripted_room_fixture.h"

#include <array>
#include <string>
#include <vector>

int run_script(struct info_script* info, struct script_data* position);
int trigger_room_event(int trigger_type, room_data* room, char_data* ch);

namespace {

using scripted_room::body_line;
using scripted_room::SCRIPT_VNUM;
using scripted_room::ScriptedRoomFixture;
using scripted_room::SECOND_ROOM;
using scripted_room::SECOND_ROOM_VNUM;

/* Where the ring is before the row runs. */
enum class place {
    nowhere,
    first_room,
    second_room,
    mob_inventory,
    player_inventory,
    mob_finger,
    player_finger,
    bag_of_player,
    bag_on_floor,
};

constexpr std::array<place, 9> EVERY_PLACE = { place::nowhere, place::first_room, place::second_room,
    place::mob_inventory, place::player_inventory, place::mob_finger, place::player_finger,
    place::bag_of_player, place::bag_on_floor };

class ScriptObjectMove : public ScriptedRoomFixture {
protected:
    void SetUp() override
    {
        ScriptedRoomFixture::SetUp();
        link_second_room();
        m_player.tmpabilities.con = 20;
        m_player.abilities.hit = 100;
        m_player.tmpabilities.hit = 100;
        m_mob = make_mob("mob", 0, SECOND_ROOM);
        install_harmless_script(ON_ENTER);
    }

    /* A new ring in <where>, with another object before and after it on the list it is put on. */
    obj_data* ring_in(place where)
    {
        m_bag = nullptr;
        obj_data* const ring = make_object(scripted_room::RING_VNUM, 0);
        const auto put_between = [&](auto put) {
            put(make_object(scripted_room::STONE_VNUM, 0));
            put(ring);
            put(make_object(scripted_room::STONE_VNUM, 0));
        };
        switch (where) {
        case place::nowhere:
            break;
        case place::first_room:
            put_between([](obj_data* object) { obj_to_room(object, 0); });
            break;
        case place::second_room:
            put_between([](obj_data* object) { obj_to_room(object, SECOND_ROOM); });
            break;
        case place::mob_inventory:
            put_between([&](obj_data* object) { obj_to_char(object, m_mob); });
            break;
        case place::player_inventory:
            put_between([&](obj_data* object) { obj_to_char(object, &m_player); });
            break;
        case place::mob_finger:
            equip_char(m_mob, ring, WEAR_FINGER_R);
            break;
        case place::player_finger:
            equip_char(&m_player, ring, WEAR_FINGER_R);
            break;
        case place::bag_of_player:
        case place::bag_on_floor:
            m_bag = make_object(scripted_room::BAG_VNUM, 0);
            if (where == place::bag_of_player) {
                obj_to_char(m_bag, &m_player);
            } else {
                obj_to_room(m_bag, 0);
            }
            put_between([&](obj_data* object) { obj_to_obj(object, m_bag); });
            break;
        }
        return ring;
    }

    static int times_on_list(const obj_data* first, const obj_data* object)
    {
        int times = 0;
        int steps = 0;
        for (const obj_data* listed = first; listed && steps < 100; listed = listed->next_content, ++steps) {
            times += listed == object ? 1 : 0;
        }
        EXPECT_LT(steps, 100) << "the list runs in a circle";
        return times;
    }

    /* On how many lists and fingers the object is, over the whole test world. */
    int places_of(const obj_data* object) const
    {
        int places = times_on_list(world[0].contents, object) + times_on_list(world[SECOND_ROOM].contents, object);
        for (const char_data* const person : { static_cast<const char_data*>(&m_player), static_cast<const char_data*>(m_mob) }) {
            places += times_on_list(person->carrying, object);
            for (const obj_data* const worn : person->equipment) {
                places += worn == object ? 1 : 0;
            }
        }
        if (m_bag) {
            places += times_on_list(m_bag->contains, object);
        }
        return places;
    }

    /* The weight and number of what someone carries and wears, added up afresh. */
    static void expect_carried_totals_right(const char_data& person, const std::string& context)
    {
        int weight = 0;
        int number = 0;
        for (const obj_data* object = person.carrying; object && number < 100; object = object->next_content) {
            weight += GET_OBJ_WEIGHT(object);
            ++number;
        }
        for (const obj_data* const worn : person.equipment) {
            weight += worn ? GET_OBJ_WEIGHT(worn) : 0;
        }
        EXPECT_EQ(weight, IS_CARRYING_W(&person)) << context;
        EXPECT_EQ(number, IS_CARRYING_N(&person)) << context;
    }

    /* Runs one row with ob1 the object, ch1 the player and ch2 the mob. */
    void run(int command_type, obj_data* object, int destination)
    {
        std::array<script_data, 2> rows {};
        rows[0].command_type = command_type;
        rows[0].number = 1;
        rows[0].param[0] = SCRIPT_PARAM_OB1;
        rows[0].param[1] = destination;
        rows[0].next = &rows[1];
        rows[1].command_type = SCRIPT_ABORT;
        rows[1].prev = &rows[0];
        info_script info {};
        info.ob[0] = object;
        info.ch[0] = &m_player;
        info.ch[1] = m_mob;
        run_script(&info, rows.data());
    }

    /* The test's end: every object goes, and no list is left pointing at one. */
    void extract_all()
    {
        while (object_list != nullptr) {
            extract_obj(object_list);
        }
        EXPECT_EQ(nullptr, world[0].contents);
        EXPECT_EQ(nullptr, world[SECOND_ROOM].contents);
        EXPECT_EQ(nullptr, m_player.carrying);
        EXPECT_EQ(nullptr, m_mob->carrying);
        EXPECT_EQ(0, IS_CARRYING_W(&m_player));
        EXPECT_EQ(0, IS_CARRYING_W(m_mob));
    }

    char_data* m_mob = nullptr;
    // The bag the ring is put in, for the two bag places.
    obj_data* m_bag = nullptr;
};

TEST_F(ScriptObjectMove, ToACharacterFromAnywhereLeavesTheObjectThereOnly)
{
    for (const place where : EVERY_PLACE) {
        for (const int destination : { SCRIPT_PARAM_CH1, SCRIPT_PARAM_CH2 }) {
            const std::string context = "from place " + std::to_string(static_cast<int>(where)) + " to " + std::to_string(destination);
            char_data* const receiver = destination == SCRIPT_PARAM_CH1 ? &m_player : m_mob;
            obj_data* const ring = ring_in(where);
            run(SCRIPT_OBJ_TO_CHAR, ring, destination);
            EXPECT_EQ(1, times_on_list(receiver->carrying, ring)) << context;
            EXPECT_EQ(1, places_of(ring)) << context;
            EXPECT_EQ(receiver, ring->carried_by) << context;
            EXPECT_EQ(NOWHERE, ring->in_room) << context;
            EXPECT_EQ(nullptr, ring->in_obj) << context;
            expect_carried_totals_right(m_player, context);
            expect_carried_totals_right(*m_mob, context);
            extract_all();
        }
    }
}

TEST_F(ScriptObjectMove, ToARoomFromAnywhereLeavesTheObjectThereOnly)
{
    for (const place where : EVERY_PLACE) {
        for (const int destination : { static_cast<int>(scripted_room::ROOM_VNUM), static_cast<int>(SECOND_ROOM_VNUM) }) {
            const std::string context = "from place " + std::to_string(static_cast<int>(where)) + " to " + std::to_string(destination);
            const int room = destination == SECOND_ROOM_VNUM ? SECOND_ROOM : 0;
            obj_data* const ring = ring_in(where);
            run(SCRIPT_OBJ_TO_ROOM, ring, destination);
            EXPECT_EQ(1, times_on_list(world[room].contents, ring)) << context;
            EXPECT_EQ(1, places_of(ring)) << context;
            EXPECT_EQ(room, ring->in_room) << context;
            EXPECT_EQ(nullptr, ring->carried_by) << context;
            EXPECT_EQ(nullptr, ring->in_obj) << context;
            expect_carried_totals_right(m_player, context);
            expect_carried_totals_right(*m_mob, context);
            extract_all();
        }
    }
}

/* A light on the floor goes out when it is moved, as with OBJ_FROM_ROOM, but not when it stays. */
TEST_F(ScriptObjectMove, ALightThatIsAlreadyInTheRoomStaysLit)
{
    obj_data* const light = make_object(scripted_room::STONE_VNUM, 0);
    light->obj_flags.type_flag = ITEM_LIGHT;
    light->obj_flags.value[2] = 10;
    light->obj_flags.value[3] = 1;
    obj_to_room(light, 0);
    const int lit = world[0].light;
    run(SCRIPT_OBJ_TO_ROOM, light, scripted_room::ROOM_VNUM);
    EXPECT_EQ(lit, world[0].light);
    EXPECT_EQ(1, light->obj_flags.value[3]);

    run(SCRIPT_OBJ_TO_ROOM, light, SECOND_ROOM_VNUM);
    EXPECT_EQ(lit - 1, world[0].light);
    extract_all();
}

/* Both players must be saved, or a crash could give the item back to the one who lost it. */
TEST_F(ScriptObjectMove, AnItemTakenOutOfAPlayersBagMarksThePlayerForSaving)
{
    for (const place where : { place::player_inventory, place::player_finger, place::bag_of_player }) {
        obj_data* const ring = ring_in(where);
        REMOVE_BIT(PLR_FLAGS(&m_player), PLR_CRASH);
        run(SCRIPT_OBJ_TO_ROOM, ring, SECOND_ROOM_VNUM);
        EXPECT_TRUE(IS_SET(PLR_FLAGS(&m_player), PLR_CRASH)) << "place " << static_cast<int>(where);
        extract_all();
    }
}

/* ---- Objects that move themselves when someone enters their room ---- */

/* An object put back in a room goes to the top of its list. Two that did so took turns for ever. */
TEST_F(ScriptObjectMove, ObjectsThatPutThemselvesBackEachRunOnceWhenSomeoneEnters)
{
    const body_line message = { SCRIPT_SEND_TO_CHAR, scripted_room::SCRIPT_RAN_MESSAGE, { SCRIPT_PARAM_CH1 } };
    const body_line take_out = { SCRIPT_OBJ_FROM_ROOM, nullptr, { SCRIPT_PARAM_OB1, scripted_room::ROOM_VNUM } };
    const body_line to_other_room = { SCRIPT_OBJ_TO_ROOM, nullptr, { SCRIPT_PARAM_OB1, SECOND_ROOM_VNUM } };
    const body_line put_back = { SCRIPT_OBJ_TO_ROOM, nullptr, { SCRIPT_PARAM_OB1, scripted_room::ROOM_VNUM } };
    int expected_runs = 0;
    for (const std::vector<body_line>& body : { std::vector<body_line> { message, take_out, put_back },
             std::vector<body_line> { message, to_other_room, put_back } }) {
        install_script(ON_ENTER, body);
        for (int count = 0; count < 3; ++count) {
            obj_to_room(make_scripted(scripted_room::STONE_VNUM), 0);
        }

        EXPECT_EQ(1, trigger_room_event(ON_ENTER, &world[0], &m_player));

        expected_runs += 3;
        EXPECT_EQ(expected_runs, count_in_output(scripted_room::SCRIPT_RAN_MESSAGE)) << output();
        EXPECT_EQ(3, count_contents(world[0].contents));
        extract_all();
    }
}

/* The rest of the room's objects run, and not those where the object went. */
TEST_F(ScriptObjectMove, TheRoomsOtherObjectsRunAfterOneThatLeft)
{
    for (const body_line& leave : { body_line { SCRIPT_OBJ_TO_ROOM, nullptr, { SCRIPT_PARAM_OB1, SECOND_ROOM_VNUM } },
             body_line { SCRIPT_OBJ_TO_CHAR, nullptr, { SCRIPT_PARAM_OB1, SCRIPT_PARAM_CH1 } } }) {
        m_descriptor.output[0] = '\0';
        m_descriptor.bufptr = 0;
        m_descriptor.bufspace = SMALL_BUFSIZE - 1;
        install_scripts({ { SCRIPT_VNUM, { { ON_ENTER, { leave } } } },
            { scripted_room::OTHER_SCRIPT_VNUM,
                { { ON_ENTER, { { SCRIPT_SEND_TO_CHAR, "The bystander ran.", { SCRIPT_PARAM_CH1 } } } } } },
            { scripted_room::THIRD_SCRIPT_VNUM,
                { { ON_ENTER, { { SCRIPT_SEND_TO_CHAR, "The wrong place ran.", { SCRIPT_PARAM_CH1 } } } } } } });
        obj_to_room(make_object(scripted_room::STONE_VNUM, scripted_room::THIRD_SCRIPT_VNUM), SECOND_ROOM);
        obj_to_char(make_object(scripted_room::STONE_VNUM, scripted_room::THIRD_SCRIPT_VNUM), &m_player);
        obj_to_room(make_object(scripted_room::STONE_VNUM, scripted_room::OTHER_SCRIPT_VNUM), 0);
        obj_to_room(make_scripted(scripted_room::RING_VNUM), 0);

        trigger_room_event(ON_ENTER, &world[0], &m_player);

        EXPECT_EQ(1, count_in_output("The bystander ran.")) << output();
        EXPECT_EQ(0, count_in_output("The wrong place ran.")) << output();
        extract_all();
    }
}

} // namespace
