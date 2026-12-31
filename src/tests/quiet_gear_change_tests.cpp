// Putting gear on and taking it off. A quiet gear change (gear_change::quiet) casts no harmful
// item spell and deals no poison blow, while a spell that gives a lasting affect for as
// long as the item is worn still gives it and takes it away. Taking gear off a player who is
// killed is not quiet, and the player still dies only once.
//
// A login puts gear on quietly and then casts the rest, once the player and its followers all
// stand in the room: every item spell, and the blow of an item's poison, as putting the gear on
// casts them.
#include "scripted_room_fixture.h"
#include "saved_files.h"
#include "scoped_empty_player_table.h"

#include "../account_management.h"
#include "../big_brother.h"
#include "../damage_meters.h"
#include "../db.h"
#include "../handler.h"
#include "../limits.h"
#include "../objects_json.h"
#include "../skill_timer.h"
#include "../spells.h"
#include "rots/storage_keys/player_paths.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

ACMD(do_wear);
ACMD(do_remove);
ACMD(do_quit);
ACMD(do_purge);
ACMD(do_ride);
SPECIAL(receptionist);
bool Crash_rentsave(struct char_data* character, int cost);
void raw_kill(char_data* dead_man, const char_data* killer, int attack_type);
bool is_corpse(const obj_data* container);

extern int top_of_p_table;
extern int r_mortal_start_room[];
extern int r_mortal_idle_room[];
extern int r_retirement_home_room;
extern struct index_data* mob_index;
extern struct char_data* mob_proto;
extern int top_of_mobt;

using namespace scripted_room;

namespace {

/* The poison bit, as the APPLY_BITVECTOR modifier that gives it (the bit's position). */
constexpr int POISON_BIT_POSITION = 11;
/* The mana regeneration a test ring gives as a stat affect. */
constexpr int RING_MANA_REGENERATION = 7;
/* The vnum a test mob (one with no prototype) is saved under as a follower. */
constexpr int TEST_MOB_VNUM = 9900;
// The vnums of the two mob prototypes: the one a login makes followers from, and the one it makes
// their mounts from.
constexpr int FOLLOWER_VNUM = 9901;
constexpr int MOUNT_VNUM = 9902;
// Their indexes in the prototype table: read_mobile gives a mob its prototype's index as nr.
constexpr int FOLLOWER_PROTOTYPE = 0;
constexpr int MOUNT_PROTOTYPE = 1;
constexpr int MOB_PROTOTYPE_COUNT = 2;
// A constitution low enough that its owner dies at 0 hit points, as a player with none does
// (update_pos: dead at hit points <= -constitution / 2).
constexpr int FRAIL_CONSTITUTION = 1;
// A follower prototype's level, and its abilities other than constitution: an ordinary mob's.
constexpr int FOLLOWER_LEVEL = 10;
constexpr int FOLLOWER_ABILITY = 18;
// The profession points, all of them warrior's, and the mini level (MINI_LEVELS_PER_LEVEL a
// level) of a warrior grown to the most their level allows (advance_mini_level).
constexpr int WARRIOR_PROFESSION_POINTS = 100;
constexpr int MINI_LEVELS_PER_LEVEL = 100;
// What die() takes from a player for a death: a tenth (DEATH_LOSS_SHARE) of the experience above
// DEATH_LOSS_FLOOR, divided by the level plus DEATH_LOSS_LEVEL_OFFSET.
constexpr int DEATH_LOSS_FLOOR = 3000;
constexpr int DEATH_LOSS_LEVEL_OFFSET = 2;
constexpr int DEATH_LOSS_SHARE = 10;
// The level of the player with no connection a login frees: a mortal's.
constexpr int UNCONNECTED_PLAYER_LEVEL = 10;
// A vnum for room 0 that is also another room's index (SECOND_ROOM's): the room a login that took
// the vnum for a room would strike.
constexpr int LOGIN_ROOM_VNUM = SECOND_ROOM;
// The idle timer, in minutes, from which the next idle check pulls a player into the void and
// removes them from the game at once.
constexpr int IDLE_MINUTES_BEFORE_REMOVAL = 28;
// The idle timer from which the next idle check only pulls the player into the void.
constexpr int IDLE_MINUTES_BEFORE_VOID = 8;
// The idle player's level, a mortal's: check_idling removes nobody of LEVEL_GOD or above who is
// connected, and the idler is a mortal with no connection.
constexpr int IDLER_LEVEL = 10;
// What the room sees when a blow kills (die).
constexpr const char* DEATH_MESSAGE = "is dead!  R.I.P.";
// The damage an item's poison deals its wearer as the item goes on (equip_char).
constexpr int POISON_BLOW_DAMAGE = 5;
// Enough long aliases, saved between a player's objects and their followers, that the followers
// lie past what the C library has read ahead of the aliases: a rewrite of the object file while
// it is being read would lose them.
constexpr int ALIASES_PAST_THE_READ_BUFFER = 24;
constexpr std::size_t ALIAS_COMMAND_LENGTH = 250;
/* Few enough hit points that an item's poison (5) or chill ray (10 or more) kills. */
constexpr int LOW_HIT_POINTS = 1;
/* The hit points the player starts with, plenty to survive anything the tests set off. */
constexpr int PLAYER_HIT_POINTS = 500;
/* The player's permanent strength and dexterity, as the fixture's current ones: calc_load_room
 * takes a player with either below 1 for a damaged one. */
constexpr int PLAYER_STRENGTH_AND_DEXTERITY = 18;
/* The player's movement points, inside the 1 to 1000 calc_load_room takes for an undamaged one. */
constexpr int PLAYER_MOVES = 50;
/* What every test object weighs, as the fixture's prototypes do. */
constexpr int TEST_OBJECT_WEIGHT = 1;
/* An object timer that never runs out, as read_object leaves one. */
constexpr int NO_TIMER = -1;
/* The largest object file the tests read back. */
constexpr std::uintmax_t OBJECT_FILE_SIZE_LIMIT = 1 << 20;
// What a player saved by the rent record tests carries, and pays an hour.
constexpr int SAVED_GOLD = 1234;
constexpr int HOURLY_RENT = 75;

// fill_unused_stack() covers the frames of a save and everything it calls before writing.
constexpr int STACK_FILL_SIZE = 64 * 1024;
constexpr char STACK_FILL_BYTE = 0x5A;

/* The subfolders of plrobjs that Crash_get_filename files a character's objects under. */
constexpr const char* OBJECT_FILE_FOLDERS[] = { "plrobjs/A-E", "plrobjs/F-J", "plrobjs/K-O",
    "plrobjs/P-T", "plrobjs/U-Z", "plrobjs/ZZZ" };

// Whether a follower record rides in on a mount (make_follower_record).
enum class follower_mount {
    none,
    ridden,
};

/* Runs the test in a fresh, empty temporary folder holding the object file folders, so whatever
 * a rent, a login or a death reads and writes lands there and goes with it. */
class ScopedObjectFileFolder {
public:
    ScopedObjectFileFolder()
    {
        std::error_code error;
        m_original = std::filesystem::current_path(error);
        if (error) {
            ADD_FAILURE() << "no current folder: " << error.message();
            return;
        }
        const std::filesystem::path temporary_root = std::filesystem::temp_directory_path(error);
        if (error) {
            ADD_FAILURE() << "no temporary folder: " << error.message();
            return;
        }
        const ::testing::TestInfo* test = ::testing::UnitTest::GetInstance()->current_test_info();
        m_folder = temporary_root / (std::string("rots_quiet_gear_") + test->name());
        std::filesystem::remove_all(m_folder, error);
        for (const char* subfolder : OBJECT_FILE_FOLDERS) {
            std::filesystem::create_directories(m_folder / subfolder, error);
            if (error) {
                ADD_FAILURE() << "cannot make " << (m_folder / subfolder) << ": " << error.message();
                return;
            }
        }
        std::filesystem::current_path(m_folder, error);
        if (error) {
            ADD_FAILURE() << "cannot enter " << m_folder << ": " << error.message();
        }
    }

    ~ScopedObjectFileFolder()
    {
        std::error_code error;
        if (!m_original.empty()) {
            std::filesystem::current_path(m_original, error);
        }
        if (!m_folder.empty()) {
            std::filesystem::remove_all(m_folder, error);
        }
    }

    ScopedObjectFileFolder(const ScopedObjectFileFolder&) = delete;
    ScopedObjectFileFolder& operator=(const ScopedObjectFileFolder&) = delete;

private:
    // The working folder before the test, entered again when it ends.
    std::filesystem::path m_original;
    // The temporary folder the test runs in, removed when it ends.
    std::filesystem::path m_folder;
};

// Leaves a byte no save writes on the part of the stack the next call uses, so a saved field that
// is never set shows it.
void fill_unused_stack()
{
    volatile char filler[STACK_FILL_SIZE];
    for (volatile char& byte : filler) {
        byte = STACK_FILL_BYTE;
    }
}

// Called through this so the compiler cannot merge the filled frame into the test's own.
void (*volatile call_fill_unused_stack)() = fill_unused_stack;

// Checks the fields of a saved rent record that no save sets.
void expect_unset_rent_fields_are_zero(const rent_info& rent)
{
    EXPECT_EQ(0, rent.nitems);
    EXPECT_EQ(0, rent.spare0);
    EXPECT_EQ(0, rent.spare1);
    EXPECT_EQ(0, rent.spare2);
    EXPECT_EQ(0, rent.spare3);
    EXPECT_EQ(0, rent.spare4);
    EXPECT_EQ(0, rent.spare5);
    EXPECT_EQ(0, rent.spare6);
    EXPECT_EQ(0, rent.spare7);
}

// Whether <wearer> wears nothing at all.
bool wears_nothing(const char_data* wearer)
{
    for (int slot = 0; slot < MAX_WEAR; ++slot) {
        if (wearer->equipment[slot]) {
            return false;
        }
    }
    return true;
}

// How many records in <saved.objects> have prototype vnum <virtual_number>.
int count_saved_objects_of(const objects_json::ObjectSaveData& saved, int virtual_number)
{
    int count = 0;
    for (const objects_json::ObjectRecord& record : saved.objects) {
        if (record.item_number == virtual_number) {
            ++count;
        }
    }
    return count;
}

// First record in <saved.objects> with prototype vnum <virtual_number>, or null if absent.
const objects_json::ObjectRecord* find_saved_object_of(
    const objects_json::ObjectSaveData& saved, int virtual_number)
{
    for (const objects_json::ObjectRecord& record : saved.objects) {
        if (record.item_number == virtual_number) {
            return &record;
        }
    }
    return nullptr;
}

// Counts records across all <saved.followers> that have prototype vnum <virtual_number>.
int count_saved_follower_objects_of(const objects_json::ObjectSaveData& saved, int virtual_number)
{
    int count = 0;
    for (const objects_json::FollowerData& follower : saved.followers) {
        for (const objects_json::ObjectRecord& record : follower.objects) {
            if (record.item_number == virtual_number) {
                ++count;
            }
        }
    }
    return count;
}

// Whether a saved object file must include the follower section.
enum class follower_section {
    required,
    optional,
};

// Reads the object file for <character_name> into <out_data>. Fails if the follower section is
// missing when <followers> is required (RENT_RENTED saves always write it; RENT_TIMEDOUT idle
// saves omit it).
bool read_object_file_for(const char* character_name, objects_json::ObjectSaveData& out_data,
    follower_section followers)
{
    char path[MAX_INPUT_LENGTH];
    if (!Crash_get_filename(character_name, path)) {
        ADD_FAILURE() << "no object file name for " << character_name;
        return false;
    }
    std::error_code error;
    const std::uintmax_t size = std::filesystem::file_size(path, error);
    if (error) {
        ADD_FAILURE() << "no object file at " << path << ": " << error.message();
        return false;
    }

    if (size > OBJECT_FILE_SIZE_LIMIT) {
        ADD_FAILURE() << path << " is " << size << " bytes, more than an object file holds";
        return false;
    }
    std::ifstream file(path, std::ios::binary);
    const std::string bytes(
        (std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    std::string error_message;
    bool accepted_missing_follower_section = false;
    if (!objects_json::legacy_object_save_data_from_binary(
            bytes, &out_data, &accepted_missing_follower_section, &error_message)) {
        ADD_FAILURE() << path << " does not parse: " << error_message;
        return false;
    }

    if (followers == follower_section::required && accepted_missing_follower_section) {
        ADD_FAILURE() << path << " is missing its follower section";
        return false;
    }
    return true;
}

// Makes a worn container prototype from BAG_VNUM so equip_char can wear it on WEAR_BACK.
obj_data* make_worn_bag(obj_data& bag_prototype, int weight)
{
    bag_prototype.obj_flags.wear_flags |= ITEM_WEAR_BACK;
    bag_prototype.obj_flags.weight = weight;
    return read_object(BAG_VNUM, VIRT);
}

class QuietGearChangeTest : public ScriptedRoomFixture {
protected:
    void SetUp() override
    {
        ScriptedRoomFixture::SetUp();
        /* Made at boot; damage and a death report to them. Making them again keeps the ones
         * there are. */
        game_rules::big_brother::create(weather_info, &world);
        game_timer::skill_timer::create(weather_info, &world);
        /* No player table: a save finds nobody to save. */
        m_saved_top_of_p_table = top_of_p_table;
        top_of_p_table = -1;
        /* A player who comes back to life, or logs in, starts in room 0 and looks at it. */
        m_saved_mortal_start_room = r_mortal_start_room[RACE_HUMAN];
        r_mortal_start_room[RACE_HUMAN] = 0;
        // A player idling out is pulled into the void, the second room.
        m_saved_mortal_idle_room = r_mortal_idle_room[RACE_HUMAN];
        r_mortal_idle_room[RACE_HUMAN] = SECOND_ROOM;
        m_saved_room_name = world[0].name;
        m_saved_room_description = world[0].description;
        m_saved_room_flags = world[0].room_flags;
        world[0].name = m_room_name;
        world[0].description = m_room_description;
        // A player who dies may come back to life in the second room, and looks at it then.
        m_saved_second_room_name = world[SECOND_ROOM].name;
        m_saved_second_room_description = world[SECOND_ROOM].description;
        world[SECOND_ROOM].name = m_room_name;
        world[SECOND_ROOM].description = m_room_description;
        /* No crack opens under an earthquake indoors (it would add a room). */
        world[0].room_flags = INDOORS;
        /* A test mob has no prototype (nr -1), and a follower is saved under its mob's vnum from
         * mob_index[nr]: index -1 is given an entry. */
        m_saved_mob_index = mob_index;
        m_mob_index[0].virt = TEST_MOB_VNUM;
        mob_index = &m_mob_index[1];
        // Then the prototypes read_mobile copies, in vnum order for real_mobile's search.
        m_saved_mob_proto = mob_proto;
        m_saved_top_of_mobt = top_of_mobt;
        m_mob_index[1 + FOLLOWER_PROTOTYPE].virt = FOLLOWER_VNUM;
        m_mob_index[1 + MOUNT_PROTOTYPE].virt = MOUNT_VNUM;
        make_mob_prototype(FOLLOWER_PROTOTYPE, m_follower_keywords);
        make_mob_prototype(MOUNT_PROTOTYPE, m_mount_keywords);
        mob_proto = m_mob_prototypes;
        top_of_mobt = MOB_PROTOTYPE_COUNT - 1;
        /* Enough of a character for a login not to take it for a damaged one (calc_load_room). */
        m_player.abilities.str = PLAYER_STRENGTH_AND_DEXTERITY;
        m_player.abilities.dex = PLAYER_STRENGTH_AND_DEXTERITY;
        m_player.tmpabilities.move = PLAYER_MOVES;
        m_player.abilities.hit = PLAYER_HIT_POINTS;
        m_player.tmpabilities.hit = PLAYER_HIT_POINTS;
    }

    void TearDown() override
    {
        take_player_off_the_character_list();
        release_player_aliases();
        // The fixture never frees the player, whose address big brother may hold by now.
        game_rules::big_brother::instance().on_character_freed(&m_player);
        world[0].name = m_saved_room_name;
        world[0].description = m_saved_room_description;
        world[0].room_flags = m_saved_room_flags;
        world[SECOND_ROOM].name = m_saved_second_room_name;
        world[SECOND_ROOM].description = m_saved_second_room_description;
        ScriptedRoomFixture::TearDown();
        top_of_p_table = m_saved_top_of_p_table;
        mob_index = m_saved_mob_index;
        mob_proto = m_saved_mob_proto;
        top_of_mobt = m_saved_top_of_mobt;
        for (char_data& prototype : m_mob_prototypes) {
            release_cleared_character(&prototype);
        }
        r_mortal_start_room[RACE_HUMAN] = m_saved_mortal_start_room;
        r_mortal_idle_room[RACE_HUMAN] = m_saved_mortal_idle_room;
    }

    // Releases the aliases a login gave the player, as do_alias removes one: the fixture never
    // frees the player.
    void release_player_aliases()
    {
        alias_list* alias = GET_ALIAS(&m_player);
        while (alias != nullptr) {
            alias_list* next_alias = alias->next;
            RELEASE(alias->command);
            RELEASE(alias);
            alias = next_alias;
        }
        GET_ALIAS(&m_player) = nullptr;
    }

    /* Puts the player on the character list, as one in the game is. */
    void put_player_on_the_character_list()
    {
        m_player.next = character_list;
        character_list = &m_player;
    }

    /* Takes the player off the character list, if it is there: the fixture never frees it. */
    void take_player_off_the_character_list()
    {
        for (char_data** link = &character_list; *link; link = &(*link)->next) {
            if (*link == &m_player) {
                *link = m_player.next;
                return;
            }
        }
    }

    /* Gives <item> the spell <spell_number> as its first affect, cast at its wearer's level. */
    static void give_spell(obj_data* item, int spell_number)
    {
        item->affected[0].location = APPLY_SPELL;
        item->affected[0].modifier = spell_number;
    }

    /* A ring that poisons whoever wears it, as the poison flag it gives. */
    obj_data* make_poisonous_ring()
    {
        obj_data* ring = make_object(RING_VNUM, 0);
        ring->affected[0].location = APPLY_BITVECTOR;
        ring->affected[0].modifier = POISON_BIT_POSITION;
        return ring;
    }

    // A player with no connection standing in room 0 beside the fixture's player, idle long enough
    // that the next idle check removes them from the game and frees them. The void is the second
    // room, and room 0 has no exit.
    char_data* make_idle_player()
    {
        link_second_room();
        // No exit: an earthquake opens no way down, and nobody leaves.
        for (int direction = 0; direction < NUM_OF_DIRS; ++direction) {
            world[0].dir_option[direction] = nullptr;
        }

        // The game frees the idler as it removes them.
        char_data* idler = owned_character(MOB_VOID).release();
        idler->player.name = str_dup("Idler");
        idler->player.race = RACE_HUMAN;
        idler->player.level = IDLER_LEVEL;
        idler->abilities.str = PLAYER_STRENGTH_AND_DEXTERITY;
        idler->abilities.dex = PLAYER_STRENGTH_AND_DEXTERITY;
        idler->tmpabilities.str = PLAYER_STRENGTH_AND_DEXTERITY;
        idler->tmpabilities.dex = PLAYER_STRENGTH_AND_DEXTERITY;
        idler->abilities.hit = PLAYER_HIT_POINTS;
        idler->tmpabilities.hit = PLAYER_HIT_POINTS;
        idler->specials.position = POSITION_STANDING;
        idler->in_room = NOWHERE;
        register_pc_char(idler);
        // extract_char takes a player off the character list, and aborts if they are not on it.
        idler->next = character_list;
        character_list = idler;
        char_to_room(idler, 0);
        idler->specials.timer = IDLE_MINUTES_BEFORE_REMOVAL;
        return idler;
    }

    /* Puts on <wearer> a ring that casts <spell_number> as it comes off. It takes its spell only
     * once it is on, so putting it on casts nothing. */
    obj_data* put_on_ring_casting(char_data* wearer, int spell_number)
    {
        obj_data* ring = make_object(RING_VNUM, 0);
        equip_char(wearer, ring, WEAR_FINGER_R);
        EXPECT_EQ(ring, wearer->equipment[WEAR_FINGER_R]);
        give_spell(ring, spell_number);
        return ring;
    }

    // No exit: an earthquake opens no way down, and nobody leaves room 0.
    void close_room_zero_exits()
    {
        for (int direction = 0; direction < NUM_OF_DIRS; ++direction) {
            world[0].dir_option[direction] = nullptr;
        }
    }

    // Makes prototype <index> a mob called <keywords> with MOB_HIT_POINTS hit points, which
    // read_mobile copies exactly. free_char leaves a prototype's text and profession block alone,
    // and TearDown releases the block.
    void make_mob_prototype(int index, char* keywords)
    {
        char_data& prototype = m_mob_prototypes[index];
        clear_char(&prototype, MOB_ISNPC);
        SET_BIT(MOB_FLAGS(&prototype), MOB_ISNPC);
        prototype.nr = index;
        prototype.player.name = keywords;
        prototype.player.short_descr = keywords;
        prototype.player.race = RACE_HUMAN;
        prototype.player.level = FOLLOWER_LEVEL;
        prototype.abilities.str = FOLLOWER_ABILITY;
        prototype.abilities.dex = FOLLOWER_ABILITY;
        prototype.abilities.intel = FOLLOWER_ABILITY;
        prototype.abilities.wil = FOLLOWER_ABILITY;
        prototype.abilities.lea = FOLLOWER_ABILITY;
        prototype.abilities.con = FRAIL_CONSTITUTION;
        prototype.abilities.hit = MOB_HIT_POINTS;
        prototype.tmpabilities.hit = MOB_HIT_POINTS;
        prototype.specials.position = POSITION_STANDING;
        prototype.specials.default_pos = POSITION_STANDING;
    }

    // The hit points every follower a login makes from now on starts with.
    void set_follower_hit_points(int hit_points)
    {
        // read_mobile draws a mob's hit points between these two.
        m_mob_prototypes[FOLLOWER_PROTOTYPE].abilities.hit = hit_points;
        m_mob_prototypes[FOLLOWER_PROTOTYPE].tmpabilities.hit = hit_points;
    }

    // Leaves <doomed> one hit point from death with no saving throw of its own, so any blow of
    // at least 1, the smallest earthquake a test casts among them, kills it.
    static void leave_one_hit_point_from_death(char_data* doomed)
    {
        doomed->tmpabilities.con = FRAIL_CONSTITUTION;
        doomed->tmpabilities.hit = LOW_HIT_POINTS;
        // A saving throw of the victim's own would let apply_spell_damage cut a quake's 1 to 0.
        doomed->specials2.saving_throw = 0;
    }

    // Makes the player's hit points, as the gear's affects work them out at login, many times
    // any one blow a test's earthquake deals: a warrior grown to the most their level allows.
    void make_player_hardy()
    {
        m_player.profs->prof_coof[PROF_WARRIOR] = WARRIOR_PROFESSION_POINTS;
        m_player.specials2.mini_level = LEVEL_MAX * MINI_LEVELS_PER_LEVEL;
    }

    // A follower record for the player's object file: a tamed mob made from the follower
    // prototype, wearing <gear>, and riding in on a mob made from the mount prototype when <mount>
    // is ridden.
    static objects_json::FollowerData make_follower_record(
        std::vector<objects_json::ObjectRecord> gear, follower_mount mount = follower_mount::none)
    {
        objects_json::FollowerData follower;
        follower.fol_vnum = FOLLOWER_VNUM;
        follower.flag_config = FOL_TAMED;
        if (mount == follower_mount::ridden) {
            follower.mount_vnum = MOUNT_VNUM;
        }
        follower.objects = std::move(gear);
        return follower;
    }

    // An object file record for a ring worn on the right hand that casts <spell_number>.
    static objects_json::ObjectRecord make_ring_record_casting(int spell_number)
    {
        objects_json::ObjectRecord ring = make_record(RING_VNUM, WEAR_FINGER_R);
        ring.affects[0].location = APPLY_SPELL;
        ring.affects[0].modifier = spell_number;
        return ring;
    }

    // Writes <rented> as the player's object file and takes the player out of the game, as it is
    // before a login: in no room, coming back to room 0. False, after reporting why, when the
    // file cannot be written.
    bool rent_out_player(const objects_json::ObjectSaveData& rented)
    {
        if (!write_player_object_file(rented)) {
            return false;
        }
        char_from_room(&m_player);
        m_player.specials2.load_room = ROOM_VNUM;
        return true;
    }

    // The mobs made from prototype <prototype> that stand in room <room>, in the order they stand
    // there.
    static std::vector<char_data*> mobs_in_room(int prototype, int room = 0)
    {
        std::vector<char_data*> mobs;
        for (char_data* person = world[room].people; person; person = person->next_in_room) {
            if (IS_NPC(person) && person->nr == prototype) {
                mobs.push_back(person);
            }
        }
        return mobs;
    }

    // The followers a login made that stand in room <room>.
    static std::vector<char_data*> followers_in_room(int room = 0)
    {
        return mobs_in_room(FOLLOWER_PROTOTYPE, room);
    }

    // How many mobs made from the prototypes are in the game, wherever they are.
    static int count_prototype_mobs_in_game()
    {
        int count = 0;
        for (const char_data* character = character_list; character; character = character->next) {
            if (IS_NPC(character) && character->nr >= 0) {
                ++count;
            }
        }
        return count;
    }

    // How many objects made from the prototype with <vnum> are in the game.
    static int count_objects_in_game(int vnum)
    {
        int count = 0;
        for (const obj_data* object = object_list; object; object = object->next) {
            if (object->item_number >= 0 && obj_index[object->item_number].virt == vnum) {
                ++count;
            }
        }
        return count;
    }

    // A player character in room 0 with no connection, as one is while linkless, made on the heap
    // so that the game can free it, as it frees a linkless player who dies. TearDown extracts it
    // if it is still in the game.
    char_data* make_linkless_player(const char* name)
    {
        char_data* player = owned_character().release();
        player->player.name = str_dup(name);
        player->player.race = RACE_HUMAN;
        player->player.level = 10;
        player->abilities.str = PLAYER_STRENGTH_AND_DEXTERITY;
        player->abilities.dex = PLAYER_STRENGTH_AND_DEXTERITY;
        player->tmpabilities.str = PLAYER_STRENGTH_AND_DEXTERITY;
        player->tmpabilities.dex = PLAYER_STRENGTH_AND_DEXTERITY;
        player->abilities.hit = PLAYER_HIT_POINTS;
        player->tmpabilities.hit = PLAYER_HIT_POINTS;
        player->specials.position = POSITION_STANDING;
        player->next = character_list;
        character_list = player;
        register_pc_char(player);
        char_to_room(player, 0);
        return player;
    }

    // Gives <renter> two NPC followers: first in its list one whose ring casts <spell_number> as
    // it comes off, then one with <second_hit_points>. The spell is cast by the first follower
    // as the rent strips it, while the second still follows.
    void give_area_spell_followers(char_data* renter, int spell_number, int second_hit_points,
        char_data*& out_caster, char_data*& out_second)
    {
        out_second = make_mob("second", 0);
        out_second->tmpabilities.hit = second_hit_points;
        add_follower(out_second, renter, FOLLOW_MOVE);
        out_caster = make_mob("caster", 0);
        put_on_ring_casting(out_caster, spell_number);
        add_follower(out_caster, renter, FOLLOW_MOVE);
        EXPECT_EQ(out_caster, renter->followers->follower);
    }

    /* The path of the player's object file, as the game names it. */
    std::filesystem::path player_object_file() const
    {
        char path[MAX_INPUT_LENGTH];
        if (!Crash_get_filename(GET_NAME(&m_player), path)) {
            ADD_FAILURE() << "the player's object file has no name";
            return {};
        }
        return std::filesystem::path(path);
    }

    /* Reads back the player's object file into <out_data>; false, after reporting why, when
     * there is none or it does not parse. */
    bool read_player_object_file(objects_json::ObjectSaveData& out_data) const
    {
        const std::filesystem::path path = player_object_file();
        std::error_code error;
        const std::uintmax_t size = std::filesystem::file_size(path, error);
        if (error) {
            ADD_FAILURE() << "no object file at " << path << ": " << error.message();
            return false;
        }
        if (size > OBJECT_FILE_SIZE_LIMIT) {
            ADD_FAILURE() << path << " is " << size << " bytes, more than an object file holds";
            return false;
        }
        std::ifstream file(path, std::ios::binary);
        const std::string bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        std::string error_message;
        if (!objects_json::object_save_data_from_binary(bytes, &out_data, &error_message)) {
            ADD_FAILURE() << path << " does not parse: " << error_message;
            return false;
        }
        return true;
    }

    // The rent record that starts the player's object file. Reports a failure when there is none.
    rent_info read_player_rent_record() const
    {
        rent_info rent {};
        std::ifstream file(player_object_file(), std::ios::binary);
        file.read(reinterpret_cast<char*>(&rent), sizeof(rent));
        EXPECT_TRUE(file) << "no rent record in " << player_object_file();
        return rent;
    }

    /* Writes <data> as the player's object file; false, after reporting why, when it cannot. */
    bool write_player_object_file(const objects_json::ObjectSaveData& data) const
    {
        std::string bytes;
        std::string error_message;
        if (!objects_json::object_save_data_to_binary(data, &bytes, &error_message)) {
            ADD_FAILURE() << "the object data does not encode: " << error_message;
            return false;
        }
        std::ofstream file(player_object_file(), std::ios::binary);
        file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        file.close();
        if (!file) {
            ADD_FAILURE() << "cannot write " << player_object_file();
            return false;
        }
        return true;
    }

    /* An object file record for the test prototype <virtual_number>, at <wear_position> (MAX_WEAR:
     * carried). */
    static objects_json::ObjectRecord make_record(int virtual_number, int wear_position)
    {
        objects_json::ObjectRecord record;
        record.item_number = virtual_number;
        record.wear_pos = wear_position;
        record.weight = TEST_OBJECT_WEIGHT;
        record.timer = NO_TIMER;
        return record;
    }

    /* The objects lying in room 0 that are corpses. */
    static int count_corpses_in_room()
    {
        int corpses = 0;
        for (const obj_data* content = world[0].contents; content; content = content->next_content) {
            if (is_corpse(content)) {
                ++corpses;
            }
        }
        return corpses;
    }

    /* How many times <character> is on room 0's list of people. Stops counting past the most
     * the list could hold without a loop, so a list that runs in a circle still ends. */
    static int count_in_room(const char_data* character)
    {
        constexpr int MOST_PEOPLE_COUNTED = 16;
        int count = 0;
        int visited = 0;
        for (const char_data* person = world[0].people; person && visited < MOST_PEOPLE_COUNTED;
             person = person->next_in_room) {
            ++visited;
            if (person == character) {
                ++count;
            }
        }
        return count;
    }

    // The player table's last index before the test, put back by TearDown.
    int m_saved_top_of_p_table = 0;
    // A human's start room before the test, put back by TearDown.
    int m_saved_mortal_start_room = 0;
    // A human's idle room before the test, put back by TearDown.
    int m_saved_mortal_idle_room = 0;
    // Room 0's name, description and flags before the test, put back by TearDown.
    char* m_saved_room_name = nullptr;
    char* m_saved_room_description = nullptr;
    long m_saved_room_flags = 0;
    // The second room's name and description before the test, put back by TearDown.
    char* m_saved_second_room_name = nullptr;
    char* m_saved_second_room_description = nullptr;
    // The name and description rooms 0 and SECOND_ROOM have during the test.
    char m_room_name[16] = "A room";
    char m_room_description[16] = "A room.\n\r";
    // The mob index the tests use: its first entry is index -1, a test mob's, and then one for
    // each prototype.
    index_data m_mob_index[1 + MOB_PROTOTYPE_COUNT] { };
    // The mob index SetUp found, put back by TearDown.
    index_data* m_saved_mob_index = nullptr;
    // The mob prototype table and its last index before the test, put back by TearDown.
    char_data* m_saved_mob_proto = nullptr;
    int m_saved_top_of_mobt = 0;
    // The tests' mob prototype table: what a login makes followers and their mounts from
    // (make_mob_prototype).
    char_data m_mob_prototypes[MOB_PROTOTYPE_COUNT] { };
    // The prototypes' keywords and short descriptions.
    char m_follower_keywords[16] = "follower";
    char m_mount_keywords[16] = "mount";
    // Holds the object files the tests read and write.
    ScopedObjectFileFolder m_object_file_folder;
};

} // namespace

// ---- logging in ----

// A player too hurt to survive their ring's chill ray logs in wearing it: the ray kills them once
// they stand in their room, and they come back to life there once, leaving one corpse that holds
// everything they rented with.
TEST_F(QuietGearChangeTest, APlayerTheirGearsSpellKillsAtLoginDiesOnceInTheirRoom)
{
    objects_json::ObjectSaveData rented;
    rented.rent.rentcode = RENT_RENTED;
    objects_json::ObjectRecord chill_ray_ring = make_ring_record_casting(SPELL_CHILL_RAY);
    rented.objects.push_back(std::move(chill_ray_ring));
    objects_json::ObjectRecord stone = make_record(STONE_VNUM, MAX_WEAR);
    rented.objects.push_back(std::move(stone));
    ASSERT_TRUE(rent_out_player(rented));
    m_player.tmpabilities.hit = LOW_HIT_POINTS;

    const bool player_remains = load_character(&m_player);

    EXPECT_TRUE(player_remains);
    EXPECT_EQ(0, m_player.in_room);
    EXPECT_EQ(1, count_in_room(&m_player));
    EXPECT_EQ(1, count_corpses_in_room());
    EXPECT_EQ(nullptr, m_player.equipment[WEAR_FINGER_R]);
    EXPECT_EQ(nullptr, m_player.carrying);
}

// A player logging in wearing a ring of sanctuary is given sanctuary once they stand in their
// room.
TEST_F(QuietGearChangeTest, APlayerLoggingInIsGivenTheirGearsSpell)
{
    objects_json::ObjectSaveData rented;
    rented.rent.rentcode = RENT_RENTED;
    objects_json::ObjectRecord sanctuary_ring = make_ring_record_casting(SPELL_SANCTUARY);
    rented.objects.push_back(std::move(sanctuary_ring));
    ASSERT_TRUE(rent_out_player(rented));

    ASSERT_TRUE(load_character(&m_player));

    EXPECT_NE(nullptr, affected_by_spell(&m_player, SPELL_SANCTUARY));
    EXPECT_TRUE(IS_AFFECTED(&m_player, AFF_SANCTUARY));
    ASSERT_NE(nullptr, m_player.equipment[WEAR_FINGER_R]);
}

// A ring's evasion, a lasting affect the quiet login gives as the ring goes on, is not cast a
// second time once the player stands in their room: it is given, and announced, once.
TEST_F(QuietGearChangeTest, APlayerLoggingInIsGivenTheirGearsWornAffectOnce)
{
    objects_json::ObjectSaveData rented;
    rented.rent.rentcode = RENT_RENTED;
    objects_json::ObjectRecord evasion_ring = make_ring_record_casting(SPELL_ARMOR);
    rented.objects.push_back(std::move(evasion_ring));
    ASSERT_TRUE(rent_out_player(rented));

    ASSERT_TRUE(load_character(&m_player));

    int evasion_affects = 0;
    for (const affected_type* affect = m_player.affected; affect; affect = affect->next) {
        if (affect->type == SPELL_ARMOR) {
            ++evasion_affects;
        }
    }
    EXPECT_EQ(1, evasion_affects);
    EXPECT_EQ(1, count_in_output("You feel someone protecting you."));
}

// A player logging in to the room whose vnum is another room's index shakes the room they stand
// in with their ring's earthquake: the mob beside them is hurt, and the one in the other room is
// not.
TEST_F(QuietGearChangeTest, AHarmfulSpellAtLoginStrikesTheRoomThePlayerLogsInto)
{
    link_second_room();
    close_room_zero_exits();
    world[0].number = LOGIN_ROOM_VNUM;
    char_data* beside = make_mob("beside", 0);
    char_data* elsewhere = make_mob("elsewhere", 0, SECOND_ROOM);
    objects_json::ObjectSaveData rented;
    rented.rent.rentcode = RENT_RENTED;
    objects_json::ObjectRecord earthquake_ring = make_ring_record_casting(SPELL_EARTHQUAKE);
    rented.objects.push_back(std::move(earthquake_ring));
    ASSERT_TRUE(rent_out_player(rented));
    m_player.specials2.load_room = LOGIN_ROOM_VNUM;

    ASSERT_TRUE(load_character(&m_player));

    EXPECT_EQ(0, m_player.in_room);
    EXPECT_LT(GET_HIT(beside), MOB_HIT_POINTS);
    EXPECT_EQ(MOB_HIT_POINTS, GET_HIT(elsewhere));
}

// A player logging in wearing a poisonous ring is poisoned, takes the poison's blow once as they
// come into their room, and the poison goes on hurting them with each tick.
TEST_F(QuietGearChangeTest, GearPoisonHurtsAPlayerAsTheyLogInAndGoesOnHurtingThem)
{
    objects_json::ObjectSaveData rented;
    rented.rent.rentcode = RENT_RENTED;
    objects_json::ObjectRecord ring = make_record(RING_VNUM, WEAR_FINGER_R);
    ring.affects[0].location = APPLY_BITVECTOR;
    ring.affects[0].modifier = POISON_BIT_POSITION;
    rented.objects.push_back(ring);
    ASSERT_TRUE(rent_out_player(rented));

    ASSERT_TRUE(load_character(&m_player));

    EXPECT_TRUE(IS_AFFECTED(&m_player, AFF_POISON));
    // The player comes in at full health, which putting the ring on works out again.
    EXPECT_EQ(GET_MAX_HIT(&m_player) - POISON_BLOW_DAMAGE, GET_HIT(&m_player));
    const int hit_points_after_login = GET_HIT(&m_player);

    point_update();

    EXPECT_LT(GET_HIT(&m_player), hit_points_after_login);
}

// A player logging in in an earthquake ring shakes their room before their follower comes in:
// the follower, too hurt to survive a quake, comes in unhurt and follows them.
TEST_F(QuietGearChangeTest, ALeadersEarthquakeAtLoginDoesNotReachTheirFollower)
{
    objects_json::ObjectSaveData rented;
    rented.rent.rentcode = RENT_RENTED;
    objects_json::ObjectRecord earthquake_ring = make_ring_record_casting(SPELL_EARTHQUAKE);
    rented.objects.push_back(std::move(earthquake_ring));
    objects_json::FollowerData follower = make_follower_record({ });
    rented.followers.push_back(std::move(follower));
    ASSERT_TRUE(rent_out_player(rented));
    set_follower_hit_points(LOW_HIT_POINTS);

    ASSERT_TRUE(load_character(&m_player));

    const std::vector<char_data*> followers = followers_in_room();
    ASSERT_EQ(1u, followers.size());
    EXPECT_EQ(LOW_HIT_POINTS, GET_HIT(followers[0]));
    EXPECT_EQ(&m_player, followers[0]->master);
    EXPECT_EQ(0, count_corpses_in_room());
}

// A player too hurt to survive their ring's chill ray dies of it once at login and comes back to
// life in the start room. Their two tamed followers, in earthquake rings, come in beside them
// there with their gear and the one's mount, follow them still charmed, and cast nothing: the
// mob in the start room is unhurt.
TEST_F(QuietGearChangeTest, ALeaderKilledAtLoginComesBackWithAllTheirFollowersAndTheirGear)
{
    link_second_room();
    r_mortal_start_room[RACE_HUMAN] = SECOND_ROOM;
    char_data* bystander = make_mob("bystander", 0, SECOND_ROOM);
    objects_json::ObjectSaveData rented;
    rented.rent.rentcode = RENT_RENTED;
    objects_json::ObjectRecord chill_ray_ring = make_ring_record_casting(SPELL_CHILL_RAY);
    rented.objects.push_back(std::move(chill_ray_ring));
    for (int alias = 0; alias < ALIASES_PAST_THE_READ_BUFFER; ++alias) {
        objects_json::AliasData long_alias;
        long_alias.keyword = "alias" + std::to_string(alias);
        long_alias.command.assign(ALIAS_COMMAND_LENGTH, 'x');
        rented.aliases.push_back(std::move(long_alias));
    }
    const objects_json::ObjectRecord earthquake_ring = make_ring_record_casting(SPELL_EARTHQUAKE);
    objects_json::FollowerData mounted_follower
        = make_follower_record({ earthquake_ring }, follower_mount::ridden);
    rented.followers.push_back(std::move(mounted_follower));
    objects_json::FollowerData unmounted_follower = make_follower_record({ earthquake_ring });
    rented.followers.push_back(std::move(unmounted_follower));
    ASSERT_TRUE(rent_out_player(rented));
    m_player.tmpabilities.hit = LOW_HIT_POINTS;
    // Experience their level needs, so that one death's loss costs no level.
    const int experience_before_login = xp_to_level(GET_LEVEL(&m_player));
    m_player.points.exp = experience_before_login;

    ASSERT_TRUE(load_character(&m_player));

    EXPECT_EQ(1, count_in_output("You are dead!"));
    EXPECT_EQ(1, count_corpses_in_room());
    EXPECT_EQ(SECOND_ROOM, m_player.in_room);
    // One death's loss, as die() takes it from a player who killed themselves.
    const int one_death = (experience_before_login - DEATH_LOSS_FLOOR)
        / (GET_LEVEL(&m_player) + DEATH_LOSS_LEVEL_OFFSET) / DEATH_LOSS_SHARE;
    EXPECT_EQ(experience_before_login - one_death, m_player.points.exp);
    const std::vector<char_data*> followers = followers_in_room(SECOND_ROOM);
    ASSERT_EQ(2u, followers.size());
    for (const char_data* follower : followers) {
        EXPECT_EQ(&m_player, follower->master);
        EXPECT_TRUE(IS_AFFECTED(follower, AFF_CHARM));
        EXPECT_NE(nullptr, follower->equipment[WEAR_FINGER_R]);
        EXPECT_EQ(MOB_HIT_POINTS, GET_HIT(follower));
    }
    const std::vector<char_data*> mounts = mobs_in_room(MOUNT_PROTOTYPE, SECOND_ROOM);
    ASSERT_EQ(1u, mounts.size());
    EXPECT_EQ(followers[0], mounts[0]->master);
    EXPECT_EQ(MOB_HIT_POINTS, GET_HIT(bystander));
    int aliases = 0;
    for (const alias_list* alias = GET_ALIAS(&m_player); alias; alias = alias->next) {
        ++aliases;
    }
    EXPECT_EQ(ALIASES_PAST_THE_READ_BUFFER, aliases);
    // Saved again once the followers joined, so that the file lists them.
    objects_json::ObjectSaveData saved;
    ASSERT_TRUE(read_player_object_file(saved));
    EXPECT_EQ(RENT_CRASH, saved.rent.rentcode);
    EXPECT_EQ(2u, saved.followers.size());
}

// A follower's earthquake at login shakes their leader, who stands in the room it comes into.
TEST_F(QuietGearChangeTest, AFollowersEarthquakeAtLoginShakesTheirLeader)
{
    make_player_hardy();
    objects_json::ObjectSaveData rented;
    rented.rent.rentcode = RENT_RENTED;
    const objects_json::ObjectRecord earthquake_ring = make_ring_record_casting(SPELL_EARTHQUAKE);
    objects_json::FollowerData follower = make_follower_record({ earthquake_ring });
    rented.followers.push_back(std::move(follower));
    ASSERT_TRUE(rent_out_player(rented));

    ASSERT_TRUE(load_character(&m_player));

    EXPECT_LT(GET_HIT(&m_player), GET_MAX_HIT(&m_player));
    EXPECT_EQ(0, count_corpses_in_room());
    const std::vector<char_data*> followers = followers_in_room();
    ASSERT_EQ(1u, followers.size());
    EXPECT_EQ(&m_player, followers[0]->master);
}

// A follower's earthquake at login that kills its leader ends the casting: the next follower,
// brought in beside the leader where it came back to life, casts nothing and is unhurt, and both
// followers follow the leader.
TEST_F(QuietGearChangeTest, AFollowersSpellThatKillsTheLeaderEndsTheCasting)
{
    // The leader comes back to life out of the quake's reach.
    link_second_room();
    close_room_zero_exits();
    r_mortal_start_room[RACE_HUMAN] = SECOND_ROOM;
    objects_json::ObjectSaveData rented;
    rented.rent.rentcode = RENT_RENTED;
    const objects_json::ObjectRecord earthquake_ring = make_ring_record_casting(SPELL_EARTHQUAKE);
    objects_json::FollowerData first_follower = make_follower_record({ earthquake_ring });
    rented.followers.push_back(std::move(first_follower));
    objects_json::FollowerData second_follower = make_follower_record({ earthquake_ring });
    rented.followers.push_back(std::move(second_follower));
    ASSERT_TRUE(rent_out_player(rented));
    leave_one_hit_point_from_death(&m_player);

    ASSERT_TRUE(load_character(&m_player));

    EXPECT_EQ(1, count_in_output("You are dead!"));
    EXPECT_EQ(SECOND_ROOM, m_player.in_room);
    // The first follower stays where its quake struck; the second comes in beside the leader.
    const std::vector<char_data*> first_followers = followers_in_room(0);
    const std::vector<char_data*> second_followers = followers_in_room(SECOND_ROOM);
    ASSERT_EQ(1u, first_followers.size());
    ASSERT_EQ(1u, second_followers.size());
    for (const char_data* follower : { first_followers[0], second_followers[0] }) {
        EXPECT_EQ(&m_player, follower->master);
        EXPECT_TRUE(IS_AFFECTED(follower, AFF_CHARM));
        EXPECT_EQ(MOB_HIT_POINTS, GET_HIT(follower));
    }
}

// A later follower's earthquake at login that kills the leader releases the follower already
// following it, as any death does: that one is no longer charmed and follows nobody, while the
// one that killed the leader joins it after.
TEST_F(QuietGearChangeTest, ALeaderKilledByALaterFollowerReleasesTheOneAlreadyFollowing)
{
    // The leader comes back to life out of the quake's reach.
    link_second_room();
    close_room_zero_exits();
    r_mortal_start_room[RACE_HUMAN] = SECOND_ROOM;
    objects_json::ObjectSaveData rented;
    rented.rent.rentcode = RENT_RENTED;
    objects_json::FollowerData earlier_follower = make_follower_record({ });
    rented.followers.push_back(std::move(earlier_follower));
    const objects_json::ObjectRecord earthquake_ring = make_ring_record_casting(SPELL_EARTHQUAKE);
    objects_json::FollowerData later_follower = make_follower_record({ earthquake_ring });
    rented.followers.push_back(std::move(later_follower));
    ASSERT_TRUE(rent_out_player(rented));
    leave_one_hit_point_from_death(&m_player);

    ASSERT_TRUE(load_character(&m_player));

    EXPECT_EQ(1, count_in_output("You are dead!"));
    const std::vector<char_data*> followers = followers_in_room(0);
    ASSERT_EQ(2u, followers.size());
    EXPECT_EQ(nullptr, followers[0]->master);
    EXPECT_FALSE(IS_AFFECTED(followers[0], AFF_CHARM));
    EXPECT_EQ(&m_player, followers[1]->master);
    EXPECT_TRUE(IS_AFFECTED(followers[1], AFF_CHARM));
}

// A follower whose earthquake at login kills the leader takes no blow from its poisonous ring:
// nothing more is cast once the leader has died.
TEST_F(QuietGearChangeTest, AFollowersPoisonBlowIsNotDealtOnceTheLeaderHasDied)
{
    link_second_room();
    close_room_zero_exits();
    r_mortal_start_room[RACE_HUMAN] = SECOND_ROOM;
    objects_json::ObjectSaveData rented;
    rented.rent.rentcode = RENT_RENTED;
    objects_json::ObjectRecord poisonous_ring = make_record(RING_VNUM, WEAR_FINGER_L);
    poisonous_ring.affects[0].location = APPLY_BITVECTOR;
    poisonous_ring.affects[0].modifier = POISON_BIT_POSITION;
    const objects_json::ObjectRecord earthquake_ring = make_ring_record_casting(SPELL_EARTHQUAKE);
    objects_json::FollowerData follower
        = make_follower_record({ earthquake_ring, poisonous_ring });
    rented.followers.push_back(std::move(follower));
    ASSERT_TRUE(rent_out_player(rented));
    leave_one_hit_point_from_death(&m_player);

    ASSERT_TRUE(load_character(&m_player));

    EXPECT_EQ(1, count_in_output("You are dead!"));
    const std::vector<char_data*> followers = followers_in_room(0);
    ASSERT_EQ(1u, followers.size());
    EXPECT_TRUE(IS_AFFECTED(followers[0], AFF_POISON));
    EXPECT_EQ(MOB_HIT_POINTS, GET_HIT(followers[0]));
}

// A follower whose record the object file cuts off part way through its gear comes in at login
// with the gear read before the cut, but follows nobody and is not charmed.
TEST_F(QuietGearChangeTest, AFollowerWhoseRecordIsCutOffComesInFollowingNobody)
{
    objects_json::ObjectSaveData rented;
    rented.rent.rentcode = RENT_RENTED;
    std::string bytes_without_followers;
    ASSERT_TRUE(objects_json::object_save_data_to_binary(rented, &bytes_without_followers));
    const objects_json::ObjectRecord sanctuary_ring = make_ring_record_casting(SPELL_SANCTUARY);
    objects_json::FollowerData follower = make_follower_record({ sanctuary_ring });
    rented.followers.push_back(std::move(follower));
    std::string bytes;
    ASSERT_TRUE(objects_json::object_save_data_to_binary(rented, &bytes));
    // The follower records start where the end-of-followers record stands in a file with none;
    // the cut falls inside the first record of the follower's gear.
    const std::size_t followers_start = bytes_without_followers.size() - sizeof(follower_file_elem);
    constexpr std::size_t bytes_into_the_gear = 10;
    bytes.resize(followers_start + sizeof(follower_file_elem) + bytes_into_the_gear);
    std::ofstream object_file(player_object_file(), std::ios::binary);
    object_file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    object_file.close();
    ASSERT_TRUE(object_file);
    char_from_room(&m_player);
    m_player.specials2.load_room = ROOM_VNUM;

    ASSERT_TRUE(load_character(&m_player));

    const std::vector<char_data*> followers = followers_in_room();
    ASSERT_EQ(1u, followers.size());
    EXPECT_EQ(nullptr, followers[0]->master);
    EXPECT_FALSE(IS_AFFECTED(followers[0], AFF_CHARM));
    EXPECT_EQ(nullptr, followers[0]->equipment[WEAR_FINGER_R]);
    EXPECT_EQ(nullptr, m_player.followers);
}

// With nobody dying, every follower's gear casts at login: each follower's ring gives it
// sanctuary.
TEST_F(QuietGearChangeTest, EveryFollowersGearCastsAtALoginNobodyDiesIn)
{
    objects_json::ObjectSaveData rented;
    rented.rent.rentcode = RENT_RENTED;
    const objects_json::ObjectRecord sanctuary_ring = make_ring_record_casting(SPELL_SANCTUARY);
    objects_json::FollowerData first_follower = make_follower_record({ sanctuary_ring });
    rented.followers.push_back(std::move(first_follower));
    objects_json::FollowerData second_follower = make_follower_record({ sanctuary_ring });
    rented.followers.push_back(std::move(second_follower));
    ASSERT_TRUE(rent_out_player(rented));

    ASSERT_TRUE(load_character(&m_player));

    const std::vector<char_data*> followers = followers_in_room();
    ASSERT_EQ(2u, followers.size());
    for (char_data* follower : followers) {
        EXPECT_NE(nullptr, affected_by_spell(follower, SPELL_SANCTUARY));
        EXPECT_EQ(&m_player, follower->master);
    }
}

// A follower coming in at login in a poisonous ring takes the poison's blow once.
TEST_F(QuietGearChangeTest, AFollowersPoisonousGearHurtsItAsItComesIn)
{
    objects_json::ObjectSaveData rented;
    rented.rent.rentcode = RENT_RENTED;
    objects_json::ObjectRecord ring = make_record(RING_VNUM, WEAR_FINGER_R);
    ring.affects[0].location = APPLY_BITVECTOR;
    ring.affects[0].modifier = POISON_BIT_POSITION;
    objects_json::FollowerData follower = make_follower_record({ ring });
    rented.followers.push_back(std::move(follower));
    ASSERT_TRUE(rent_out_player(rented));

    ASSERT_TRUE(load_character(&m_player));

    const std::vector<char_data*> followers = followers_in_room();
    ASSERT_EQ(1u, followers.size());
    EXPECT_TRUE(IS_AFFECTED(followers[0], AFF_POISON));
    EXPECT_EQ(MOB_HIT_POINTS - POISON_BLOW_DAMAGE, GET_HIT(followers[0]));
}

// A follower too hurt to survive its own ring's chill ray dies of it at login and is not touched
// again, and the follower loaded after it is still given its ring's sanctuary.
TEST_F(QuietGearChangeTest, AFollowerItsOwnGearKillsAtLoginIsNotTouchedAgain)
{
    objects_json::ObjectSaveData rented;
    rented.rent.rentcode = RENT_RENTED;
    const objects_json::ObjectRecord chill_ray_ring = make_ring_record_casting(SPELL_CHILL_RAY);
    objects_json::FollowerData doomed_follower
        = make_follower_record({ chill_ray_ring }, follower_mount::ridden);
    rented.followers.push_back(std::move(doomed_follower));
    const objects_json::ObjectRecord sanctuary_ring = make_ring_record_casting(SPELL_SANCTUARY);
    objects_json::FollowerData surviving_follower = make_follower_record({ sanctuary_ring });
    rented.followers.push_back(std::move(surviving_follower));
    ASSERT_TRUE(rent_out_player(rented));
    set_follower_hit_points(LOW_HIT_POINTS);

    ASSERT_TRUE(load_character(&m_player));

    const std::vector<char_data*> followers = followers_in_room();
    ASSERT_EQ(1u, followers.size());
    EXPECT_NE(nullptr, affected_by_spell(followers[0], SPELL_SANCTUARY));
    ASSERT_NE(nullptr, m_player.followers);
    EXPECT_EQ(followers[0], m_player.followers->follower);
    EXPECT_EQ(nullptr, m_player.followers->next);
    EXPECT_TRUE(mobs_in_room(MOUNT_PROTOTYPE).empty());
    EXPECT_EQ(1, count_corpses_in_room());
}

// A later follower's earthquake at login can kill an earlier one already following the leader;
// the leader is left with the later one.
TEST_F(QuietGearChangeTest, ALaterFollowersEarthquakeCanKillAnEarlierFollower)
{
    make_player_hardy();
    objects_json::ObjectSaveData rented;
    rented.rent.rentcode = RENT_RENTED;
    objects_json::FollowerData earlier_follower = make_follower_record({ });
    rented.followers.push_back(std::move(earlier_follower));
    const objects_json::ObjectRecord earthquake_ring = make_ring_record_casting(SPELL_EARTHQUAKE);
    objects_json::FollowerData later_follower = make_follower_record({ earthquake_ring });
    rented.followers.push_back(std::move(later_follower));
    ASSERT_TRUE(rent_out_player(rented));
    set_follower_hit_points(LOW_HIT_POINTS);

    ASSERT_TRUE(load_character(&m_player));

    const std::vector<char_data*> followers = followers_in_room();
    ASSERT_EQ(1u, followers.size());
    ASSERT_NE(nullptr, m_player.followers);
    EXPECT_EQ(followers[0], m_player.followers->follower);
    EXPECT_EQ(nullptr, m_player.followers->next);
    EXPECT_EQ(1, count_corpses_in_room());
}

// A player with no connection killed by their own gear at login is freed, and the login reports
// it so that nobody touches them again. Their follower, still held, leaves the game with its gear
// and its mount.
TEST_F(QuietGearChangeTest, ALoginReportsALeaderItsGearFreedAndRemovesTheirFollowers)
{
    // The game frees the player as their gear kills them.
    char_data* unconnected = owned_character(MOB_VOID).release();
    unconnected->player.name = str_dup("Unconnected");
    unconnected->player.race = RACE_HUMAN;
    unconnected->player.level = UNCONNECTED_PLAYER_LEVEL;
    unconnected->abilities.str = PLAYER_STRENGTH_AND_DEXTERITY;
    unconnected->abilities.dex = PLAYER_STRENGTH_AND_DEXTERITY;
    unconnected->tmpabilities.str = PLAYER_STRENGTH_AND_DEXTERITY;
    unconnected->tmpabilities.dex = PLAYER_STRENGTH_AND_DEXTERITY;
    unconnected->tmpabilities.move = PLAYER_MOVES;
    unconnected->tmpabilities.hit = LOW_HIT_POINTS;
    unconnected->specials.position = POSITION_STANDING;
    unconnected->in_room = NOWHERE;
    unconnected->specials2.load_room = ROOM_VNUM;
    register_pc_char(unconnected);
    // Its object file, written under its own name.
    char object_file_path[MAX_INPUT_LENGTH];
    ASSERT_TRUE(Crash_get_filename(GET_NAME(unconnected), object_file_path));
    objects_json::ObjectSaveData rented;
    rented.rent.rentcode = RENT_RENTED;
    objects_json::ObjectRecord chill_ray_ring = make_ring_record_casting(SPELL_CHILL_RAY);
    rented.objects.push_back(std::move(chill_ray_ring));
    const objects_json::ObjectRecord sword = make_record(SWORD_VNUM, WIELD);
    objects_json::FollowerData mounted_follower
        = make_follower_record({ sword }, follower_mount::ridden);
    rented.followers.push_back(std::move(mounted_follower));
    std::string bytes;
    ASSERT_TRUE(objects_json::object_save_data_to_binary(rented, &bytes));
    std::ofstream object_file(object_file_path, std::ios::binary);
    object_file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    object_file.close();
    ASSERT_TRUE(object_file);

    const bool leader_remains = load_character(unconnected);

    EXPECT_FALSE(leader_remains);
    EXPECT_FALSE(is_in_game(unconnected));
    EXPECT_EQ(0, count_prototype_mobs_in_game());
    EXPECT_EQ(0, count_objects_in_game(SWORD_VNUM));
    EXPECT_EQ(1, count_corpses_in_room());
}

/* An evasion ring put on quietly, as a login puts gear on, gives its evasion for as long as it
 * is worn and takes it away as it comes off quietly; the ring's mana regeneration comes and goes too. */
TEST_F(QuietGearChangeTest, AWornAffectComesAndGoesWithAQuietGearChange)
{
    obj_data* ring = make_object(RING_VNUM, 0);
    give_spell(ring, SPELL_ARMOR);
    ring->affected[1].location = APPLY_MANA_REGEN;
    ring->affected[1].modifier = RING_MANA_REGENERATION;

    ASSERT_TRUE(equip_char(&m_player, ring, WEAR_FINGER_R, gear_change::quiet));

    const affected_type* evasion = affected_by_spell(&m_player, SPELL_ARMOR);
    ASSERT_NE(nullptr, evasion);
    EXPECT_EQ(-1, evasion->duration);
    const int mana_regeneration_wearing_the_ring = m_player.points.mana_regen;

    obj_data* removed = unequip_char(&m_player, WEAR_FINGER_R, gear_change::quiet);

    EXPECT_EQ(ring, removed);
    EXPECT_EQ(nullptr, affected_by_spell(&m_player, SPELL_ARMOR));
    EXPECT_EQ(mana_regeneration_wearing_the_ring - RING_MANA_REGENERATION, m_player.points.mana_regen);
    extract_obj(removed);
}

/* ---- dying ---- */

/* A player slain while wearing a poisonous ring is already dead when the corpse takes the ring:
 * its poison deals them no blow, though they have the hit points to take one and live. A blow
 * the player deals themselves is recorded as damage they dealt. */
TEST_F(QuietGearChangeTest, ASlainPlayersPoisonousGearDealsNoBlowAsTheCorpseTakesIt)
{
    obj_data* ring = make_poisonous_ring();
    obj_to_char(ring, &m_player);
    run_command(do_wear, "ring");
    ASSERT_EQ(ring, m_player.equipment[WEAR_FINGER_R]);
    /* Putting the ring on dealt its blow; only a blow from here on counts. */
    reset_damage_meter(m_player);

    raw_kill(&m_player, nullptr, 0);

    const std::string no_damage_report
        = std::string(GET_NAME(&m_player)) + " has not recorded any damage dealt.\n";
    EXPECT_EQ(no_damage_report, get_damage_meter_report(m_player));
    ASSERT_NE(nullptr, ring->in_obj);
}

/* A connected player slain while wearing a poisonous ring dies once: taking the ring off the
 * dying player does not kill them again, so there is one corpse and the ring is in it. */
TEST_F(QuietGearChangeTest, AConnectedPlayerSlainInPoisonousGearDiesOnce)
{
    obj_data* ring = make_poisonous_ring();
    obj_to_char(ring, &m_player);
    run_command(do_wear, "ring");
    ASSERT_EQ(ring, m_player.equipment[WEAR_FINGER_R]);
    m_player.tmpabilities.hit = LOW_HIT_POINTS;

    raw_kill(&m_player, nullptr, 0);

    EXPECT_EQ(1, count_corpses_in_room());
    EXPECT_EQ(1, count_in_room(&m_player));
    ASSERT_NE(nullptr, ring->in_obj);
    EXPECT_EQ(nullptr, m_player.equipment[WEAR_FINGER_R]);
}

/* ---- renting ---- */

TEST_F(QuietGearChangeTest, ACrashSaveWritesZeroForTheRentFieldsItDoesNotSet)
{
    GET_GOLD(&m_player) = SAVED_GOLD;

    call_fill_unused_stack();
    Crash_crashsave(&m_player);

    const rent_info rent = read_player_rent_record();
    EXPECT_EQ(RENT_CRASH, rent.rentcode);
    EXPECT_EQ(0, rent.net_cost_per_hour);
    EXPECT_EQ(0, rent.gold);
    expect_unset_rent_fields_are_zero(rent);
}

TEST_F(QuietGearChangeTest, ARentSaveWritesZeroForTheRentFieldsItDoesNotSet)
{
    GET_GOLD(&m_player) = SAVED_GOLD;

    call_fill_unused_stack();
    ASSERT_TRUE(Crash_rentsave(&m_player, HOURLY_RENT));

    const rent_info rent = read_player_rent_record();
    EXPECT_EQ(RENT_RENTED, rent.rentcode);
    EXPECT_EQ(HOURLY_RENT, rent.net_cost_per_hour);
    EXPECT_EQ(SAVED_GOLD, rent.gold);
    expect_unset_rent_fields_are_zero(rent);
}

TEST_F(QuietGearChangeTest, AnIdleSaveWritesZeroForTheRentFieldsItDoesNotSet)
{
    GET_GOLD(&m_player) = SAVED_GOLD;

    call_fill_unused_stack();
    Crash_idlesave(&m_player);

    const rent_info rent = read_player_rent_record();
    EXPECT_EQ(RENT_TIMEDOUT, rent.rentcode);
    EXPECT_EQ(0, rent.net_cost_per_hour);
    EXPECT_EQ(SAVED_GOLD, rent.gold);
    expect_unset_rent_fields_are_zero(rent);
}

// A renter's low-HP follower wearing a poisonous ring leaves quietly when the renter rents:
// nobody dies, there are no corpses, the ring is destroyed, and both the follower and its ring
// are saved once in the rent file.
TEST_F(QuietGearChangeTest, ARentersFollowerWearingAPoisonousRingLeavesQuietly)
{
    char_data* follower = make_mob("follower", 0);
    obj_data* ring = make_poisonous_ring();
    obj_to_char(ring, follower);
    run_command_as(follower, do_wear, "ring");
    ASSERT_EQ(ring, follower->equipment[WEAR_FINGER_R]);
    follower->tmpabilities.hit = LOW_HIT_POINTS;
    const int renter_hit_before = GET_HIT(&m_player);
    add_follower(follower, &m_player, FOLLOW_MOVE);

    EXPECT_TRUE(Crash_rentsave(&m_player, 0));

    EXPECT_FALSE(is_in_game(follower));
    EXPECT_EQ(nullptr, m_player.followers);
    EXPECT_EQ(0, count_corpses_in_room());
    EXPECT_EQ(0, count_in_output(DEATH_MESSAGE));
    EXPECT_EQ(renter_hit_before, GET_HIT(&m_player));
    EXPECT_EQ(0, m_player.in_room);
    EXPECT_FALSE(is_in_object_list(ring));
    objects_json::ObjectSaveData saved;
    ASSERT_TRUE(read_player_object_file(saved));
    EXPECT_EQ(RENT_RENTED, saved.rent.rentcode);
    EXPECT_EQ(1u, saved.followers.size());
    EXPECT_EQ(1, count_saved_follower_objects_of(saved, RING_VNUM));
}

// Followers wearing earthquake gear leave quietly when the renter rents: no earthquake fires,
// nobody dies, there are no corpses, and both followers are saved once in the rent file.
TEST_F(QuietGearChangeTest, ARentersFollowersWearingEarthquakeGearLeaveQuietly)
{
    char_data* caster = nullptr;
    char_data* second = nullptr;
    give_area_spell_followers(&m_player, SPELL_EARTHQUAKE, LOW_HIT_POINTS, caster, second);
    leave_one_hit_point_from_death(second);
    const int renter_hit_before = GET_HIT(&m_player);

    EXPECT_TRUE(Crash_rentsave(&m_player, 0));

    EXPECT_FALSE(is_in_game(caster));
    EXPECT_FALSE(is_in_game(second));
    EXPECT_EQ(nullptr, m_player.followers);
    EXPECT_EQ(0, count_corpses_in_room());
    EXPECT_EQ(0, count_in_output(DEATH_MESSAGE));
    EXPECT_EQ(renter_hit_before, GET_HIT(&m_player));
    EXPECT_EQ(0, m_player.in_room);
    objects_json::ObjectSaveData saved;
    ASSERT_TRUE(read_player_object_file(saved));
    EXPECT_EQ(RENT_RENTED, saved.rent.rentcode);
    EXPECT_EQ(2u, saved.followers.size());
    EXPECT_EQ(1, count_saved_follower_objects_of(saved, RING_VNUM));
}

// A low-HP renter whose follower wears earthquake gear survives renting quietly: the renter stays
// unhurt in room 0 (not moved to the start room), both followers are removed and saved once, and
// there are no corpses.
TEST_F(QuietGearChangeTest, ALowHpRenterWhoseFollowerWearsEarthquakeGearRentsQuietly)
{
    link_second_room();
    char start_room_text[] = "Start";
    char* const saved_start_room_name = world[SECOND_ROOM].name;
    char* const saved_start_room_description = world[SECOND_ROOM].description;
    world[SECOND_ROOM].name = start_room_text;
    world[SECOND_ROOM].description = start_room_text;
    r_mortal_start_room[RACE_HUMAN] = SECOND_ROOM;
    put_player_on_the_character_list();
    leave_one_hit_point_from_death(&m_player);
    char_data* caster = nullptr;
    char_data* second = nullptr;
    give_area_spell_followers(&m_player, SPELL_EARTHQUAKE, PLAYER_HIT_POINTS, caster, second);

    const bool renter_stays = Crash_rentsave(&m_player, 0);

    world[SECOND_ROOM].name = saved_start_room_name;
    world[SECOND_ROOM].description = saved_start_room_description;
    EXPECT_TRUE(renter_stays);
    EXPECT_FALSE(is_in_game(caster));
    EXPECT_FALSE(is_in_game(second));
    EXPECT_EQ(nullptr, m_player.followers);
    EXPECT_EQ(0, m_player.in_room);
    EXPECT_EQ(LOW_HIT_POINTS, GET_HIT(&m_player));
    EXPECT_EQ(0, count_corpses_in_room());
    EXPECT_EQ(0, count_in_output(DEATH_MESSAGE));
    objects_json::ObjectSaveData saved;
    ASSERT_TRUE(read_player_object_file(saved));
    EXPECT_EQ(RENT_RENTED, saved.rent.rentcode);
    EXPECT_EQ(2u, saved.followers.size());
    EXPECT_EQ(1, count_saved_follower_objects_of(saved, RING_VNUM));
}

// A linkless low-HP renter whose follower wears earthquake gear survives renting quietly:
// Crash_rentsave returns true, the renter stays in room 0 unhurt, followers are removed and saved
// once, and there are no corpses.
TEST_F(QuietGearChangeTest, ALinklessRenterWhoseFollowerWearsEarthquakeGearRentsQuietly)
{
    char_data* renter = make_linkless_player("Renter");
    leave_one_hit_point_from_death(renter);
    char_data* caster = nullptr;
    char_data* second = nullptr;
    give_area_spell_followers(renter, SPELL_EARTHQUAKE, PLAYER_HIT_POINTS, caster, second);

    EXPECT_TRUE(Crash_rentsave(renter, 0));

    EXPECT_TRUE(is_in_game(renter));
    EXPECT_EQ(0, renter->in_room);
    EXPECT_EQ(LOW_HIT_POINTS, GET_HIT(renter));
    EXPECT_FALSE(is_in_game(caster));
    EXPECT_FALSE(is_in_game(second));
    EXPECT_EQ(nullptr, renter->followers);
    EXPECT_EQ(0, count_corpses_in_room());
    objects_json::ObjectSaveData saved;
    ASSERT_TRUE(read_object_file_for("Renter", saved, follower_section::required));
    EXPECT_EQ(RENT_RENTED, saved.rent.rentcode);
    EXPECT_EQ(2u, saved.followers.size());
    EXPECT_EQ(1, count_saved_follower_objects_of(saved, RING_VNUM));
}

// A linkless low-HP renter wearing a poisonous ring survives renting quietly: Crash_rentsave
// returns true, the renter stays in room 0 unhurt, the ring is removed and saved once, and there
// are no corpses.
TEST_F(QuietGearChangeTest, ALinklessRenterWearingAPoisonousRingRentsQuietly)
{
    char_data* renter = make_linkless_player("Renter");
    obj_data* ring = make_poisonous_ring();
    obj_to_char(ring, renter);
    run_command_as(renter, do_wear, "ring");
    ASSERT_EQ(ring, renter->equipment[WEAR_FINGER_R]);
    renter->tmpabilities.hit = LOW_HIT_POINTS;

    EXPECT_TRUE(Crash_rentsave(renter, 0));

    EXPECT_TRUE(is_in_game(renter));
    EXPECT_EQ(0, renter->in_room);
    EXPECT_EQ(LOW_HIT_POINTS, GET_HIT(renter));
    EXPECT_TRUE(wears_nothing(renter));
    EXPECT_FALSE(is_in_object_list(ring));
    EXPECT_EQ(0, count_corpses_in_room());
    objects_json::ObjectSaveData saved;
    ASSERT_TRUE(read_object_file_for("Renter", saved, follower_section::required));
    EXPECT_EQ(RENT_RENTED, saved.rent.rentcode);
    EXPECT_EQ(1, count_saved_objects_of(saved, RING_VNUM));
}

// A player follows the renter ahead of two NPC followers, the first of whose ring shakes the
// earth as it comes off. The walk passes over the player every time it starts again: both NPC
// followers are removed, and the player still follows, wearing their ring and unhurt.
TEST_F(QuietGearChangeTest, ARentersPlayerFollowerAheadOfTheNpcFollowersIsPassedOver)
{
    char_data* caster = nullptr;
    char_data* second = nullptr;
    give_area_spell_followers(&m_player, SPELL_EARTHQUAKE, PLAYER_HIT_POINTS, caster, second);
    char_data* companion = make_linkless_player("Companion");
    obj_data* companion_ring = make_object(RING_VNUM, 0);
    equip_char(companion, companion_ring, WEAR_FINGER_R);
    add_follower(companion, &m_player, FOLLOW_MOVE);
    // The player waits in the next room, out of the quake's reach.
    link_second_room();
    char_from_room(companion);
    char_to_room(companion, SECOND_ROOM);
    const int companion_hit_points = companion->tmpabilities.hit;
    ASSERT_EQ(companion, m_player.followers->follower);

    EXPECT_TRUE(Crash_rentsave(&m_player, 0));

    EXPECT_FALSE(is_in_game(caster));
    EXPECT_FALSE(is_in_game(second));
    ASSERT_TRUE(is_in_game(companion));
    EXPECT_EQ(&m_player, companion->master);
    EXPECT_EQ(companion_ring, companion->equipment[WEAR_FINGER_R]);
    EXPECT_EQ(companion_hit_points, companion->tmpabilities.hit);
    ASSERT_NE(nullptr, m_player.followers);
    EXPECT_EQ(companion, m_player.followers->follower);
    EXPECT_EQ(nullptr, m_player.followers->next);
    objects_json::ObjectSaveData saved;
    ASSERT_TRUE(read_player_object_file(saved));
    EXPECT_EQ(RENT_RENTED, saved.rent.rentcode);
}

// The renter's first follower leads two of its own, the first of whose ring holds earthquake.
// Renting removes every follower quietly: no earthquake fires, nobody dies, there are no corpses,
// the renter is unhurt, and the renter's 3 direct NPC followers are saved once each.
TEST_F(QuietGearChangeTest, ARentersFollowersFollowerWearingEarthquakeGearLeavesQuietly)
{
    char_data* frail_sibling = make_mob("frail", 0);
    leave_one_hit_point_from_death(frail_sibling);
    add_follower(frail_sibling, &m_player, FOLLOW_MOVE);
    char_data* sturdy_sibling = make_mob("sturdy", 0);
    add_follower(sturdy_sibling, &m_player, FOLLOW_MOVE);
    char_data* leader = make_mob("leader", 0);
    add_follower(leader, &m_player, FOLLOW_MOVE);
    char_data* caster = nullptr;
    char_data* led_second = nullptr;
    give_area_spell_followers(leader, SPELL_EARTHQUAKE, LOW_HIT_POINTS, caster, led_second);
    leave_one_hit_point_from_death(led_second);
    ASSERT_EQ(leader, m_player.followers->follower);
    const int renter_hit_before = GET_HIT(&m_player);

    EXPECT_TRUE(Crash_rentsave(&m_player, 0));

    EXPECT_FALSE(is_in_game(caster));
    EXPECT_FALSE(is_in_game(led_second));
    EXPECT_FALSE(is_in_game(leader));
    EXPECT_FALSE(is_in_game(frail_sibling));
    EXPECT_FALSE(is_in_game(sturdy_sibling));
    EXPECT_EQ(nullptr, m_player.followers);
    EXPECT_EQ(renter_hit_before, GET_HIT(&m_player));
    EXPECT_EQ(0, count_corpses_in_room());
    EXPECT_EQ(0, count_in_output(DEATH_MESSAGE));
    objects_json::ObjectSaveData saved;
    ASSERT_TRUE(read_player_object_file(saved));
    EXPECT_EQ(RENT_RENTED, saved.rent.rentcode);
    EXPECT_EQ(3u, saved.followers.size());
}

// A renter's follower rides a mount: the rent takes both out of the game, and the object file
// saves the mount with the follower, so that a login brings back that one mount.
TEST_F(QuietGearChangeTest, ARentersFollowersRiddenMountGoesWithItAndIsSavedWithIt)
{
    char_data* follower = make_mob("follower", 0);
    // do_ride takes only a rider of bodytype 1.
    follower->player.bodytype = 1;
    add_follower(follower, &m_player, FOLLOW_MOVE);
    char_data* mount = read_mobile(MOUNT_PROTOTYPE, REAL);
    ASSERT_NE(nullptr, mount);
    SET_BIT(MOB_FLAGS(mount), MOB_MOUNT);
    char_to_room(mount, 0);
    run_command_as(follower, do_ride, "mount");
    ASSERT_TRUE(IS_RIDING(follower));
    ASSERT_EQ(mount, follower->mount_data.mount);

    EXPECT_TRUE(Crash_rentsave(&m_player, 0));

    EXPECT_FALSE(is_in_game(follower));
    EXPECT_FALSE(is_in_game(mount));
    EXPECT_EQ(nullptr, m_player.followers);
    objects_json::ObjectSaveData saved;
    ASSERT_TRUE(read_player_object_file(saved));
    ASSERT_EQ(1u, saved.followers.size());
    EXPECT_EQ(MOUNT_VNUM, saved.followers[0].mount_vnum);
}

/* ---- removal from the game ---- */

// A low-HP mob purged while wearing a poisonous ring is stripped quietly: no corpse, no death
// message, and the ring is destroyed.
TEST_F(QuietGearChangeTest, APurgedMobWearingAPoisonousRingLeavesQuietly)
{
    m_player.player.level = LEVEL_IMPL;
    char_data* purged = make_mob("purged", 0);
    obj_data* ring = make_poisonous_ring();
    obj_to_char(ring, purged);
    run_command_as(purged, do_wear, "ring");
    ASSERT_EQ(ring, purged->equipment[WEAR_FINGER_R]);
    purged->tmpabilities.hit = LOW_HIT_POINTS;

    run_command(do_purge, "purged");

    EXPECT_FALSE(is_in_game(purged));
    EXPECT_EQ(0, count_corpses_in_room());
    EXPECT_EQ(0, count_in_output(DEATH_MESSAGE));
    EXPECT_FALSE(is_in_object_list(ring));
}

// ---- stripping a character leaving the game ----

namespace {

// How many objects in the game are made from the test prototype <virtual_number>.
int count_objects_of(int virtual_number)
{
    int count = 0;
    for (const obj_data* listed = object_list; listed; listed = listed->next) {
        if (listed->item_number >= 0 && obj_index[listed->item_number].virt == virtual_number) {
            ++count;
        }
    }
    return count;
}

} // namespace

// Stripping a mob takes off and extracts everything it wears, in the first and last slots too,
// and it stays in the game.
TEST_F(QuietGearChangeTest, ExtractWornGearExtractsEveryWornItem)
{
    char_data* wearer = make_mob("wearer", 0);
    obj_data* ring = make_object(RING_VNUM, 0);
    obj_data* sword = make_object(SWORD_VNUM, 0);
    ASSERT_TRUE(equip_char(wearer, ring, WEAR_LIGHT));
    ASSERT_TRUE(equip_char(wearer, sword, WEAR_BELT_3));
    ASSERT_EQ(ring, wearer->equipment[WEAR_LIGHT]);
    ASSERT_EQ(sword, wearer->equipment[WEAR_BELT_3]);

    EXPECT_TRUE(extract_worn_gear(wearer));

    EXPECT_TRUE(is_in_game(wearer));
    EXPECT_TRUE(wears_nothing(wearer));
    EXPECT_FALSE(is_in_object_list(ring));
    EXPECT_FALSE(is_in_object_list(sword));
}

// Taking its poisonous ring off once dealt a mob the poison's blow, and killed one this hurt.
TEST_F(QuietGearChangeTest, ExtractWornGearNoLongerKillsTheWearerOfAPoisonousRing)
{
    char_data* wearer = make_mob("wearer", 0);
    obj_data* ring = make_poisonous_ring();
    obj_to_char(ring, wearer);
    run_command_as(wearer, do_wear, "ring");
    ASSERT_EQ(ring, wearer->equipment[WEAR_FINGER_R]);
    wearer->tmpabilities.hit = LOW_HIT_POINTS;

    EXPECT_TRUE(extract_worn_gear(wearer));

    ASSERT_TRUE(is_in_game(wearer));
    EXPECT_EQ(LOW_HIT_POINTS, GET_HIT(wearer));
    EXPECT_EQ(0, count_corpses_in_room());
    EXPECT_FALSE(is_in_object_list(ring));
}

// Stripped quietly, the same mob takes no blow from its poisonous ring and stays in the game.
TEST_F(QuietGearChangeTest, ExtractWornGearQuietlyHurtsNobody)
{
    char_data* wearer = make_mob("wearer", 0);
    obj_data* ring = make_poisonous_ring();
    obj_to_char(ring, wearer);
    run_command_as(wearer, do_wear, "ring");
    ASSERT_EQ(ring, wearer->equipment[WEAR_FINGER_R]);
    wearer->tmpabilities.hit = LOW_HIT_POINTS;

    EXPECT_TRUE(extract_worn_gear(wearer, gear_change::quiet));

    EXPECT_TRUE(is_in_game(wearer));
    EXPECT_EQ(LOW_HIT_POINTS, GET_HIT(wearer));
    EXPECT_TRUE(wears_nothing(wearer));
    EXPECT_EQ(0, count_corpses_in_room());
    EXPECT_FALSE(is_in_object_list(ring));
}

// Extracting what a mob carries empties its inventory, a bag's contents included, and leaves
// what it wears on it.
TEST_F(QuietGearChangeTest, ExtractCarriedObjectsEmptiesTheInventoryAndItsContainers)
{
    char_data* holder = make_mob("holder", 0);
    obj_data* ring = make_object(RING_VNUM, 0);
    ASSERT_TRUE(equip_char(holder, ring, WEAR_FINGER_R));
    obj_data* stone = make_object(STONE_VNUM, 0);
    obj_to_char(stone, holder);
    obj_data* bag = make_object(BAG_VNUM, 0);
    obj_data* bread = make_object(BREAD_VNUM, 0);
    obj_to_obj(bread, bag);
    obj_to_char(bag, holder);
    ASSERT_EQ(1, count_objects_of(STONE_VNUM));
    ASSERT_EQ(1, count_objects_of(BAG_VNUM));
    ASSERT_EQ(1, count_objects_of(BREAD_VNUM));

    extract_carried_objects(holder);

    EXPECT_EQ(nullptr, holder->carrying);
    EXPECT_EQ(0, IS_CARRYING_N(holder));
    EXPECT_FALSE(is_in_object_list(stone));
    EXPECT_FALSE(is_in_object_list(bag));
    EXPECT_FALSE(is_in_object_list(bread));
    EXPECT_EQ(ring, holder->equipment[WEAR_FINGER_R]);
}

// A low-HP player removed for idling while wearing a poisonous ring leaves quietly: no death
// message, no corpse, the ring is destroyed, and the idle save keeps the ring once.
TEST_F(QuietGearChangeTest, AnIdlePlayerWearingAPoisonousRingLeavesQuietly)
{
    char_data* idler = make_idle_player();
    obj_data* ring = make_poisonous_ring();
    obj_to_char(ring, idler);
    run_command_as(idler, do_wear, "ring");
    ASSERT_EQ(ring, idler->equipment[WEAR_FINGER_R]);
    idler->tmpabilities.hit = LOW_HIT_POINTS;

    ASSERT_EQ(1, check_idling(idler));

    EXPECT_FALSE(is_in_game(idler));
    EXPECT_EQ(0, count_in_output(DEATH_MESSAGE));
    EXPECT_EQ(0, count_corpses_in_room());
    EXPECT_FALSE(is_in_object_list(ring));
    objects_json::ObjectSaveData saved;
    ASSERT_TRUE(read_object_file_for("Idler", saved, follower_section::optional));
    EXPECT_EQ(RENT_TIMEDOUT, saved.rent.rentcode);
    EXPECT_EQ(1, count_saved_objects_of(saved, RING_VNUM));
}

// As above, with an unrentable poisonous ring: Crash_idlesave strips it quietly without killing
// the idler, leaving no corpse and excluding the ring from the idle save.
TEST_F(QuietGearChangeTest, AnIdlePlayerWearingAnUnrentablePoisonousRingLeavesQuietly)
{
    char_data* idler = make_idle_player();
    obj_data* ring = make_poisonous_ring();
    SET_BIT(ring->obj_flags.extra_flags, ITEM_NORENT);
    obj_to_char(ring, idler);
    run_command_as(idler, do_wear, "ring");
    ASSERT_EQ(ring, idler->equipment[WEAR_FINGER_R]);
    idler->tmpabilities.hit = LOW_HIT_POINTS;

    ASSERT_EQ(1, check_idling(idler));

    EXPECT_FALSE(is_in_game(idler));
    EXPECT_EQ(0, count_in_output(DEATH_MESSAGE));
    EXPECT_EQ(0, count_corpses_in_room());
    EXPECT_FALSE(is_in_object_list(ring));
    objects_json::ObjectSaveData saved;
    ASSERT_TRUE(read_object_file_for("Idler", saved, follower_section::optional));
    EXPECT_EQ(RENT_TIMEDOUT, saved.rent.rentcode);
    EXPECT_EQ(0, count_saved_objects_of(saved, RING_VNUM));
}

// ---- decoupled rent & spell removal regressions ----

// A connected low-HP player wearing a chill-ray APPLY_SPELL ring, carrying a stone, wearing a
// nested container holding bread, and wearing a lit ITEM_LIGHT survives renting quietly: stays in
// room 0 unhurt, leaves no corpse, clears carrying/equipment, saves every item once with accurate
// nested weights, saves the light with value[3] == 0, and decrements room light exactly once.
TEST_F(QuietGearChangeTest, AConnectedLowHpPlayerWithSpellGearContainerAndLitLightRentsQuietly)
{
    constexpr int OUTER_BAG_WEIGHT = 3;
    constexpr int INNER_BAG_WEIGHT = 2;
    constexpr int BREAD_WEIGHT = 1;
    constexpr int LIGHT_FUEL = 10;
    constexpr int LIGHT_ON = 5;

    link_second_room();
    r_mortal_start_room[RACE_HUMAN] = SECOND_ROOM;
    m_player.tmpabilities.hit = LOW_HIT_POINTS;
    put_on_ring_casting(&m_player, SPELL_CHILL_RAY);

    obj_data* stone = make_object(STONE_VNUM, 0);
    obj_to_char(stone, &m_player);

    obj_data& bag_proto = prototype_for(BAG_VNUM);
    bag_proto.obj_flags.wear_flags |= ITEM_WEAR_BACK;
    obj_data* outer_bag = read_object(BAG_VNUM, VIRT);
    ASSERT_NE(nullptr, outer_bag);
    GET_OBJ_WEIGHT(outer_bag) = OUTER_BAG_WEIGHT;
    obj_data* inner_bag = read_object(BAG_VNUM, VIRT);
    ASSERT_NE(nullptr, inner_bag);
    GET_OBJ_WEIGHT(inner_bag) = INNER_BAG_WEIGHT;
    obj_data* bread = make_object(BREAD_VNUM, 0);
    GET_OBJ_WEIGHT(bread) = BREAD_WEIGHT;
    obj_to_obj(bread, inner_bag);
    obj_to_obj(inner_bag, outer_bag);
    ASSERT_TRUE(equip_char(&m_player, outer_bag, WEAR_BACK));

    obj_data& light_proto = prototype_for(LEVER_VNUM);
    light_proto.obj_flags.type_flag = ITEM_LIGHT;
    light_proto.obj_flags.wear_flags = ITEM_TAKE;
    light_proto.obj_flags.value[2] = LIGHT_FUEL;
    light_proto.obj_flags.value[3] = LIGHT_ON;
    const int light_before_equip = world[0].light;
    obj_data* light = make_object(LEVER_VNUM, 0);
    ASSERT_TRUE(equip_char(&m_player, light, WEAR_LIGHT));
    ASSERT_EQ(light_before_equip + 1, world[0].light);

    EXPECT_TRUE(Crash_rentsave(&m_player, HOURLY_RENT));

    EXPECT_EQ(0, m_player.in_room);
    EXPECT_EQ(LOW_HIT_POINTS, GET_HIT(&m_player));
    EXPECT_EQ(0, count_corpses_in_room());
    EXPECT_EQ(0, count_in_output(DEATH_MESSAGE));
    EXPECT_EQ(nullptr, m_player.carrying);
    EXPECT_TRUE(wears_nothing(&m_player));
    EXPECT_EQ(light_before_equip, world[0].light) << "room light must decrement exactly once";

    objects_json::ObjectSaveData saved;
    ASSERT_TRUE(read_player_object_file(saved));
    EXPECT_EQ(RENT_RENTED, saved.rent.rentcode);
    EXPECT_EQ(1, count_saved_objects_of(saved, RING_VNUM));
    EXPECT_EQ(1, count_saved_objects_of(saved, STONE_VNUM));
    EXPECT_EQ(2, count_saved_objects_of(saved, BAG_VNUM));
    EXPECT_EQ(1, count_saved_objects_of(saved, BREAD_VNUM));

    const objects_json::ObjectRecord* saved_light = find_saved_object_of(saved, LEVER_VNUM);
    ASSERT_NE(nullptr, saved_light);
    EXPECT_EQ(1, count_saved_objects_of(saved, LEVER_VNUM));
    EXPECT_EQ(0, saved_light->values[3]) << "lit light must be saved extinguished";

    int outer_weight = -1;
    int inner_weight = -1;
    int bread_weight = -1;
    for (const objects_json::ObjectRecord& record : saved.objects) {
        if (record.item_number == BAG_VNUM && record.wear_pos == WEAR_BACK) {
            outer_weight = record.weight;
        } else if (record.item_number == BAG_VNUM && record.wear_pos > MAX_WEAR) {
            inner_weight = record.weight;
        } else if (record.item_number == BREAD_VNUM) {
            bread_weight = record.weight;
        }
    }
    EXPECT_EQ(OUTER_BAG_WEIGHT + INNER_BAG_WEIGHT + BREAD_WEIGHT, outer_weight);
    EXPECT_EQ(INNER_BAG_WEIGHT + BREAD_WEIGHT, inner_weight);
    EXPECT_EQ(BREAD_WEIGHT, bread_weight);
}

// An unlit or spent ITEM_LIGHT worn during rent does not decrement room light.
TEST_F(QuietGearChangeTest, ARenterWithAnUnlitLightDoesNotDecrementRoomLight)
{
    obj_data& light_proto = prototype_for(LEVER_VNUM);
    light_proto.obj_flags.type_flag = ITEM_LIGHT;
    light_proto.obj_flags.wear_flags = ITEM_TAKE;
    light_proto.obj_flags.value[2] = 0;
    light_proto.obj_flags.value[3] = 0;
    const int light_before_equip = world[0].light;
    obj_data* light = make_object(LEVER_VNUM, 0);
    ASSERT_TRUE(equip_char(&m_player, light, WEAR_LIGHT));
    ASSERT_EQ(light_before_equip, world[0].light);

    EXPECT_TRUE(Crash_rentsave(&m_player, 0));

    EXPECT_EQ(light_before_equip, world[0].light);
    objects_json::ObjectSaveData saved;
    ASSERT_TRUE(read_player_object_file(saved));
    const objects_json::ObjectRecord* saved_light = find_saved_object_of(saved, LEVER_VNUM);
    ASSERT_NE(nullptr, saved_light);
    EXPECT_EQ(0, saved_light->values[3]);
}

// A renter in NOWHERE wearing a lit light rents safely without indexing world[NOWHERE].
// Because there is no room light to decrement, should_clear_worn_light_on_rent leaves value[3]
// lit.
TEST_F(QuietGearChangeTest, ARenterInNowhereWithALitLightRentsSafely)
{
    constexpr int LIGHT_ON = 5;
    obj_data& light_proto = prototype_for(LEVER_VNUM);
    light_proto.obj_flags.type_flag = ITEM_LIGHT;
    light_proto.obj_flags.wear_flags = ITEM_TAKE;
    light_proto.obj_flags.value[2] = 10;
    light_proto.obj_flags.value[3] = LIGHT_ON;
    obj_data* light = make_object(LEVER_VNUM, 0);
    ASSERT_TRUE(equip_char(&m_player, light, WEAR_LIGHT));
    char_from_room(&m_player);
    ASSERT_EQ(NOWHERE, m_player.in_room);

    EXPECT_TRUE(Crash_rentsave(&m_player, 0));

    EXPECT_TRUE(wears_nothing(&m_player));
    EXPECT_FALSE(is_in_object_list(light));
    objects_json::ObjectSaveData saved;
    ASSERT_TRUE(read_player_object_file(saved));
    const objects_json::ObjectRecord* saved_light = find_saved_object_of(saved, LEVER_VNUM);
    ASSERT_NE(nullptr, saved_light);
    EXPECT_EQ(1, count_saved_objects_of(saved, LEVER_VNUM));
    EXPECT_EQ(LIGHT_ON, saved_light->values[3]);
}

// A connected low-HP player wearing an unrentable poisonous ring and a rentable worn container
// holding both an unrentable item and a rentable item survives renting quietly: only rentable
// items are saved, and nothing kills the player.
TEST_F(QuietGearChangeTest, AConnectedLowHpPlayerWithUnrentablePoisonousAndNestedGearRentsQuietly)
{
    obj_data* norent_ring = make_poisonous_ring();
    SET_BIT(norent_ring->obj_flags.extra_flags, ITEM_NORENT);
    obj_to_char(norent_ring, &m_player);
    run_command(do_wear, "ring");
    ASSERT_EQ(norent_ring, m_player.equipment[WEAR_FINGER_R]);
    m_player.tmpabilities.hit = LOW_HIT_POINTS;

    obj_data& bag_prototype = prototype_for(BAG_VNUM);
    obj_data* bag = make_worn_bag(bag_prototype, 2);
    ASSERT_NE(nullptr, bag);
    obj_data* norent_stone = make_object(STONE_VNUM, 0);
    SET_BIT(norent_stone->obj_flags.extra_flags, ITEM_NORENT);
    obj_data* bread = make_object(BREAD_VNUM, 0);
    obj_to_obj(norent_stone, bag);
    obj_to_obj(bread, bag);
    ASSERT_TRUE(equip_char(&m_player, bag, WEAR_BACK));

    EXPECT_TRUE(Crash_rentsave(&m_player, 0));

    EXPECT_EQ(0, m_player.in_room);
    EXPECT_EQ(LOW_HIT_POINTS, GET_HIT(&m_player));
    EXPECT_EQ(0, count_corpses_in_room());
    EXPECT_EQ(0, count_in_output(DEATH_MESSAGE));
    EXPECT_TRUE(wears_nothing(&m_player));
    EXPECT_FALSE(is_in_object_list(norent_ring));
    EXPECT_FALSE(is_in_object_list(norent_stone));
    objects_json::ObjectSaveData saved;
    ASSERT_TRUE(read_player_object_file(saved));
    EXPECT_EQ(RENT_RENTED, saved.rent.rentcode);
    EXPECT_EQ(0, count_saved_objects_of(saved, RING_VNUM));
    EXPECT_EQ(0, count_saved_objects_of(saved, STONE_VNUM));
    EXPECT_EQ(1, count_saved_objects_of(saved, BAG_VNUM));
    EXPECT_EQ(1, count_saved_objects_of(saved, BREAD_VNUM));
    const objects_json::ObjectRecord* saved_bag = find_saved_object_of(saved, BAG_VNUM);
    ASSERT_NE(nullptr, saved_bag);
    EXPECT_EQ(2 + TEST_OBJECT_WEIGHT, saved_bag->weight)
        << "saved container weight must exclude stripped unrentable contents";
}

// A poisonous unrentable worn container holding a rentable item is stripped quietly during rent,
// and neither the container nor its content appears in the rent file.
TEST_F(QuietGearChangeTest, AnUnrentableWornContainerAndItsContentsAreStrippedQuietly)
{
    obj_data& bag_prototype = prototype_for(BAG_VNUM);
    obj_data* bag = make_worn_bag(bag_prototype, 2);
    ASSERT_NE(nullptr, bag);
    SET_BIT(bag->obj_flags.extra_flags, ITEM_NORENT);
    bag->affected[0].location = APPLY_BITVECTOR;
    bag->affected[0].modifier = POISON_BIT_POSITION;
    obj_data* stone = make_object(STONE_VNUM, 0);
    obj_to_obj(stone, bag);
    ASSERT_TRUE(equip_char(&m_player, bag, WEAR_BACK));
    m_player.tmpabilities.hit = LOW_HIT_POINTS;

    EXPECT_TRUE(Crash_rentsave(&m_player, 0));

    EXPECT_EQ(LOW_HIT_POINTS, GET_HIT(&m_player));
    EXPECT_EQ(0, count_corpses_in_room());
    EXPECT_TRUE(wears_nothing(&m_player));
    EXPECT_FALSE(is_in_object_list(bag));
    EXPECT_FALSE(is_in_object_list(stone));
    objects_json::ObjectSaveData saved;
    ASSERT_TRUE(read_player_object_file(saved));
    EXPECT_EQ(0, count_saved_objects_of(saved, BAG_VNUM));
    EXPECT_EQ(0, count_saved_objects_of(saved, STONE_VNUM));
}

// A connected player renting with one follower wearing earthquake gear and one wearing poisonous
// gear leaves quietly with zero corpses and each follower saved once.
TEST_F(QuietGearChangeTest, AConnectedPlayerWithEarthquakeAndPoisonousFollowersRentsQuietly)
{
    char_data* quake_follower = make_mob("quake", 0);
    put_on_ring_casting(quake_follower, SPELL_EARTHQUAKE);
    add_follower(quake_follower, &m_player, FOLLOW_MOVE);

    char_data* poison_follower = make_mob("poison", 0);
    obj_data* poison_ring = make_poisonous_ring();
    obj_to_char(poison_ring, poison_follower);
    run_command_as(poison_follower, do_wear, "ring");
    ASSERT_EQ(poison_ring, poison_follower->equipment[WEAR_FINGER_R]);
    poison_follower->tmpabilities.hit = LOW_HIT_POINTS;
    add_follower(poison_follower, &m_player, FOLLOW_MOVE);

    const int renter_hit_before = GET_HIT(&m_player);

    EXPECT_TRUE(Crash_rentsave(&m_player, 0));

    EXPECT_EQ(renter_hit_before, GET_HIT(&m_player));
    EXPECT_EQ(0, m_player.in_room);
    EXPECT_EQ(0, count_corpses_in_room());
    EXPECT_EQ(0, count_in_output(DEATH_MESSAGE));
    EXPECT_FALSE(is_in_game(quake_follower));
    EXPECT_FALSE(is_in_game(poison_follower));
    EXPECT_EQ(nullptr, m_player.followers);
    objects_json::ObjectSaveData saved;
    ASSERT_TRUE(read_player_object_file(saved));
    EXPECT_EQ(RENT_RENTED, saved.rent.rentcode);
    EXPECT_EQ(2u, saved.followers.size());
    EXPECT_EQ(2, count_saved_follower_objects_of(saved, RING_VNUM));
}

// Equipping chill-ray and earthquake APPLY_SPELL rings still casts them, while removing them
// via do_remove or non-quiet unequip_char does not cast them again.
TEST_F(QuietGearChangeTest, DoWearCastsHarmfulItemSpellsButDoRemoveAndUnequipDoNot)
{
    make_player_hardy();
    m_player.abilities.hit = PLAYER_HIT_POINTS;
    m_player.tmpabilities.hit = PLAYER_HIT_POINTS;

    // Chill ray (single target)
    obj_data* chill_ring = make_object(RING_VNUM, 0);
    give_spell(chill_ring, SPELL_CHILL_RAY);
    obj_to_char(chill_ring, &m_player);
    const int hit_before_chill = GET_HIT(&m_player);

    run_command(do_wear, "ring");
    ASSERT_EQ(chill_ring, m_player.equipment[WEAR_FINGER_R]);
    const int hit_after_wear_chill = GET_HIT(&m_player);
    ASSERT_GT(hit_after_wear_chill, 100) << "player must stay alive for second equip test";
    EXPECT_LT(hit_after_wear_chill, hit_before_chill) << "do_wear must still cast chill ray";

    run_command(do_remove, "ring");
    EXPECT_EQ(nullptr, m_player.equipment[WEAR_FINGER_R]);
    EXPECT_EQ(hit_after_wear_chill, GET_HIT(&m_player)) << "do_remove must not recast chill ray";

    ASSERT_TRUE(equip_char(&m_player, chill_ring, WEAR_FINGER_R));
    const int hit_before_unequip_chill = GET_HIT(&m_player);
    ASSERT_GT(hit_before_unequip_chill, 0);
    obj_data* removed_chill = unequip_char(&m_player, WEAR_FINGER_R);
    EXPECT_EQ(chill_ring, removed_chill);
    EXPECT_EQ(hit_before_unequip_chill, GET_HIT(&m_player))
        << "non-quiet unequip_char must not recast chill ray";
    extract_obj(removed_chill);

    // Earthquake (area spell)
    char_data* bystander = make_mob("bystander", 0);
    obj_data* quake_ring = make_object(RING_VNUM, 0);
    give_spell(quake_ring, SPELL_EARTHQUAKE);
    obj_to_char(quake_ring, &m_player);
    const int bystander_hit_before = GET_HIT(bystander);

    run_command(do_wear, "ring");
    ASSERT_EQ(quake_ring, m_player.equipment[WEAR_FINGER_R]);
    const int bystander_hit_after_wear = GET_HIT(bystander);
    ASSERT_GT(bystander_hit_after_wear, 100) << "bystander must stay alive for second equip test";
    EXPECT_LT(bystander_hit_after_wear, bystander_hit_before)
        << "do_wear must still cast earthquake";

    run_command(do_remove, "ring");
    EXPECT_EQ(nullptr, m_player.equipment[WEAR_FINGER_R]);
    EXPECT_EQ(bystander_hit_after_wear, GET_HIT(bystander))
        << "do_remove must not recast earthquake";

    ASSERT_TRUE(equip_char(&m_player, quake_ring, WEAR_FINGER_R));
    const int bystander_hit_before_unequip = GET_HIT(bystander);
    ASSERT_GT(bystander_hit_before_unequip, 0);
    obj_data* removed_quake = unequip_char(&m_player, WEAR_FINGER_R);
    EXPECT_EQ(quake_ring, removed_quake);
    EXPECT_EQ(bystander_hit_before_unequip, GET_HIT(bystander))
        << "non-quiet unequip_char must not recast earthquake";
    extract_obj(removed_quake);
}

// Normal do_remove of lasting worn-affect item spells still clears the affect via SPELL_TYPE_ANTI.
TEST_F(QuietGearChangeTest, DoRemoveStillRemovesWornAffectItemSpells)
{
    for (int spell_number : { SPELL_DETECT_HIDDEN, SPELL_RESIST_FIRE }) {
        obj_data* ring = make_object(RING_VNUM, 0);
        give_spell(ring, spell_number);
        obj_to_char(ring, &m_player);

        run_command(do_wear, "ring");
        ASSERT_EQ(ring, m_player.equipment[WEAR_FINGER_R]);
        ASSERT_NE(nullptr, affected_by_spell(&m_player, spell_number))
            << "spell " << spell_number << " was not applied on wear";

        run_command(do_remove, "ring");
        EXPECT_EQ(nullptr, affected_by_spell(&m_player, spell_number))
            << "spell " << spell_number << " was not removed by SPELL_TYPE_ANTI";
        extract_obj(ring);
    }
}

// Normal do_remove of a SPELL_CONFUSE item still dispatches SPELL_TYPE_ANTI and clears a
// duration == -1 confuse affect. (put_on_ring_casting attaches the spell after equip_char, and
// a duration == -1 affect is installed directly because spell_confuse currently overwrites
// my_duration with 10 + level on equip.)
TEST_F(QuietGearChangeTest, DoRemoveStillDispatchesSpellTypeAntiForConfuse)
{
    obj_data* ring = put_on_ring_casting(&m_player, SPELL_CONFUSE);
    affected_type confuse { };
    confuse.type = SPELL_CONFUSE;
    confuse.duration = -1;
    confuse.modifier = 1;
    confuse.location = APPLY_NONE;
    confuse.bitvector = AFF_CONFUSE;
    affect_to_char(&m_player, &confuse);
    ASSERT_NE(nullptr, affected_by_spell(&m_player, SPELL_CONFUSE));

    run_command(do_remove, "ring");

    EXPECT_EQ(nullptr, affected_by_spell(&m_player, SPELL_CONFUSE));
    extract_obj(ring);
}

namespace {

// Puts player on the player index and makes the folders its saves go to. The caller gives the index
// a scope of its own.
void let_the_player_be_saved(const char_data& player)
{
    for (const std::string_view folder : rots::storage_keys::PLAYER_FOLDERS) {
        std::error_code error;
        std::filesystem::create_directories(std::filesystem::path("players") / folder, error);
        ASSERT_FALSE(error) << error.message();
    }
    ASSERT_GE(create_entry(GET_NAME(&player)), 0);
}

} // namespace

// An immortal quitting while wearing poisonous and chill-ray gear leaves quietly with no corpse
// and no damage from the gear coming off.
TEST_F(QuietGearChangeTest, AnImmortalQuittingInPoisonousAndSpellGearLeavesQuietly)
{
    const login_tests::ScopedEmptyPlayerTable player_index;
    ASSERT_NO_FATAL_FAILURE(let_the_player_be_saved(m_player));
    m_player.player.level = LEVEL_IMMORT;
    put_player_on_the_character_list();
    obj_data* poison_ring = make_poisonous_ring();
    obj_to_char(poison_ring, &m_player);
    run_command(do_wear, "ring");
    ASSERT_EQ(poison_ring, m_player.equipment[WEAR_FINGER_R]);
    obj_data* chill_ring = make_object(RING_VNUM, 0);
    give_spell(chill_ring, SPELL_CHILL_RAY);
    ASSERT_TRUE(equip_char(&m_player, chill_ring, WEAR_FINGER_L));
    m_player.tmpabilities.hit = LOW_HIT_POINTS;
    char no_argument[1] = "";

    do_quit(&m_player, no_argument, nullptr, 0, SCMD_QUIT);

    EXPECT_EQ(LOW_HIT_POINTS, GET_HIT(&m_player));
    EXPECT_EQ(0, count_corpses_in_room());
    EXPECT_EQ(0, count_in_output(DEATH_MESSAGE));
    EXPECT_TRUE(wears_nothing(&m_player));
    EXPECT_FALSE(is_in_object_list(poison_ring));
    EXPECT_FALSE(is_in_object_list(chill_ring));
}

namespace {

// A player who can be saved, wearing one item and carrying another.
class QuittingTest : public QuietGearChangeTest {
protected:
    void SetUp() override
    {
        QuietGearChangeTest::SetUp();
        ASSERT_NO_FATAL_FAILURE(let_the_player_be_saved(m_player));
        put_player_on_the_character_list();
        m_ring = make_object(RING_VNUM, 0);
        ASSERT_TRUE(equip_char(&m_player, m_ring, WEAR_FINGER_R));
        m_stone = make_object(STONE_VNUM, 0);
        obj_to_char(m_stone, &m_player);
        // What an autosave leaves: both items are the player's.
        ASSERT_TRUE(Crash_crashsave(&m_player));
    }

    void quit()
    {
        char no_argument[1] = "";
        do_quit(&m_player, no_argument, nullptr, 0, SCMD_QUIT);
    }

    // Puts a folder at path, where a save then cannot write its temporary file.
    static void block(const std::string& path)
    {
        std::error_code error;
        ASSERT_TRUE(std::filesystem::create_directories(path, error)) << path << ": " << error.message();
    }

    // How many items the player's saved belongings hold.
    std::size_t count_saved_items()
    {
        objects_json::ObjectSaveData saved;
        EXPECT_TRUE(read_player_object_file(saved));
        return saved.objects.size();
    }

    // Checks that the player is in the game with both items, on disk too, and knows why.
    void expect_quit_was_refused()
    {
        EXPECT_EQ(m_descriptor.connected, CON_PLYNG);
        EXPECT_EQ(m_player.in_room, 0);
        EXPECT_EQ(m_player.equipment[WEAR_FINGER_R], m_ring);
        EXPECT_EQ(m_stone->carried_by, &m_player);
        EXPECT_EQ(world[0].contents, nullptr);
        EXPECT_EQ(count_saved_items(), 2u);
        EXPECT_EQ(count_in_output("You could not be saved, so you are still in the game."), 1);
        EXPECT_EQ(count_in_output("posessions drop"), 0);
    }

    // The player's entry goes here rather than in the game's own index.
    login_tests::ScopedEmptyPlayerTable m_player_index;
    // What the player wears.
    obj_data* m_ring = nullptr;
    // What the player carries.
    obj_data* m_stone = nullptr;
};

} // namespace

namespace {

// The same with a character of an account, whose copy of the belongings is the one a login reads.
class AccountQuittingTest : public QuittingTest {
protected:
    void SetUp() override
    {
        QuittingTest::SetUp();
        std::string error_message;
        ASSERT_TRUE(account::create_account(".", ACCOUNT_NAME, "player@example.com", "ValidPass1", CREATED_AT, nullptr, &error_message))
            << error_message;
        ASSERT_TRUE(account::admin_link_character(".", ACCOUNT_NAME, GET_NAME(&m_player), CREATED_AT, nullptr, &error_message))
            << error_message;
        ASSERT_TRUE(Crash_crashsave(&m_player));
        ASSERT_EQ(count_items_in_account(), 2u);
    }

    // How many items the account's copy of the belongings holds.
    std::size_t count_items_in_account()
    {
        std::string bytes;
        std::string error_message;
        objects_json::ObjectSaveData saved;
        EXPECT_TRUE(account::read_account_object_file(".", ACCOUNT_NAME, GET_NAME(&m_player), &bytes, &error_message)) << error_message;
        EXPECT_TRUE(objects_json::legacy_object_save_data_from_binary(bytes, &saved, nullptr, &error_message)) << error_message;
        return saved.objects.size();
    }

    static constexpr char ACCOUNT_NAME[] = "acct";
    // Any fixed time will do.
    static constexpr long CREATED_AT = 1700010200;
};

} // namespace

TEST_F(AccountQuittingTest, AMortalLeavesNoBelongingsInItsAccount)
{
    quit();

    EXPECT_EQ(m_descriptor.connected, CON_SLCT);
    EXPECT_EQ(count_items_in_account(), 0u);
    EXPECT_EQ(count_saved_items(), 0u);
}

TEST_F(AccountQuittingTest, AMortalKeepsBothCopiesWhenItsAccountsCannotBeWritten)
{
    ASSERT_NO_FATAL_FAILURE(block(account::account_character_object_path(".", ACCOUNT_NAME, GET_NAME(&m_player)) + ".tmp"));

    testing::internal::CaptureStderr();
    quit();
    const std::string logged = testing::internal::GetCapturedStderr();

    EXPECT_NE(logged.find("SYSERR: failed to refresh account-native object file"), std::string::npos) << logged;
    EXPECT_EQ(logged.find("player@example.com"), std::string::npos) << logged;
    expect_quit_was_refused();
    EXPECT_EQ(count_items_in_account(), 2u);
}

TEST_F(AccountQuittingTest, AMortalKeepsItsAccountsCopyWhenTheOtherCannotBeReplaced)
{
    std::error_code error;
    std::filesystem::remove(player_object_file(), error);
    ASSERT_FALSE(error) << error.message();
    ASSERT_NO_FATAL_FAILURE(block(player_object_file().string()));

    quit();

    EXPECT_EQ(m_descriptor.connected, CON_PLYNG);
    EXPECT_EQ(m_stone->carried_by, &m_player);
    EXPECT_EQ(count_items_in_account(), 2u);
}

namespace {

// Which of a player's saves a log line is about.
constexpr char CHARACTER_SAVE[] = "character";
constexpr char BELONGINGS_SAVE[] = "belongings";

// A player whose character and belongings are saved, standing in room 0 beside the void.
class SaveOrderTest : public AccountQuittingTest {
protected:
    void SetUp() override
    {
        ASSERT_NO_FATAL_FAILURE(AccountQuittingTest::SetUp());
        link_second_room();
        m_player.specials.was_in_room = NOWHERE;
        ASSERT_TRUE(save_char(&m_player, NOWHERE, 0));
    }

    std::string character_file()
    {
        return account::account_character_player_path(".", ACCOUNT_NAME, GET_NAME(&m_player));
    }

    // Gives the player a third item, which no save has yet and which marks the gear as changed.
    void give_an_unsaved_item()
    {
        obj_to_char(make_object(BREAD_VNUM, 0), &m_player);
        ASSERT_TRUE(IS_SET(PLR_FLAGS(&m_player), PLR_CRASH));
        ASSERT_EQ(count_items_in_account(), 2u);
    }

    // Whether the character on disk was written before the last save of its gear.
    bool was_saved_before_the_gear()
    {
        return rots_tests::was_saved_before_the_gear(ACCOUNT_NAME, GET_NAME(&m_player));
    }

    // Lets neither the character nor its belongings be written.
    void block_both_saves()
    {
        ASSERT_NO_FATAL_FAILURE(rots_tests::block_saves_of(character_file()));
        std::error_code error;
        std::filesystem::remove(player_object_file(), error);
        ASSERT_FALSE(error) << error.message();
        ASSERT_NO_FATAL_FAILURE(block(player_object_file().string()));
    }

    // The saves that failed, in the order logged tells of them. It relies on the two log lines below.
    static std::vector<std::string> failed_saves(const std::string& logged)
    {
        std::vector<std::string> saves;
        std::istringstream lines(logged);
        for (std::string line; std::getline(lines, line);) {
            if (line.find("save_char: failed to write") != std::string::npos) {
                saves.push_back(CHARACTER_SAVE);
            } else if (line.find("SYSERR: unable to open crashsave file") != std::string::npos) {
                saves.push_back(BELONGINGS_SAVE);
            }
        }
        return saves;
    }

    // The room the player's saved character comes back to.
    int saved_load_room()
    {
        char_file_u stored_character { };
        std::string error_message;
        EXPECT_TRUE(account::read_account_character_file(".", ACCOUNT_NAME, GET_NAME(&m_player), &stored_character, &error_message))
            << error_message;
        return stored_character.specials2.load_room;
    }
};

} // namespace

TEST_F(SaveOrderTest, TheVoidSavesTheCharacterThenItsBelongings)
{
    ASSERT_NO_FATAL_FAILURE(give_an_unsaved_item());
    ASSERT_FALSE(was_saved_before_the_gear());
    m_player.specials.timer = IDLE_MINUTES_BEFORE_VOID;

    ASSERT_EQ(check_idling(&m_player), 0);

    EXPECT_TRUE(was_saved_before_the_gear());
    EXPECT_EQ(count_items_in_account(), 3u);
}

TEST_F(SaveOrderTest, TheVoidSavesTheRoomThePlayerIsTakenFrom)
{
    ASSERT_TRUE(save_char(&m_player, SECOND_ROOM_VNUM, 0));
    ASSERT_EQ(saved_load_room(), SECOND_ROOM_VNUM);
    m_player.specials.timer = IDLE_MINUTES_BEFORE_VOID;

    ASSERT_EQ(check_idling(&m_player), 0);

    EXPECT_EQ(m_player.in_room, SECOND_ROOM);
    EXPECT_EQ(saved_load_room(), ROOM_VNUM);
}

TEST_F(SaveOrderTest, TheVoidTakesAPlayerWhoCannotBeSaved)
{
    ASSERT_NO_FATAL_FAILURE(give_an_unsaved_item());
    ASSERT_NO_FATAL_FAILURE(block_both_saves());
    m_player.specials.timer = IDLE_MINUTES_BEFORE_VOID;

    EXPECT_EQ(check_idling(&m_player), 0);

    EXPECT_EQ(m_player.in_room, SECOND_ROOM);
    EXPECT_EQ(count_items_in_account(), 2u);
}

// The second save of the character is the one that puts the player back in the game.
TEST_F(SaveOrderTest, ADeathSavesTheCharacterThenItsBelongingsThenTheCharacterAgain)
{
    ASSERT_NO_FATAL_FAILURE(block_both_saves());

    testing::internal::CaptureStderr();
    raw_kill(&m_player, nullptr, 0);
    const std::string logged = testing::internal::GetCapturedStderr();

    const std::vector<std::string> expected { CHARACTER_SAVE, BELONGINGS_SAVE, CHARACTER_SAVE };
    EXPECT_EQ(failed_saves(logged), expected) << logged;
}

TEST_F(SaveOrderTest, ADeathLeavesACharacterSavedAfterItsBelongings)
{
    ASSERT_NO_FATAL_FAILURE(give_an_unsaved_item());
    ASSERT_TRUE(save_char(&m_player, NOWHERE, 0));
    ASSERT_TRUE(was_saved_before_the_gear());

    raw_kill(&m_player, nullptr, 0);

    EXPECT_FALSE(was_saved_before_the_gear());
    EXPECT_EQ(count_items_in_account(), 0u);
}

// The quit's first save of the character comes before the gear, so this is a later one.
TEST_F(SaveOrderTest, AMortalsQuitLeavesACharacterSavedAfterItsBelongings)
{
    ASSERT_NO_FATAL_FAILURE(give_an_unsaved_item());
    ASSERT_TRUE(save_char(&m_player, NOWHERE, 0));
    ASSERT_TRUE(was_saved_before_the_gear());

    quit();

    EXPECT_EQ(m_descriptor.connected, CON_SLCT);
    EXPECT_FALSE(was_saved_before_the_gear());
    EXPECT_EQ(count_items_in_account(), 0u);
}

// A death saves the start room's place in the world where the room's number would be expected.
TEST_F(SaveOrderTest, ADeathSavesTheStartRoomsIndexInPlaceOfItsNumber)
{
    r_mortal_start_room[RACE_HUMAN] = SECOND_ROOM;

    raw_kill(&m_player, nullptr, 0);

    EXPECT_EQ(m_player.in_room, SECOND_ROOM);
    EXPECT_EQ(saved_load_room(), SECOND_ROOM);
    EXPECT_EQ(count_items_in_account(), 0u);
}

TEST_F(QuittingTest, AMortalLeavesItsBelongingsOnTheGroundAndNoneInItsSave)
{
    quit();

    EXPECT_EQ(m_descriptor.connected, CON_SLCT);
    EXPECT_EQ(m_ring->in_room, 0);
    EXPECT_EQ(m_stone->in_room, 0);
    EXPECT_EQ(count_saved_items(), 0u);
}

TEST_F(QuittingTest, AMortalWhoseCharacterCannotBeSavedKeepsItsBelongings)
{
    ASSERT_NO_FATAL_FAILURE(block("players/temp"));

    quit();

    expect_quit_was_refused();
}

TEST_F(QuittingTest, AMortalWhoseBelongingsCannotBeSavedKeepsThem)
{
    ASSERT_NO_FATAL_FAILURE(block(player_object_file().string() + ".tmp"));

    quit();

    expect_quit_was_refused();
}

TEST_F(QuittingTest, AMortalCanQuitOnceSavingWorksAgain)
{
    ASSERT_NO_FATAL_FAILURE(block("players/temp"));
    quit();
    std::error_code error;
    std::filesystem::remove(std::filesystem::path("players/temp"), error);
    ASSERT_FALSE(error) << error.message();

    quit();

    EXPECT_EQ(m_descriptor.connected, CON_SLCT);
    EXPECT_EQ(count_saved_items(), 0u);
}

TEST_F(QuittingTest, AnImmortalKeepsItsBelongingsInItsSave)
{
    m_player.player.level = LEVEL_IMMORT;

    quit();

    EXPECT_EQ(m_descriptor.connected, CON_SLCT);
    EXPECT_EQ(world[0].contents, nullptr);
    EXPECT_EQ(count_saved_items(), 2u);
}

TEST_F(QuittingTest, AnImmortalWhoseBelongingsCannotBeSavedStaysInTheGame)
{
    m_player.player.level = LEVEL_IMMORT;
    std::error_code error;
    std::filesystem::remove(player_object_file(), error);
    ASSERT_FALSE(error) << error.message();
    ASSERT_NO_FATAL_FAILURE(block(player_object_file().string()));

    quit();

    EXPECT_EQ(m_descriptor.connected, CON_PLYNG);
    EXPECT_EQ(m_player.equipment[WEAR_FINGER_R], m_ring);
    EXPECT_EQ(m_stone->carried_by, &m_player);
}

TEST_F(QuittingTest, AnImmortalWhoCannotBeSavedStaysInTheGame)
{
    m_player.player.level = LEVEL_IMMORT;
    ASSERT_NO_FATAL_FAILURE(block("players/temp"));

    quit();

    expect_quit_was_refused();
}

// extract_char on an in-room character removes poisonous and chill-ray gear quietly onto the
// floor, leaves no corpse, and keeps room light accounting accurate for dropped lit lights.
TEST_F(QuietGearChangeTest, ExtractCharInRoomDropsGearQuietlyAndKeepsRoomLightAccurate)
{
    constexpr int LIGHT_ON = 5;
    // link_second_room() raises top_of_world above 0 so recount_light_room(0) actually runs
    // instead of returning early on its room >= top_of_world guard.
    link_second_room();
    world[0].light = 0;

    char_data* mob = make_mob("leaver", 0);
    obj_data* poison_ring = make_poisonous_ring();
    obj_to_char(poison_ring, mob);
    run_command_as(mob, do_wear, "ring");
    ASSERT_EQ(poison_ring, mob->equipment[WEAR_FINGER_R]);
    obj_data* chill_ring = make_object(RING_VNUM, 0);
    give_spell(chill_ring, SPELL_CHILL_RAY);
    ASSERT_TRUE(equip_char(mob, chill_ring, WEAR_FINGER_L));

    obj_data& light_proto = prototype_for(LEVER_VNUM);
    light_proto.obj_flags.type_flag = ITEM_LIGHT;
    light_proto.obj_flags.wear_flags = ITEM_TAKE;
    light_proto.obj_flags.value[2] = 10;
    light_proto.obj_flags.value[3] = LIGHT_ON;
    obj_data* light = make_object(LEVER_VNUM, 0);
    ASSERT_TRUE(equip_char(mob, light, WEAR_LIGHT));
    ASSERT_EQ(1, world[0].light);

    mob->tmpabilities.hit = LOW_HIT_POINTS;

    extract_char(mob);

    EXPECT_FALSE(is_in_game(mob));
    EXPECT_EQ(0, count_corpses_in_room());
    EXPECT_EQ(0, count_in_output(DEATH_MESSAGE));
    EXPECT_TRUE(is_in_object_list(poison_ring));
    EXPECT_TRUE(is_in_object_list(chill_ring));
    EXPECT_TRUE(is_in_object_list(light));
    // char_from_room leaves value[3] lit before unequip_char runs, so recount_light_room(0)
    // still counts the dropped lit light on the floor of room 0.
    EXPECT_EQ(LIGHT_ON, light->obj_flags.value[3]);
    EXPECT_EQ(1, world[0].light);
}

// extract_char on a character in NOWHERE extracts poisonous and chill-ray gear quietly with no
// corpse.
TEST_F(QuietGearChangeTest, ExtractCharFromNowhereExtractsGearQuietly)
{
    char_data* mob = make_mob("leaver", 0);
    obj_data* poison_ring = make_poisonous_ring();
    obj_to_char(poison_ring, mob);
    run_command_as(mob, do_wear, "ring");
    ASSERT_EQ(poison_ring, mob->equipment[WEAR_FINGER_R]);
    obj_data* chill_ring = make_object(RING_VNUM, 0);
    give_spell(chill_ring, SPELL_CHILL_RAY);
    ASSERT_TRUE(equip_char(mob, chill_ring, WEAR_FINGER_L));
    mob->tmpabilities.hit = LOW_HIT_POINTS;
    char_from_room(mob);
    ASSERT_EQ(NOWHERE, mob->in_room);

    extract_char(mob);

    EXPECT_FALSE(is_in_game(mob));
    EXPECT_EQ(0, count_corpses_in_room());
    EXPECT_EQ(0, count_in_output(DEATH_MESSAGE));
    EXPECT_FALSE(is_in_object_list(poison_ring));
    EXPECT_FALSE(is_in_object_list(chill_ring));
}

// A non-holdable lit ITEM_LIGHT in the HOLD slot is neither extinguished in the saved rent file
// nor allowed to change room light (matching equip_char and unequip_char's HOLD guards).
TEST_F(QuietGearChangeTest, ANonHoldableLitLightInHoldSlotIsSavedLitWithoutChangingRoomLight)
{
    constexpr int LIGHT_FUEL = 10;
    constexpr int LIGHT_ON = 5;

    obj_data& light_proto = prototype_for(LEVER_VNUM);
    light_proto.obj_flags.type_flag = ITEM_LIGHT;
    light_proto.obj_flags.wear_flags = ITEM_TAKE;
    light_proto.obj_flags.value[2] = LIGHT_FUEL;
    light_proto.obj_flags.value[3] = LIGHT_ON;
    const int light_before_equip = world[0].light;
    obj_data* light = make_object(LEVER_VNUM, 0);
    ASSERT_TRUE(equip_char(&m_player, light, HOLD));
    ASSERT_EQ(light_before_equip, world[0].light);

    EXPECT_TRUE(Crash_rentsave(&m_player, 0));

    EXPECT_EQ(light_before_equip, world[0].light);
    EXPECT_TRUE(wears_nothing(&m_player));
    objects_json::ObjectSaveData saved;
    ASSERT_TRUE(read_player_object_file(saved));
    const objects_json::ObjectRecord* saved_light = find_saved_object_of(saved, LEVER_VNUM);
    ASSERT_NE(nullptr, saved_light);
    EXPECT_EQ(1, count_saved_objects_of(saved, LEVER_VNUM));
    EXPECT_EQ(LIGHT_ON, saved_light->values[3]);
}

// When opening the temporary rent file fails, Crash_rentsave returns false without mutating live
// state: rentable and unrentable worn/carried gear, keys, followers, worn light value[3], room
// light, and any pre-existing rent file remain intact, no .tmp file is left behind, the player is
// told storage failed, and SYSERR is logged.
TEST_F(QuietGearChangeTest, AFailedRentSaveLeavesAllGearFollowersLightsAndPriorFileIntact)
{
    constexpr int LIGHT_FUEL = 10;
    constexpr int LIGHT_ON = 5;

    // Pre-existing valid rent file on disk that must remain untouched when the next save fails.
    objects_json::ObjectSaveData prior_rent;
    prior_rent.rent.rentcode = RENT_RENTED;
    prior_rent.rent.gold = SAVED_GOLD;
    const objects_json::ObjectRecord bread_record = make_record(BREAD_VNUM, MAX_WEAR);
    prior_rent.objects.push_back(bread_record);
    ASSERT_TRUE(write_player_object_file(prior_rent));

    std::error_code error;
    const std::filesystem::path target_path = player_object_file();
    const std::filesystem::path temp_path(target_path.string() + ".tmp");
    ASSERT_TRUE(std::filesystem::create_directory(temp_path, error)) << error.message();

    obj_data* rentable_ring = make_object(RING_VNUM, 0);
    ASSERT_TRUE(equip_char(&m_player, rentable_ring, WEAR_FINGER_R));
    obj_data* norent_ring = make_poisonous_ring();
    SET_BIT(norent_ring->obj_flags.extra_flags, ITEM_NORENT);
    ASSERT_TRUE(equip_char(&m_player, norent_ring, WEAR_FINGER_L));
    obj_data* carried_stone = make_object(STONE_VNUM, 0);
    obj_to_char(carried_stone, &m_player);
    obj_data* carried_key = make_object(FLASK_VNUM, 0);
    carried_key->obj_flags.type_flag = ITEM_KEY;
    obj_to_char(carried_key, &m_player);

    obj_data& light_proto = prototype_for(LEVER_VNUM);
    light_proto.obj_flags.type_flag = ITEM_LIGHT;
    light_proto.obj_flags.wear_flags = ITEM_TAKE;
    light_proto.obj_flags.value[2] = LIGHT_FUEL;
    light_proto.obj_flags.value[3] = LIGHT_ON;
    const int light_before_equip = world[0].light;
    obj_data* light = make_object(LEVER_VNUM, 0);
    ASSERT_TRUE(equip_char(&m_player, light, WEAR_LIGHT));
    const int light_after_equip = world[0].light;
    ASSERT_EQ(light_before_equip + 1, light_after_equip);

    char_data* follower = make_mob("follower", 0);
    obj_data* sword = make_object(SWORD_VNUM, 0);
    ASSERT_TRUE(equip_char(follower, sword, WIELD));
    add_follower(follower, &m_player, FOLLOW_MOVE);
    m_player.tmpabilities.hit = LOW_HIT_POINTS;

    testing::internal::CaptureStderr();
    const bool result = Crash_rentsave(&m_player, 0);
    const std::string logged = testing::internal::GetCapturedStderr();

    EXPECT_FALSE(result);
    EXPECT_NE(std::string::npos, logged.find("SYSERR:")) << logged;
    EXPECT_EQ(1, count_in_output("Sorry, your belongings could not be stored right now."));
    EXPECT_EQ(LOW_HIT_POINTS, GET_HIT(&m_player));
    EXPECT_EQ(0, count_corpses_in_room());
    EXPECT_EQ(rentable_ring, m_player.equipment[WEAR_FINGER_R]);
    EXPECT_EQ(norent_ring, m_player.equipment[WEAR_FINGER_L]);
    EXPECT_TRUE(is_in_object_list(norent_ring));
    EXPECT_TRUE(is_in_object_list(carried_stone));
    EXPECT_TRUE(is_in_object_list(carried_key));
    EXPECT_EQ(light, m_player.equipment[WEAR_LIGHT]);
    EXPECT_EQ(LIGHT_ON, light->obj_flags.value[3]);
    EXPECT_EQ(light_after_equip, world[0].light);
    ASSERT_TRUE(is_in_game(follower));
    EXPECT_EQ(sword, follower->equipment[WIELD]);
    ASSERT_NE(nullptr, m_player.followers);
    EXPECT_EQ(follower, m_player.followers->follower);

    objects_json::ObjectSaveData still_on_disk;
    ASSERT_TRUE(read_player_object_file(still_on_disk));
    EXPECT_EQ(RENT_RENTED, still_on_disk.rent.rentcode);
    EXPECT_EQ(SAVED_GOLD, still_on_disk.rent.gold);
    EXPECT_EQ(1, count_saved_objects_of(still_on_disk, BREAD_VNUM));

    // Remove the blocking directory and verify a rename failure also leaves no .tmp file behind.
    std::filesystem::remove(temp_path, error);
    ASSERT_FALSE(error) << error.message();
    std::filesystem::remove(target_path, error);
    ASSERT_FALSE(error) << error.message();
    ASSERT_TRUE(std::filesystem::create_directory(target_path, error)) << error.message();

    testing::internal::CaptureStderr();
    const bool rename_failed_result = Crash_rentsave(&m_player, 0);
    const std::string rename_logged = testing::internal::GetCapturedStderr();

    EXPECT_FALSE(rename_failed_result);
    EXPECT_NE(std::string::npos, rename_logged.find("SYSERR:")) << rename_logged;
    error.clear();
    EXPECT_FALSE(std::filesystem::exists(temp_path, error));
    EXPECT_FALSE(error) << error.message();
    EXPECT_EQ(rentable_ring, m_player.equipment[WEAR_FINGER_R]);
    EXPECT_EQ(norent_ring, m_player.equipment[WEAR_FINGER_L]);
    EXPECT_EQ(LIGHT_ON, light->obj_flags.value[3]);
    EXPECT_EQ(light_after_equip, world[0].light);
    ASSERT_TRUE(is_in_game(follower));
}

// When receptionist() tries to rent and writing the .tmp rent file fails, the player stays in the
// inn with SPELL_FAME_WAR, worn/carried gear, and followers intact (nothing extracted or dumped on
// the room floor). Note: Crash_offer_rent rejects unrentable items before Crash_rentsave is called.
TEST_F(QuietGearChangeTest, AFailedReceptionistRentLeavesPlayerInInnWithFameWarAndGearIntact)
{
    std::error_code error;
    const std::filesystem::path target_path = player_object_file();
    const std::filesystem::path temp_path(target_path.string() + ".tmp");
    ASSERT_TRUE(std::filesystem::create_directory(temp_path, error)) << error.message();

    put_player_on_the_character_list();
    char_data* recep = read_mobile(FOLLOWER_PROTOTYPE, REAL);
    ASSERT_NE(nullptr, recep);
    char_to_room(recep, 0);
    int (*const saved_func)(char_data*, char_data*, int, char*, int, waiting_type*) = mob_index[FOLLOWER_PROTOTYPE].func;
    mob_index[FOLLOWER_PROTOTYPE].func = receptionist;

    obj_data* ring = make_object(RING_VNUM, 0);
    ASSERT_TRUE(equip_char(&m_player, ring, WEAR_FINGER_R));
    obj_data* stone = make_object(STONE_VNUM, 0);
    obj_to_char(stone, &m_player);

    char_data* follower = make_mob("follower", 0);
    add_follower(follower, &m_player, FOLLOW_MOVE);

    affected_type fame_war { };
    fame_war.type = SPELL_FAME_WAR;
    fame_war.duration = 5;
    affect_to_char(&m_player, &fame_war);
    ASSERT_NE(nullptr, affected_by_spell(&m_player, SPELL_FAME_WAR));

    char no_argument[1] = "";
    testing::internal::CaptureStderr();
    const int handled
        = receptionist(recep, &m_player, CMD_RENT, no_argument, SPECIAL_COMMAND, nullptr);
    const std::string logged = testing::internal::GetCapturedStderr();
    mob_index[FOLLOWER_PROTOTYPE].func = saved_func;

    EXPECT_EQ(TRUE, handled);
    EXPECT_NE(std::string::npos, logged.find("SYSERR:")) << logged;
    EXPECT_EQ(0, m_player.in_room);
    EXPECT_TRUE(is_in_game(&m_player));
    EXPECT_NE(nullptr, affected_by_spell(&m_player, SPELL_FAME_WAR));
    EXPECT_EQ(ring, m_player.equipment[WEAR_FINGER_R]);
    EXPECT_EQ(stone, m_player.carrying);
    EXPECT_EQ(nullptr, world[0].contents);
    ASSERT_TRUE(is_in_game(follower));
    ASSERT_NE(nullptr, m_player.followers);
    EXPECT_EQ(follower, m_player.followers->follower);
    EXPECT_EQ(1, count_in_output("Sorry, your belongings could not be stored right now."));
    EXPECT_EQ(0, count_in_output("helps you into your private chamber"));
}

// A player who asks to retire twice and whose rent save fails goes back to the inn unretired,
// keeping their gear and followers.
TEST_F(QuietGearChangeTest, AFailedRetirementRentLeavesThePlayerUnretiredInTheInn)
{
    constexpr long RETIREE_ID = 4242;
    std::error_code error;
    const std::filesystem::path target_path = player_object_file();
    const std::string temp_name = target_path.string() + ".tmp";
    const std::filesystem::path temp_path(temp_name);
    ASSERT_TRUE(std::filesystem::create_directory(temp_path, error)) << error.message();

    link_second_room();
    // gen_receptionist's first "rent retire" asks again only for an idnum other than its 0 default.
    m_player.specials2.idnum = RETIREE_ID;
    put_player_on_the_character_list();
    char_data* recep = read_mobile(FOLLOWER_PROTOTYPE, REAL);
    ASSERT_NE(nullptr, recep);
    char_to_room(recep, 0);
    obj_data* ring = make_object(RING_VNUM, 0);
    ASSERT_TRUE(equip_char(&m_player, ring, WEAR_FINGER_R));
    char_data* follower = make_mob("follower", 0);
    add_follower(follower, &m_player, FOLLOW_MOVE);

    const int saved_retirement_home_room = r_retirement_home_room;
    r_retirement_home_room = SECOND_ROOM;
    int (*const saved_func)(char_data*, char_data*, int, char*, int, waiting_type*) = mob_index[FOLLOWER_PROTOTYPE].func;
    mob_index[FOLLOWER_PROTOTYPE].func = receptionist;
    char first_retire_argument[] = "retire";
    char second_retire_argument[] = "retire";
    testing::internal::CaptureStderr();
    const int first_handled
        = receptionist(recep, &m_player, CMD_RENT, first_retire_argument, SPECIAL_COMMAND, nullptr);
    const bool asked_again = count_in_output("Repeat the request to make it final.") == 1;
    const int second_handled
        = receptionist(recep, &m_player, CMD_RENT, second_retire_argument, SPECIAL_COMMAND, nullptr);
    const std::string logged = testing::internal::GetCapturedStderr();
    mob_index[FOLLOWER_PROTOTYPE].func = saved_func;
    r_retirement_home_room = saved_retirement_home_room;

    EXPECT_EQ(TRUE, first_handled);
    EXPECT_TRUE(asked_again) << "the first \"rent retire\" must only ask to repeat the request";
    EXPECT_EQ(TRUE, second_handled);
    EXPECT_NE(std::string::npos, logged.find("SYSERR:")) << logged;
    EXPECT_EQ(1, count_in_output("Sorry, your belongings could not be stored right now."));
    EXPECT_FALSE(PLR_FLAGGED(&m_player, PLR_RETIRED)) << "a failed rent must not retire the player";
    EXPECT_EQ(0, m_player.specials2.retiredon);
    EXPECT_EQ(0, m_player.in_room) << "a failed retirement rent must return the player to the inn";
    EXPECT_TRUE(is_in_game(&m_player));
    EXPECT_EQ(ring, m_player.equipment[WEAR_FINGER_R]);
    ASSERT_TRUE(is_in_game(follower));
    ASSERT_NE(nullptr, m_player.followers);
    EXPECT_EQ(follower, m_player.followers->follower);
}
