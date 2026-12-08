/* ************************************************************************
 *   File: structs.h                                     Part of CircleMUD *
 *  Usage: header file for central structures and contstants               *
 *                                                                         *
 *  All rights reserved.  See license.doc for complete information.        *
 *                                                                         *
 *  Copyright (C) 1993 by the Trustees of the Johns Hopkins University     *
 *  CircleMUD is based on DikuMUD, Copyright (C) 1990, 1991.               *
 ************************************************************************ */

#ifndef STRUCTS_H
#define STRUCTS_H

#include <sys/types.h>

#include <stdio.h>

#include "color.h" /* For MAX_COLOR_FIELDS */
#include "platdef.h" /* For sh_int, ush_int, byte, etc. */

#include "protocol.h"
#include "world_clock.h"
#include <algorithm>
#include <assert.h>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#define MAX_ALIAS (30 + GET_LEVEL(ch) * 2)
const int constexpr MAX_SPIRITS = 90000;

const int constexpr ENE_TO_HIT = 1200;
const int constexpr BAREHANDED_DAMAGE = 2;
const int constexpr PRACS_PER_LEVEL = 3;
const int constexpr LEA_PRAC_FACTOR = 5;
const int constexpr LIGHT_WEAPON_WEIGHT_CUTOFF = 235;

const int constexpr PLAYER_RACE_MAX = 100;

const int constexpr INVALID_GUARDIAN = -1;
const int constexpr AGGRESSIVE_GUARDIAN = 0;
const int constexpr DEFENSIVE_GUARDIAN = 1;
const int constexpr MYSTIC_GUARDIAN = 2;

const int constexpr LEVEL_IMPL = 100;
const int constexpr LEVEL_GRGOD = 97;
const int constexpr LEVEL_AREAGOD = 95;
const int constexpr LEVEL_PERMIMM = 94;
const int constexpr LEVEL_GOD = 93;
const int constexpr LEVEL_IMMORT = 91;
const int constexpr LEVEL_MINIMM = LEVEL_IMMORT; /* The lowest immortal level */
const int constexpr LEVEL_MAX = 30;

const int constexpr LEVEL_FREEZE = LEVEL_PERMIMM;

const int constexpr NUM_OF_DIRS = 6;
const int constexpr PULSE_ZONE = 12;
const int constexpr PULSE_MOBILE = 24;
const int constexpr PULSE_VIOLENCE = 12;
const int constexpr PULSE_FAST_UPDATE = 12;
const int constexpr PULSE_MENTAL_FIGHT = 8;

const int constexpr MAX_CHARACTERS = 64000;
const int constexpr MAX_PCCHARACTERS = 32000;
const int constexpr SMALL_BUFSIZE = 512;
const int constexpr LARGE_BUFSIZE = 16384;
const int constexpr MAX_STRING_LENGTH = 8192;
const int constexpr MAX_INPUT_LENGTH = 255;
const int constexpr MAX_MESSAGES = 255;
const int constexpr MAX_ITEMS = 153;
const int constexpr MAX_RACES = 32;
const int constexpr MAX_BODYTYPES = 16;
const int constexpr MAX_BODYPARTS = 11;
const int constexpr MAX_RACE_NAME_LENGTH = 14;
const int constexpr MIN_NAME_LENGTH = 3;
const int constexpr MAX_NAME_LENGTH = 12;
const int constexpr MAX_PWD_LENGTH = 10; /* Used in char_file_u *DO*NOT*CHANGE* */
const int constexpr MAX_ACCOUNT_PASSWORD_LENGTH = 255;
const int constexpr HOST_LEN = 30; /* Used in char_file_u *DO*NOT*CHANGE* */
const int constexpr MAX_MAXBOARD = 22; /* the max number of boards ever -  */
/*   used in objsave                */

inline constexpr int MAX_ZONES = 500;

inline constexpr int BODYTYPE_ANIMAL = 2;

inline constexpr int MESS_ATTACKER = 1;
inline constexpr int MESS_VICTIM = 2;
inline constexpr int MESS_ROOM = 3;

const int constexpr SECS_PER_REAL_MIN = 60;
const int constexpr SECS_PER_REAL_HOUR = (60 * SECS_PER_REAL_MIN);
const int constexpr SECS_PER_REAL_DAY = (24 * SECS_PER_REAL_HOUR);
const int constexpr SECS_PER_REAL_YEAR = (365 * SECS_PER_REAL_DAY);

const int constexpr SECS_PER_MUD_HOUR = 60;
const int constexpr TICS_PER_SECOND = 4;
const int constexpr FAST_UPDATE_RATE = SECS_PER_MUD_HOUR * TICS_PER_SECOND / PULSE_FAST_UPDATE;

const int constexpr SECS_PER_MUD_DAY = (24 * SECS_PER_MUD_HOUR);
const int constexpr SECS_PER_MUD_MONTH = (30 * SECS_PER_MUD_DAY);
const int constexpr SECS_PER_MUD_YEAR = (12 * SECS_PER_MUD_MONTH);

inline constexpr int COPP_IN_GOLD = 1000;
inline constexpr int COPP_IN_SILV = 100;

inline constexpr int SMALL_WORLD_RADIUS = 10;

inline constexpr int WORLD_SIZE_X = 50;
inline constexpr int WORLD_SIZE_Y = 26;
inline constexpr int WORLD_AREA = ((WORLD_SIZE_X + 4) * (WORLD_SIZE_Y + 2));
/* The following defs are for obj_data  */

/* For 'type_flag' */

inline constexpr int ITEM_LIGHT = 1;
inline constexpr int ITEM_SCROLL = 2;
inline constexpr int ITEM_WAND = 3;
inline constexpr int ITEM_STAFF = 4;
inline constexpr int ITEM_WEAPON = 5;
inline constexpr int ITEM_FIREWEAPON = 6;
inline constexpr int ITEM_MISSILE = 7;
inline constexpr int ITEM_TREASURE = 8;
inline constexpr int ITEM_ARMOR = 9;
inline constexpr int ITEM_POTION = 10;
inline constexpr int ITEM_WORN = 11;
inline constexpr int ITEM_OTHER = 12;
inline constexpr int ITEM_TRASH = 13;
inline constexpr int ITEM_TRAP = 14;
inline constexpr int ITEM_CONTAINER = 15;
inline constexpr int ITEM_NOTE = 16;
inline constexpr int ITEM_DRINKCON = 17;
inline constexpr int ITEM_KEY = 18;
inline constexpr int ITEM_FOOD = 19;
inline constexpr int ITEM_MONEY = 20;
inline constexpr int ITEM_PEN = 21;
inline constexpr int ITEM_BOAT = 22;
inline constexpr int ITEM_FOUNTAIN = 23;
inline constexpr int ITEM_SHIELD = 24;
inline constexpr int ITEM_LEVER = 25;
inline constexpr int ITEM_KEYRING = 26;

/* For obj_flags.value[] of an ITEM_LIGHT */

// The value slot holding a light's hours of fuel left; negative never runs out.
constexpr int LIGHT_HOURS_REMAINING_FUEL_INDEX = 2;
// The value slot that is non-zero while a light is lit.
constexpr int LIGHT_IS_LIT_INDEX = 3;

/* Bitvector for item materials (used in shop.cc) */

// #define MATERIAL_USUAL_STUFF	(1 << 0)
inline constexpr int MATERIAL_CLOTH = (1 << 0);
inline constexpr int MATERIAL_LEATHER = (1 << 1);
inline constexpr int MATERIAL_CHAIN = (1 << 2);
inline constexpr int MATERIAL_METAL = (1 << 3);
inline constexpr int MATERIAL_WOOD = (1 << 4);
inline constexpr int MATERIAL_STONE = (1 << 5);
inline constexpr int MATERIAL_CRYSTAL = (1 << 6);
inline constexpr int MATERIAL_GOLD = (1 << 7);
inline constexpr int MATERIAL_SILVER = (1 << 8);
inline constexpr int MATERIAL_MITHRIL = (1 << 9);
inline constexpr int MATERIAL_FUR = (1 << 10);
inline constexpr int MATERIAL_GLASS = (1 << 11);

/* Bitvector For 'wear_flags' */

inline constexpr int ITEM_TAKE = 1;
inline constexpr int ITEM_WEAR_FINGER = 2;
inline constexpr int ITEM_WEAR_NECK = 4;
inline constexpr int ITEM_WEAR_BODY = 8;
inline constexpr int ITEM_WEAR_HEAD = 16;
inline constexpr int ITEM_WEAR_LEGS = 32;
inline constexpr int ITEM_WEAR_FEET = 64;
inline constexpr int ITEM_WEAR_HANDS = 128;
inline constexpr int ITEM_WEAR_ARMS = 256;
inline constexpr int ITEM_WEAR_SHIELD = 512;
inline constexpr int ITEM_WEAR_ABOUT = 1024;
inline constexpr int ITEM_WEAR_WAISTE = 2048;
inline constexpr int ITEM_WEAR_WRIST = 4096;
inline constexpr int ITEM_WIELD = 8192;
inline constexpr int ITEM_HOLD = 16384;
inline constexpr int ITEM_THROW = 32768;
inline constexpr int ITEM_WEAR_BACK = 65536;
inline constexpr int ITEM_WEAR_BELT = 131072;
/* UNUSED, CHECKS ONLY FOR ITEM_LIGHT #define ITEM_LIGHT_SOURCE  65536 */

/* Bitvector for 'extra_flags' */

inline constexpr int ITEM_GLOW = (1 << 0);
inline constexpr int ITEM_HUM = (1 << 1);
inline constexpr int ITEM_DARK = (1 << 2);
inline constexpr int ITEM_BREAKABLE = (1 << 3); /* was ITEM_LOCK - now used to indicate a breakable item */
inline constexpr int ITEM_EVIL = (1 << 4);
inline constexpr int ITEM_INVISIBLE = (1 << 5);
inline constexpr int ITEM_MAGIC = (1 << 6);
inline constexpr int ITEM_NODROP = (1 << 7);
inline constexpr int ITEM_BROKEN = (1 << 8); /* was ITEM_BLESS - now used to break keys etc */
inline constexpr int ITEM_ANTI_GOOD = (1 << 9); /* not usable by good people    */
inline constexpr int ITEM_ANTI_EVIL = (1 << 10); /* not usable by evil people    */
inline constexpr int ITEM_ANTI_NEUTRAL = (1 << 11); /* not usable by neutral people */
inline constexpr int ITEM_NORENT = (1 << 12); /* not allowed to rent the item */
inline constexpr int ITEM_NOINVIS = (1 << 14); /* not allowed to cast invis on */
inline constexpr int ITEM_WILLPOWER = (1 << 15); /* indicates a weapon which can damage a wraith */
inline constexpr int ITEM_IMM = (1 << 16);
inline constexpr int ITEM_HUMAN = (1 << 17);
inline constexpr int ITEM_DWARF = (1 << 18);
inline constexpr int ITEM_WOODELF = (1 << 19);
inline constexpr int ITEM_HOBBIT = (1 << 20);
inline constexpr int ITEM_BEORNING = (1 << 21);
inline constexpr int ITEM_URUK = (1 << 22);
inline constexpr int ITEM_ORC = (1 << 23);
inline constexpr int ITEM_MOBORC = (1 << 24);
inline constexpr int ITEM_MAGUS = (1 << 25);
inline constexpr int ITEM_OLOGHAI = (1 << 26);
inline constexpr int ITEM_HARADRIM = (1 << 27);
inline constexpr int ITEM_STAY_ZONE = (1 << 28);

/* Some different kind of liquids */
inline constexpr int LIQ_WATER = 0;
inline constexpr int LIQ_BEER = 1;
inline constexpr int LIQ_WINE = 2;
inline constexpr int LIQ_ALE = 3;
inline constexpr int LIQ_DARKALE = 4;
inline constexpr int LIQ_WHISKY = 5;
inline constexpr int LIQ_LEMONADE = 6;
inline constexpr int LIQ_FIREBRT = 7;
inline constexpr int LIQ_LOCALSPC = 8;
inline constexpr int LIQ_SLIME = 9;
inline constexpr int LIQ_MILK = 10;
inline constexpr int LIQ_TEA = 11;
inline constexpr int LIQ_COFFE = 12;
inline constexpr int LIQ_BLOOD = 13;
inline constexpr int LIQ_SALTWATER = 14;
inline constexpr int LIQ_CLEARWATER = 15;

/* for containers  - value[1] */

inline constexpr int CONT_CLOSEABLE = 1;
inline constexpr int CONT_PICKPROOF = 2;
inline constexpr int CONT_CLOSED = 4;
inline constexpr int CONT_LOCKED = 8;

typedef std::vector<struct char_data*> char_vector;
typedef char_vector::iterator char_iter;
typedef char_vector::const_iterator const_char_iter;

typedef std::set<struct char_data*> char_set;
typedef char_set::iterator char_set_iter;
typedef char_set::const_iterator const_char_set_iter;

// Outcome flags returned by combat damage/flee checks.
struct combat_result_struct {
    combat_result_struct()
        : wants_to_flee(false)
        , will_die(false) {};
    combat_result_struct(bool wimpy, bool dead)
        : wants_to_flee(wimpy)
        , will_die(dead) {};

    bool wants_to_flee; // True if the target hit wimpy threshold and wants to flee.
    bool will_die; // True if the blow is fatal.
};

namespace game_types {
// Weapon damage/skill category stored in obj_flags.value[3].
enum weapon_type {
    WT_UNUSED_1,
    WT_UNUSED_2,
    WT_WHIPPING,
    WT_SLASHING,
    WT_SLASHING_TWO,
    WT_FLAILING,
    WT_BLUDGEONING,
    WT_BLUDGEONING_TWO,
    WT_CLEAVING,
    WT_CLEAVING_TWO,
    WT_STABBING,
    WT_PIERCING,
    WT_SMITING,
    WT_BOW,
    WT_CROSSBOW,
    WT_COUNT,
};

// Returns the display name for weapon_type (defined in object_utils.cpp).
// Bug: indexes weapon_types[type] without bounds-checking type.
const char* get_weapon_name(weapon_type type);
} // namespace game_types

/* 0 ("setfree off") makes RELEASE and free_obj keep what they would free. Object text an object
 * lets go of through set_text is freed anyway, as is the shape editor's working object, though not
 * the text that object holds, which goes through RELEASE. */
#ifdef CONSTANTSMARK
int global_release_flag = 1;
#else
extern int global_release_flag;
#endif

struct char_data;
struct obj_data;
struct room_data;

/* possible targets for commands */
inline constexpr int TAR_IGNORE = (1 << 0);
inline constexpr int TAR_CHAR_ROOM = (1 << 1);
inline constexpr int TAR_CHAR_WORLD = (1 << 2);
inline constexpr int TAR_SELF = (1 << 3);
inline constexpr int TAR_FIGHT_VICT = (1 << 4);
inline constexpr int TAR_SELF_ONLY = (1 << 5);
inline constexpr int TAR_SELF_NONO = (1 << 6); /*Only a check, use with ei. TAR_CHAR_ROOM */
inline constexpr int TAR_OBJ_INV = (1 << 7);
inline constexpr int TAR_OBJ_ROOM = (1 << 8);
inline constexpr int TAR_OBJ_WORLD = (1 << 9);
inline constexpr int TAR_OBJ_EQUIP = (1 << 10);
inline constexpr int TAR_NONE_OK = (1 << 11);
inline constexpr int TAR_DIR_NAME = (1 << 12);
inline constexpr int TAR_DIR_WAY = (1 << 13);
inline constexpr int TAR_DIRECTION = (TAR_DIR_NAME | TAR_DIR_WAY);
inline constexpr int TAR_TEXT = (1 << 14);
inline constexpr int TAR_TEXT_ALL = (1 << 15);
inline constexpr int TAR_ALL = (1 << 16);
inline constexpr int TAR_GOLD = (1 << 17);
inline constexpr int TAR_IN = (1 << 18);
inline constexpr int TAR_VALUE = (1 << 19);
inline constexpr int TAR_DARK_OK = (1 << 20);
inline constexpr int TAR_IN_OTHER = (1 << 21);

/* dark_okay means, darkness is not counted against visibility */
/* tar_in_other is for "get meat sack", "steal sack wolf"      */
/* both are additional flags, to work with other target options*/

/* values for target_data... what is in the union, really */

inline constexpr int TARGET_NONE = 0;
inline constexpr int TARGET_CHAR = 1;
inline constexpr int TARGET_OBJ = 2;
inline constexpr int TARGET_ROOM = 3;
inline constexpr int TARGET_TEXT = 4;
inline constexpr int TARGET_GOLD = 5;
inline constexpr int TARGET_DIR = 6;
inline constexpr int TARGET_IN = 7;
inline constexpr int TARGET_ALL = 8;
inline constexpr int TARGET_VALUE = 9;
inline constexpr int TARGET_OTHER = 10;
inline constexpr int TARGET_IGNORE = 11;

#define GET_TARGET_TEXT(t1) ((t1)->ptr.text->text)

// Discriminated target reference passed to delayed commands and special procedures.
struct target_data {
    signed char type; // Active union member tag (TARGET_*).
    union {
        struct char_data* ch;
        struct obj_data* obj;
        struct room_data* room;
        struct txt_block* text;
        void* other;
    } ptr; // Target pointer selected by type.
    int ch_num; // Character abs_number when type == TARGET_CHAR, or numeric payload.
    int choice; // TAR_* kind of target that matched when the argument was parsed.
    // Clears the target and returns any TARGET_TEXT block to the text pool.
    void cleanup();
    // Sets ptr.ch and ch_num together so special() never sees a mismatched character slot.
    void set_character(struct char_data* ch);
    void operator=(target_data t2);
    int operator==(target_data t2);

    target_data()
    {
        type = TARGET_NONE;
        ptr.other = 0;
        ch_num = 0;
        choice = 0;
    }
};

// Linked-list node for inspectable room/object extra descriptions.
struct extra_descr_data {
    char* keyword; // Space-separated lookup keywords for look/examine.
    char* description; // Description text displayed on match.
    struct extra_descr_data* next; // Next extra description in list.
};

inline constexpr int MAX_OBJ_AFFECT = 2; /* Used in OBJ_FILE_ELEM *DO*NOT*CHANGE* */
inline constexpr int OBJ_NOTIMER = -700; /*changed*/

// Pending delayed action state embedded in char_data::delay.
struct waiting_type {
    int wait_value; // Pulses remaining before execution (-1 until cleared externally).
    int cmd; // Command to execute after delay (0 = none, -1 = NPC special proc).
    int subcmd; // Subcommand or NPC special chain flag.
    int priority; // Delay priority (0 is lowest).

    int flg; // Command-specific flags.
    struct target_data targ1; // Primary delayed-command target.
    struct target_data targ2; // Secondary delayed-command target.
    struct char_data* next; // Next character in global waiting_list.
};

inline constexpr int WEAPON_POISON_DUR = 60;

// Core attributes, type-specific value[] slots, flags, and poison/skin metadata for an object.
struct obj_flag_data {
public:
    // Weapon/armor accessors over value[], level, weight (minimum 1), and material.
    int get_ob_coef() const { return value[0]; }
    int get_parry_coef() const { return value[1]; }
    int get_bulk() const { return value[2]; }
    game_types::weapon_type get_weapon_type() const { return game_types::weapon_type(value[3]); }
    int get_level() const { return level; }
    int get_weight() const { return std::max(weight, 1); }

    int get_base_damage_reduction() const { return value[1]; }

    bool is_cloth() const { return material == 1; }
    bool is_leather() const { return material == 2; }
    bool is_chain() const { return material == 3; }
    bool is_metal() const { return material == 4; }

    // Returns true if the object can be equipped.
    bool is_wearable() const;

    // Weapon poison accessors.
    bool is_weapon_poisoned() const { return poisoned; }
    int get_poison_duration() const { return poisondata[0]; }
    int get_poison_strength() const { return poisondata[1]; }
    int get_poison_multipler() const { return poisondata[2]; }

public:
    int value[5]; // Type-specific item values.
    byte type_flag; // Item type (ITEM_*).
    int wear_flags; // Bitmask of allowed wear slots (ITEM_TAKE / ITEM_WEAR_*).
    int extra_flags; // Bitmask of item properties (ITEM_GLOW, ITEM_MAGIC, etc.).
    int weight; // Item weight (raw; get_weight() clamps to >= 1).
    int cost; // Base sale value in copper.
    sh_int cost_per_day; // Rent cost per real day.
    int timer; // Decay countdown ticks (-1 = no decay).
    long bitvector; // Affect bits (AFF_*) granted while worn.
    ubyte level; // Item level.
    ubyte rarity; // Item rarity tier.
    signed char material; // Material index (1 cloth, 2 leather, 3 chain, 4 metal, etc.).
    sh_int butcher_item; // Object vnum yielded on butcher (0 = none, -1 = already butchered).
    int prog_number; // Special procedure/program number.
    int script_number; // Triggered script vnum (0 = none).
    // Prototype: 0 = never versioned, > 0 = active, < 0 = disabled (keeps last number).
    // Saved copy: version it was created or last refreshed from (see Crash_refresh_object).
    int version;
    // Skin base prototype vnum (0 = not a skin); skin_own holds SKIN_OWN_* bits (object_skins.h).
    int skin_base;
    ubyte skin_own;
    struct info_script* script_info; // Active script runtime state (protos.h), or null.
    bool poisoned; // True if weapon is coated with poison.
    int poisondata[5]; // Poison parameters: [0] duration, [1] strength, [2] multiplier.
};

/* Wraps the object_flag_data and exposes values that are used for weapons. */
struct weapon_flag_data {
    weapon_flag_data(obj_flag_data* data)
        : object_flag_data(data)
    {
        assert(data);
        assert(data->type_flag == ITEM_WEAPON);
    }

    int get_ob_coef() const { return object_flag_data->value[0]; }
    int get_parry_coef() const { return object_flag_data->value[1]; }
    int get_bulk() const { return object_flag_data->value[2]; }
    game_types::weapon_type get_weapon_type() const
    {
        return game_types::weapon_type(object_flag_data->value[3]);
    }

private:
    obj_flag_data* object_flag_data;
};

/* Used in OBJ_FILE_ELEM *DO*NOT*CHANGE* */
struct obj_affected_type {
    byte location; /* Which ability to change (APPLY_XXX) */
    int modifier; /* How much it changes by              */
};

/* An enchant a player cast on one object, recorded apart from the affect and flags it puts on
 * the object so a version refresh can put it back (refresh_object_to_prototype_version). */
struct obj_enchant_type {
    byte type; /* ENCHANT_XXX; ENCHANT_NONE marks an unused slot */
    byte align; /* ENCHANT_ALIGN_XXX: the caster's alignment     */
    sh_int amount; /* how much it adds                             */
};

inline constexpr int MAX_OBJ_ENCHANT = 4;

inline constexpr int ENCHANT_NONE = 0;
inline constexpr int ENCHANT_OB = 1; /* enchant weapon: APPLY_OB in the first affect, ITEM_MAGIC */

inline constexpr int ENCHANT_ALIGN_NEUTRAL = 0;
inline constexpr int ENCHANT_ALIGN_GOOD = 1; /* ITEM_ANTI_EVIL */
inline constexpr int ENCHANT_ALIGN_EVIL = 2; /* ITEM_ANTI_GOOD */

class object_text;

// Live item instance or prototype in the world.
struct obj_data {
public:
    // Convenience forwarders to obj_flags accessors and carried_by.
    int get_ob_coef() const { return obj_flags.get_ob_coef(); }
    int get_parry_coef() const { return obj_flags.get_parry_coef(); }
    int get_bulk() const { return obj_flags.get_bulk(); }
    game_types::weapon_type get_weapon_type() const { return obj_flags.get_weapon_type(); }
    int get_level() const { return obj_flags.get_level(); }
    int get_weight() const { return obj_flags.get_weight(); }

    int get_base_damage_reduction() const { return obj_flags.get_base_damage_reduction(); }

    const char_data* get_owner() const { return carried_by; }

    // Returns true if the object can be equipped.
    bool is_wearable() const { return obj_flags.is_wearable(); }

    // Returns true if the object is a quiver.
    bool is_quiver() const;

    // Returns true if the object is a keyring.
    bool is_keyring() const;

    // Returns true if the object can hold other items (container or keyring).
    bool holds_items() const;

    // Returns true if the weapon is a ranged weapon.
    bool is_ranged_weapon() const;

    // Shows `new_text` (object_text.h), which every change to an object's text goes through:
    // name, short_description, description, action_description and ex_description point into it,
    // or are all null for a null text. The text shown before is let go, and freed if no other
    // object shows it.
    void set_text(std::shared_ptr<const object_text> new_text);

    // The text this object shows and shares, or null when it shows none: also when its char*
    // fields were set by hand, and belong to whoever set them.
    const std::shared_ptr<const object_text>& shared_text() const { return text; }

public:
    int item_number; /* Where in data-base               */
    int in_room; /* In what room -1 when conta/carr  */

    struct obj_flag_data obj_flags; /* Object information               */
    struct obj_affected_type affected[MAX_OBJ_AFFECT]; /* Which abilities in PC to change  */
    struct obj_enchant_type enchants[MAX_OBJ_ENCHANT]; /* Enchants cast on this copy       */

    /* The text fields point into the text set_text gave the object and change only through
     * set_text; nothing writes through them. An object built by hand without a text, such as the
     * object editor's working copy, sets them itself and keeps what it sets (shared_text). */
    char* name; /* Title of object :get etc.        */
    char* description; /* When in room                     */
    char* short_description; /* when worn/carry/in cont.         */
    char* action_description; /* What to write when used          */
    struct extra_descr_data* ex_description; /* extra descriptions     */
    struct char_data* carried_by; /* Carried by :NULL in room/conta   */

    int owner; // Unused.
    struct obj_data* in_obj; // Enclosing container, or NULL if not inside an object.
    struct obj_data* contains; /* Contains objects                 */

    struct obj_data* next_content; /* For 'contains' lists             */
    struct obj_data* next; /* For the object list              */
    int touched; /* Has a PC touched this object?    */
    int loaded_by; /* idnum of immortal who loaded the object (else 0) */

private:
    // Keeps the text the char* fields point into alive while this object shows it. A copy shares
    // its prototype's; freeing the object lets go of it.
    std::shared_ptr<const object_text> text;
};

/* ======================================================================= */
/* The following defs are for room_data  */

inline constexpr int NOWHERE = -1; /* nil reference for room-database    */

/* Bitvector For 'room_flags' */

inline constexpr int DARK = (1 << 0);
inline constexpr int DEATH = (1 << 1);
inline constexpr int NO_MOB = (1 << 2);
inline constexpr int INDOORS = (1 << 3);
inline constexpr int NORIDE = (1 << 4);
inline constexpr int PERMAFFECT = (1 << 5);
inline constexpr int SHADOWY = (1 << 6);
inline constexpr int NO_MAGIC = (1 << 7);
inline constexpr int TUNNEL = (1 << 8);
inline constexpr int PRIVATE = (1 << 9);
inline constexpr int GODROOM = (1 << 10);
inline constexpr int BFS_MARK = (1 << 11);
inline constexpr int DRINK_WATER = (1 << 12);
inline constexpr int DRINK_POISON = (1 << 13);
inline constexpr int SECURITYROOM = (1 << 14);
inline constexpr int PEACEROOM = (1 << 15);
inline constexpr int NO_TELEPORT = (1 << 16);
inline constexpr int HIDE_VNUM = (1 << 17);

inline constexpr int BFS_ERROR = -1;
inline constexpr int BFS_ALREADY_THERE = -2;
inline constexpr int BFS_NO_PATH = -3;

/* For 'dir_option' */

inline constexpr int NORTH = 0;
inline constexpr int EAST = 1;
inline constexpr int SOUTH = 2;
inline constexpr int WEST = 3;
inline constexpr int UP = 4;
inline constexpr int DOWN = 5;

inline constexpr int EX_ISDOOR = 1;
inline constexpr int EX_CLOSED = 2;
inline constexpr int EX_LOCKED = 4;
inline constexpr int EX_NOFLEE = 8;
inline constexpr int EX_RSLOCKED = 16;
inline constexpr int EX_PICKPROOF = 32;
inline constexpr int EX_DOORISHEAVY = 64; /*changed*/
inline constexpr int EX_NOBREAK = 128; /*changed*/
inline constexpr int EX_NO_LOOK = 256; /*changed*/
inline constexpr int EX_ISHIDDEN = 512; /* for hidden exit*/
inline constexpr int EX_ISBROKEN = 1024;
inline constexpr int EX_NORIDE = 2048;
inline constexpr int EX_NOBLINK = 4096;
inline constexpr int EX_LEVER = 8192;
inline constexpr int EX_NOWALK = 16384;

/* For 'Sector types' */

inline constexpr int SECT_INSIDE = 0;
inline constexpr int SECT_CITY = 1;
inline constexpr int SECT_FIELD = 2;
inline constexpr int SECT_FOREST = 3;
inline constexpr int SECT_HILLS = 4;
inline constexpr int SECT_MOUNTAIN = 5;
inline constexpr int SECT_WATER_SWIM = 6;
inline constexpr int SECT_WATER_NOSWIM = 7;
inline constexpr int SECT_UNDERWATER = 8;
inline constexpr int SECT_ROAD = 9;
inline constexpr int SECT_CRACK = 10;
inline constexpr int SECT_DENSE_FOREST = 11;
inline constexpr int SECT_SWAMP = 12;

// One directional exit from a room.
struct room_direction_data {
    char* general_description; /* When look DIR.                  */

    char* keyword; /* for open/close                  */

    ubyte exit_width; /* 1-6, default should be 4 */
    int exit_info; /* Exit info    changed from sh_int                   */
    int key; /* Key's number (-1 for no key)    */
    int to_room; /* Where direction leeds (NOWHERE) */
};

/* ========================= Structure for room ========================== */
inline constexpr int EXTENSION_START = 90000;
inline constexpr int EXTENSION_SIZE = 50;
inline constexpr int EXTENSION_ROOM_HEAD = 100000;

const int NUM_OF_BLOOD_TRAILS = 3;
inline constexpr int NUM_OF_TRACKS = 10;
struct room_data;

// Movement track entry stored in room_data::room_track[].
struct room_track_data {
    sh_int char_number; // Negative PC race ID or positive mob prototype rnum (0 = empty).
    byte data; // Encoded hour (data / 8) and direction (data & 7).
    sh_int condition; // Effective age/wear of the track in hours.

    room_track_data()
    {
        char_number = 0;
        data = 0;
        condition = 0;
    }
};

// Blood trail entry stored in room_data::bleed_track[] (same encoding as room_track_data).
struct room_bleed_data {
    sh_int char_number; // Negative PC race ID or positive mob prototype rnum (0 = empty).
    byte data; // Encoded hour (data / 8) and direction (data & 7).
    sh_int condition; // Effective age/wear of the blood trail in hours.

    room_bleed_data()
    {
        char_number = 0;
        data = 0;
        condition = 0;
    }
};

// Dynamically allocated chunk of EXTENSION_SIZE rooms appended beyond room_data::BASE_WORLD.
struct room_data_extension {
    room_data* extension_world; // Array of EXTENSION_SIZE rooms in this chunk.
    //  int extension_length;  use EXTENSION_SIZE instead
    room_data_extension* extension_next; // Next extension chunk, or null.

    room_data_extension();
    ~room_data_extension();
};

// World room node; the global `world` object also provides operator[] indexing into BASE_WORLD
// and dynamically added room_data_extension chunks.
struct room_data {
    static room_data* BASE_WORLD; // Contiguous boot-loaded room array.
    static int BASE_LENGTH; // Capacity of BASE_WORLD.
    static int TOTAL_LENGTH; // Total allocated room slots including extensions.
    static room_data_extension* BASE_EXTENSION; // Head of dynamic room extension list.

    int number; // Room virtual number (vnum).
    int zone; // Index into zone_table owning this room.
    byte level; // Room level metadata.
    int sector_type; // Terrain sector (SECT_*).
    char* name; // Short room title.
    char* description; // Full room description shown on look/entry.
    struct extra_descr_data* ex_description; // Inspectable extra descriptions.
    struct room_direction_data* dir_option[NUM_OF_DIRS]; // Exits by direction (null if none).
    struct room_track_data room_track[NUM_OF_TRACKS]; // Recent movement tracks.
    long room_flags; // Bitmask of room flags (DARK, DEATH, INDOORS, etc.).
    int alignment; // Room alignment metadata.
    byte light; // Count of active light sources in this room.

    byte bfs_dir; // First step direction recorded during graph.cpp BFS.
    room_data* bfs_next; // Intrusive queue link for graph.cpp BFS.

    // Optional room special procedure (see SPECIAL in interpre.h).
    int (*funct)(struct char_data*, struct char_data*, int, char*, int, waiting_type*);
    struct obj_data* contents; // Linked list of objects on the room floor.
    struct char_data* people; // Linked list of characters in this room.

    struct affected_type* affected; // Active room affects.

    struct room_bleed_data bleed_track[NUM_OF_BLOOD_TRAILS]; // Recent blood trails.

    room_data();

    // Returns the room at real index i (across BASE_WORLD or extension chunks).
    room_data& operator[](int i);

    // Allocates and initializes a new room in zone, returning its real index.
    int create_room(int zone);
    // Allocates BASE_WORLD for amount rooms at server boot.
    void create_bulk(int amount);
    // Despite its name, prints a message and deletes the static BASE_EXTENSION chain (leaving
    // the pointer dangling); frees nothing of this room. No callers.
    void delete_room();
    // Creates an exit in direction dir to real room index room (and reverse link if connect != 0).
    void create_exit(int dir, int room, char connect = 1);
};

/* ======================================================================== */

/* The following defs and structures are related to char_data   */

/* For 'equipment' */

inline constexpr int WEAR_LIGHT = 0;
inline constexpr int WEAR_FINGER_R = 1;
inline constexpr int WEAR_FINGER_L = 2;
inline constexpr int WEAR_NECK_1 = 3;
inline constexpr int WEAR_NECK_2 = 4;
inline constexpr int WEAR_BODY = 5;
inline constexpr int WEAR_HEAD = 6;
inline constexpr int WEAR_LEGS = 7;
inline constexpr int WEAR_FEET = 8;
inline constexpr int WEAR_HANDS = 9;
inline constexpr int WEAR_ARMS = 10;
inline constexpr int WEAR_SHIELD = 11;
inline constexpr int WEAR_ABOUT = 12;
inline constexpr int WEAR_WAISTE = 13;
inline constexpr int WEAR_WRIST_R = 14;
inline constexpr int WEAR_WRIST_L = 15;
inline constexpr int WIELD = 16;
inline constexpr int HOLD = 17;
inline constexpr int WEAR_BACK = 18;
inline constexpr int WEAR_BELT_1 = 19;
inline constexpr int WEAR_BELT_2 = 20;
inline constexpr int WEAR_BELT_3 = 21;
inline constexpr int WIELD_TWOHANDED = 22;

/* For 'char_payer_data' */

inline constexpr int MAX_TOUNGE = 3; /* Used in CHAR_FILE_U *DO*NOT*CHANGE* */
inline constexpr int MAX_SKILLS = 256; /* Used in CHAR_FILE_U *DO*NOT*CHANGE* */
inline constexpr int MAX_WEAR = 22;
inline constexpr int MAX_AFFECT = 32; /* Used in CHAR_FILE_U *DO*NOT*CHANGE* */

/* Predifined  conditions */
inline constexpr int DRUNK = 0;
inline constexpr int FULL = 1;
inline constexpr int THIRST = 2;

/* Bitvector for 'affected_by' */
inline constexpr int AFF_DETECT_HIDDEN = (1 << 0);
inline constexpr int AFF_INFRARED = (1 << 1);
inline constexpr int AFF_SNEAK = (1 << 2);
inline constexpr int AFF_HIDE = (1 << 3);
inline constexpr int AFF_DETECT_MAGIC = (1 << 4);
inline constexpr int AFF_CHARM = (1 << 5);
inline constexpr int AFF_CURSE = (1 << 6);
inline constexpr int AFF_SANCTUARY = (1 << 7);
inline constexpr int AFF_TWOHANDED = (1 << 8);
inline constexpr int AFF_INVISIBLE = (1 << 9);
inline constexpr int AFF_MOONVISION = (1 << 10);
inline constexpr int AFF_POISON = (1 << 11);
inline constexpr int AFF_SHIELD = (1 << 12);
inline constexpr int AFF_BREATHE = (1 << 13); // was paralysis - now indicates the ch can breathe whatever the room conditions
inline constexpr int AFF_UNUSED = (1 << 14); // unused affect
inline constexpr int AFF_CONFUSE = (1 << 15);
inline constexpr int AFF_SLEEP = (1 << 16);
inline constexpr int AFF_BASH = (1 << 17);
inline constexpr int AFF_FLYING = (1 << 18);
inline constexpr int AFF_DETECT_INVISIBLE = (1 << 19);
inline constexpr int AFF_FEAR = (1 << 20);
inline constexpr int AFF_BLIND = (1 << 21);
inline constexpr int AFF_FOLLOW = (1 << 22);
inline constexpr int AFF_SWIM = (1 << 23);
inline constexpr int AFF_HUNT = (1 << 24);
inline constexpr int AFF_EVASION = (1 << 25);
inline constexpr int AFF_WAITING = (1 << 26);
inline constexpr int AFF_WAITWHEEL = (1 << 27);
inline constexpr int AFF_CONCENTRATION = (1 << 29);
inline constexpr int AFF_HAZE = (1 << 30);
inline constexpr int AFF_HALLUCINATE = (1 << 31);

/* modifiers to char's abilities */

inline constexpr int APPLY_NONE = 0;
inline constexpr int APPLY_STR = 1;
inline constexpr int APPLY_DEX = 2;
inline constexpr int APPLY_INT = 3;
inline constexpr int APPLY_WILL = 4;
inline constexpr int APPLY_CON = 5;
inline constexpr int APPLY_LEA = 6;
inline constexpr int APPLY_PROF = 7;
inline constexpr int APPLY_LEVEL = 8;
inline constexpr int APPLY_AGE = 9;
inline constexpr int APPLY_CHAR_WEIGHT = 10;
inline constexpr int APPLY_CHAR_HEIGHT = 11;
inline constexpr int APPLY_MANA = 12;
inline constexpr int APPLY_HIT = 13;
inline constexpr int APPLY_MOVE = 14;
inline constexpr int APPLY_GOLD = 15;
inline constexpr int APPLY_EXP = 16;
inline constexpr int APPLY_DODGE = 17;
inline constexpr int APPLY_OB = 18;
inline constexpr int APPLY_DAMROLL = 19;
inline constexpr int APPLY_SAVING_SPELL = 20;
inline constexpr int APPLY_WILLPOWER = 21;
inline constexpr int APPLY_REGEN = 22;
inline constexpr int APPLY_VISION = 23;
inline constexpr int APPLY_SPEED = 24;
inline constexpr int APPLY_PERCEPTION = 25;
inline constexpr int APPLY_ARMOR = 26;
inline constexpr int APPLY_SPELL = 27;
inline constexpr int APPLY_BITVECTOR = 28;
inline constexpr int APPLY_MANA_REGEN = 29;
inline constexpr int APPLY_RESIST = 30;
inline constexpr int APPLY_VULN = 31;
inline constexpr int APPLY_MAUL = 32;
inline constexpr int APPLY_BEND = 33;

inline constexpr int APPLY_PK_MAGE = 34;
inline constexpr int APPLY_PK_MYSTIC = 35;
inline constexpr int APPLY_PK_RANGER = 36;
inline constexpr int APPLY_PK_WARRIOR = 37;

inline constexpr int APPLY_SPELL_PEN = 38;
inline constexpr int APPLY_SPELL_POW = 39;

inline constexpr int ROOMAFF_SPELL = 1;
inline constexpr int ROOMAFF_EXIT = 2;

#include "professions.h"

inline constexpr int LANG_BASIC = 0;
inline constexpr int LANG_ANIMAL = 121;
inline constexpr int LANG_HUMAN = 122;
inline constexpr int LANG_ORC = 123;

namespace game_types {
// Player class specialization IDs stored in char_prof_data::specialization (mirroring PLRSPEC_*).
enum player_specs {
    PS_None,
    PS_Fire,
    PS_Cold,
    PS_Regeneration,
    PS_Protection,
    PS_Animals,
    PS_Stealth,
    PS_WildFighting,
    PS_Teleportation,
    PS_Illusion,
    PS_Lightning,
    PS_Guardian,
    PS_HeavyFighting,
    PS_LightFighting,
    PS_Defender,
    PS_Archery,
    PS_Darkness,
    PS_Arcane,
    PS_WeaponMaster,
    PS_BattleMage,
    PS_Count,
};
}

/* Resistance / vulnerability ids. These index resistance_name[] and vulnerability_name[]
   and are what IS_RESISTANT / IS_VULNERABLE shift by. They are NOT the PLRSPEC_* spec ids:
   the two lists diverged, which is why skill_data carries this id explicitly. */
inline constexpr int RESIST_NONE = 0;
inline constexpr int RESIST_FIRE = 1;
inline constexpr int RESIST_COLD = 2;
inline constexpr int RESIST_REGN = 3;
inline constexpr int RESIST_PROT = 4;
inline constexpr int RESIST_PETS = 5;
inline constexpr int RESIST_STLH = 6;
inline constexpr int RESIST_PHYS = 7;
inline constexpr int RESIST_TELE = 8;
inline constexpr int RESIST_ILLU = 9;
inline constexpr int RESIST_LGHT = 10;
inline constexpr int RESIST_MIND = 11;
inline constexpr int RESIST_DARK = 12;
inline constexpr int RESIST_LFGT = 13;

inline constexpr int PLRSPEC_NONE = 0;
inline constexpr int PLRSPEC_FIRE = 1;
inline constexpr int PLRSPEC_COLD = 2;
inline constexpr int PLRSPEC_REGN = 3;
inline constexpr int PLRSPEC_PROT = 4;
inline constexpr int PLRSPEC_PETS = 5;
inline constexpr int PLRSPEC_STLH = 6;
inline constexpr int PLRSPEC_WILD = 7;
inline constexpr int PLRSPEC_TELE = 8;
inline constexpr int PLRSPEC_ILLU = 9;
inline constexpr int PLRSPEC_LGHT = 10;
inline constexpr int PLRSPEC_GRDN = 11;
inline constexpr int PLRSPEC_HFGT = 12;
inline constexpr int PLRSPEC_LFGT = 13;
inline constexpr int PLRSPEC_DFND = 14;
inline constexpr int PLRSPEC_ARCH = 15;
inline constexpr int PLRSPEC_DARK = 16;
inline constexpr int PLRSPEC_ARCANE = 17;
inline constexpr int PLRSPEC_WMSR = 18;
inline constexpr int PLRSPEC_BTLEMS = 19;

/* Races for PCS */
const int constexpr RACE_GOD = 0;
const int constexpr RACE_HUMAN = 1;
const int constexpr RACE_DWARF = 2;
const int constexpr RACE_WOOD = 3;
const int constexpr RACE_HOBBIT = 4;
const int constexpr RACE_HIGH = 5;
const int constexpr RACE_BEORNING = 6;
const int constexpr RACE_URUK = 11;
const int constexpr RACE_ORC = 13;
const int constexpr RACE_MAGUS = 15;
const int constexpr RACE_OLOGHAI = 17;
const int constexpr RACE_HARADRIM = 18;

/* Races used for NPCs */
inline constexpr int RACE_EASTERLING = 14;
inline constexpr int RACE_HARAD = 12;
inline constexpr int RACE_UNDEAD = 16;
inline constexpr int RACE_TROLL = 20;

#define localtime(x) localtime((time_t*)x)
#ifndef CONSTANTSMARK
extern char* pc_races[];
extern char* pc_race_types[];
extern char* pc_race_keywords[];
extern char* pc_star_types[];
extern char* pc_named_star_types[];
#endif

/* sex */
inline constexpr int SEX_NEUTRAL = 0;
inline constexpr int SEX_MALE = 1;
inline constexpr int SEX_FEMALE = 2;

/* positions */
inline constexpr int POSITION_DEAD = 0;
inline constexpr int POSITION_SHAPING = 1;
inline constexpr int POSITION_INCAP = 2;
inline constexpr int POSITION_STUNNED = 3;
inline constexpr int POSITION_SLEEPING = 4;
inline constexpr int POSITION_RESTING = 5;
inline constexpr int POSITION_SITTING = 6;
inline constexpr int POSITION_FIGHTING = 7;
inline constexpr int POSITION_STANDING = 8;

/* for mobile actions: specials.act */
inline constexpr int MOB_VOID = 0; /* for special uses only */
inline constexpr int MOB_SPEC = (1 << 0); /* spec-proc to be called if exist   */
inline constexpr int MOB_SENTINEL = (1 << 1); /* this mobile not to be moved       */
inline constexpr int MOB_SCAVENGER = (1 << 2); /* pick up stuff lying around        */
inline constexpr int MOB_ISNPC = (1 << 3); /* This bit is set for use with IS_NPC()*/
inline constexpr int MOB_NOBASH = (1 << 4); /* Set if a thief should NOT be killed  */
inline constexpr int MOB_AGGRESSIVE = (1 << 5); /* Set if automatic attack on NPC's     */
inline constexpr int MOB_STAY_ZONE = (1 << 6); /* MOB Must stay inside its own zone    */
inline constexpr int MOB_WIMPY = (1 << 7); /* MOB Will flee when injured, and if   */
/* aggressive only attack sleeping players*/
inline constexpr int MOB_STAY_TYPE = (1 << 8); /* MOB will move in rooms of the same type*/
inline constexpr int MOB_MOUNT = (1 << 9); /* MOB can be ridden	*/
inline constexpr int MOB_CAN_SWIM = (1 << 10); /* MOB doesn't need a boat to swim. If GATEKEEPER, he wont' respond to knock/say */
inline constexpr int MOB_MEMORY = (1 << 11); /* remember attackers if struck first */
inline constexpr int MOB_HELPER = (1 << 12); /* attack chars attacking a PC in room */
inline constexpr int MOB_AGGRESSIVE_EVIL = (1 << 13);
inline constexpr int MOB_AGGRESSIVE_NEUTRAL = (1 << 14);
inline constexpr int MOB_AGGRESSIVE_GOOD = (1 << 15);
inline constexpr int MOB_BODYGUARD = (1 << 16); /* rescues his master, if any */
inline constexpr int MOB_SHADOW = (1 << 17); /* a ghost, a spirit, all that stuff */
inline constexpr int MOB_SWITCHING = (1 << 18); /* is stupid - won't switch opponents */
inline constexpr int MOB_NORECALC = (1 << 19);
inline constexpr int MOB_FAST = (1 << 20); /* will mob_act when somebody enters... */
inline constexpr int MOB_PET = (1 << 21); /* pet of a player */
inline constexpr int MOB_HUNTER = (1 << 22); /* memory + hunts his enemies         */
inline constexpr int MOB_ORC_FRIEND = (1 << 23); /* can be recruited by common orcs */
inline constexpr int MOB_RACE_GUARD = (1 << 24); /* will not allow players of different race into the room */
inline constexpr int MOB_ASSISTANT = (1 << 25); /* will assist his master if his master is in combat */
inline constexpr int MOB_GUARDIAN = (1 << 26); /* flag for guardian mobs */

/* For players : specials.act */
inline constexpr int PLR_IS_NCHANGED = (1 << 1);
inline constexpr int PLR_FROZEN = (1 << 2);
inline constexpr int PLR_DONTSET = (1 << 3); /* Dont EVER set (ISNPC bit) */
inline constexpr int PLR_WRITING = (1 << 4);
inline constexpr int PLR_MAILING = (1 << 5);
inline constexpr int PLR_CRASH = (1 << 6);
inline constexpr int PLR_SITEOK = (1 << 7);
inline constexpr int PLR_NOSHOUT = (1 << 8);
inline constexpr int PLR_NOTITLE = (1 << 9);
inline constexpr int PLR_DELETED = (1 << 10);
inline constexpr int PLR_LOADROOM = (1 << 11);
inline constexpr int PLR_NOWIZLIST = (1 << 12);
inline constexpr int PLR_NODELETE = (1 << 13);
inline constexpr int PLR_INVSTART = (1 << 14);
inline constexpr int PLR_RETIRED = (1 << 15);
inline constexpr int PLR_SHAPING = (1 << 16);
inline constexpr int PLR_WR_FINISH = (1 << 17);
inline constexpr int PLR_ISSHADOW = (1 << 18);
inline constexpr int PLR_ISAFK = (1 << 19);
inline constexpr int PLR_INCOGNITO = (1 << 20);
inline constexpr int PLR_WAS_KITTED = (1 << 21);

/* for players: preference bits */
inline constexpr int PRF_BRIEF = (1 << 0);
inline constexpr int PRF_COMPACT = (1 << 1);
inline constexpr int PRF_NARRATE = (1 << 2);
inline constexpr int PRF_NOTELL = (1 << 3);
inline constexpr int PRF_MENTAL = (1 << 4);
inline constexpr int PRF_SWIM = (1 << 5);
inline constexpr int PRF_NOTHING2 = (1 << 6);
inline constexpr int PRF_PROMPT = (1 << 7);
inline constexpr int PRF_DISPTEXT = (1 << 8);
inline constexpr int PRF_NOHASSLE = (1 << 9);
// One of the two bits that hold the MSDP mode; see msdp_mode_of (msdp_mode.h).
inline constexpr int PRF_MSDP_STANDARD = (1 << 10);
inline constexpr int PRF_SUMMONABLE = (1 << 11);
inline constexpr int PRF_ECHO = (1 << 12);
inline constexpr int PRF_HOLYLIGHT = (1 << 13);
inline constexpr int PRF_COLOR = (1 << 14);
inline constexpr int PRF_SING = (1 << 15);
inline constexpr int PRF_WIZ = (1 << 16);
inline constexpr int PRF_LOG1 = (1 << 17);
inline constexpr int PRF_LOG2 = (1 << 18);
inline constexpr int PRF_LOG3 = (1 << 19);
inline constexpr int PRF_CHAT = (1 << 20);
// MSDP sends ROOM's EXITS as an array of room numbers instead of a direction-to-room table.
inline constexpr int PRF_LEGACY_EXITS = (1 << 21);
inline constexpr int PRF_ROOMFLAGS = (1 << 22);
inline constexpr int PRF_SPAM = (1 << 23);
// One of the two bits that hold the MSDP mode; see msdp_mode_of (msdp_mode.h).
inline constexpr int PRF_MSDP = (1 << 24);
inline constexpr int PRF_WRAP = (1 << 25);
inline constexpr int PRF_LATIN1 = (1 << 26);
inline constexpr int PRF_SPINNER = (1 << 27);
inline constexpr int PRF_INV_SORT1 = (1 << 28);
inline constexpr int PRF_INV_SORT2 = (1 << 29);
inline constexpr int PRF_ADVANCED_VIEW = (1 << 30);
inline constexpr int PRF_ADVANCED_PROMPT = (1 << 31);

// Player Preferred Config (PPC): account-shared display/output preference bits (see
// docs/superpowers/specs/2026-09-05-account-level-player-preferred-config-design.md).
// Single mask for every apply, read, and compare against the account so no other bit is touched.
inline constexpr int PPC_PRF_MASK = (PRF_PROMPT | PRF_ADVANCED_PROMPT | PRF_ADVANCED_VIEW
    | PRF_BRIEF | PRF_COMPACT | PRF_SPAM | PRF_WRAP | PRF_ECHO | PRF_MSDP | PRF_MSDP_STANDARD
    | PRF_LATIN1 | PRF_SPINNER | PRF_INV_SORT1 | PRF_INV_SORT2 | PRF_COLOR | PRF_LEGACY_EXITS);

// Node in an NPC's remembered-attacker list (char_special_data::memory).
struct memory_rec {
    struct char_data* enemy; // Remembered attacker pointer (may be null if offline).
    int enemy_number; // Attacker's abs_number for liveness validation.
    long id; // Attacker's player idnum.
    struct memory_rec* next; // Next record in the memory pool or list.
    struct memory_rec* next_on_mob; // Next record on this mob's memory list.
};

/* This structure is purely intended to be an easy way to transfer */
/* and return information about time (real or mudwise).            */
struct time_info_data {
    byte hours, day, month, moon;
    sh_int year;
};

/* These data contain information about a players time data */
struct time_data {
    time_t birth; /* This represents the characters age                */
    time_t logon; /* Time of the last logon (used to calculate played) */
    int played; /* This is the total accumulated time played in secs */
};

// Core character identity, descriptions, race/sex/level, and body metadata.
struct char_player_data {
    char* name; /* PC / NPC s name (kill ...  )		*/
    char* short_descr; /* for 'actions'                        	*/
    char* long_descr; /* for 'look'.. Only here for testing   	*/
    char* description; /* Extra descriptions                   	*/
    char* title; /* PC / NPC s title                     	*/
    char* death_cry; /* NPC - message to give in death        */
    char* death_cry2; /* NPC - message to other rooms         */
    int corpse_num; /* what object to use as a corpse        */
    int race; /* PC /NPC's race                       	*/
    byte sex; /* PC / NPC s sex                       	*/
    byte bodytype; /* PC / NPC hit locations                */
    byte prof; /* PC s or NPC s prof                 	*/
    int level; /* PC / NPC s level                     	*/
    byte language; /* the lang he's presently speaking      */
    int hometown; /* PC s Hometown (zone)                 	*/
    byte talks[MAX_TOUNGE]; /* PC s Tounges 0 for NPC           	*/
    struct time_data time; /* PC s AGE in days                 	*/
    int weight; /* PC / NPC s weight                    	*/
    int height; /* PC / NPC s height                    	*/
    int ranking; /* PC / NPC s ranking in fame war */
};

// Core ability scores and HP/mana/move pools (serialized in char_file_u; changes may require
// serialization updates).
struct char_ability_data {
    signed char str; // Strength.
    signed char lea; // Learning.
    signed char intel; // Intelligence.
    signed char wil; // Willpower.
    signed char dex; // Dexterity.
    signed char con; // Constitution.
    //   ubyte spare1;      /* spare one, if we want to add one */
    //   ubyte spare2;      /* spare one, if we want to add one */
    //   ubyte spare3;      /* spare one, if we want to add one */
    //   ubyte spare4;      /* spare one, if we want to add one */
    /* in case of pwipe, we want some more spares here... */
    //   sh_int spirit;
    int hit; // Hit points (max in abilities, current in tmpabilities, base in constabilities).
    sh_int mana; // Mana points.
    sh_int move; // Movement points.
};

// Combat stats, currency, experience, regen bonuses, and spell stats (serialized in char_file_u;
// changes may require serialization updates).
struct char_point_data {

    ubyte bodypart_hit[MAX_BODYPARTS]; /* hit points of individual body parts */
    int gold; /* Money carried                           */
    int exp; /* The experience of the player            */
    int spirit; /* well, the spirit */
    int mana_regen = 0; /* bonus mana regen from gear/spells/etc.  can be negative */
    int health_regen = 0; /* bonus health regen from spells etc. */
    int move_regen = 0; /* bonus move regen from spells etc. */

    sh_int OB; /* OB in normal tactics   */
    sh_int damage; /*  damage in normal tactics */
    sh_int ENE_regen; /* Rate at which energy for hitting is regened*/
    sh_int parry; /* parry in normal tactics */
    sh_int dodge; /* dodge. all in this file are tactics independent.*/
    sh_int encumb; /* how encumbered a player is, affects casting and
                          dex skills */
    sh_int willpower; /* strength in mental fights */
    sh_int spell_pen; // Spell penetration bonus.
    sh_int spell_power; // Spell power bonus.
    // Returns spell_power.
    sh_int get_spell_power() const { return spell_power; };
    // Note: despite its name, adds bonus to spell_power. No callers.
    void set_spell_power(sh_int bonus) { spell_power += bonus; };
    // Returns spell_pen.
    sh_int get_spell_pen() const { return spell_pen; };
};

/* char_special_data's fields are fields which are needed while the game
   is running, but are not stored in the playerfile.  In other words,
   a struct of type char_special_data appears in char_data but NOT
   char_file_u.  If you want to add a piece of data which is automatically
   saved and loaded with the playerfile, add it to char_special2_data.
*/

struct char_special_data {
    struct char_data* fighting; /* Opponent                             */
    struct char_data* hunting; /* Hunting person..                     */

    long affected_by; /* Bitvector for spells/skills affected by */
    sh_int resistance; /* bitvector for resistances */
    sh_int vulnerability; /* bitvector for vulnerabilities */

    sh_int position; /* Standing or ...                         */
    sh_int default_pos; /* Default position for NPC                */

    int carry_weight; /* Carried weight                          */
    sh_int worn_weight; /* Worn weight :)                          */
    sh_int encumb_weight; /* weight for skill encumberance            */

    byte carry_items; /* Number of items carried                 */
    int timer; /* Timer for update                        */
    int was_in_room; /* storage of location for linkdead people */

    int ENERGY; /* current energy */
    sh_int current_parry; /*parry currently affected by 'parry split' */

    signed char last_direction; /* The last direction the monster went     */
    unsigned char walker_finished; /* walker mob: its path is complete (mob_walker.cpp); never saved */
    int attack_type; /* The Attack Type Bitvector for NPC's     */

    struct alias_list* alias; /* aliases, 0 for mobs */

    char* poofIn; /* Description on arrival of a god.	       */
    /* also a stack pointer for special mobs   */
    char* poofOut; /* Description upon a god's exit.	       */
    /* also a list pointer for special mobs    */
    int invis_level; /* level of invisibility		       */
    /* also a stack pointer for special mobs   */

    union {
        struct char_data* reply_ptr;
        int* prog_number; /* also a call list pointer for special mobs */
    } union1;

    int store_prog_number; /* in database, stores prog_numbers for mobiles,*/
    /* in the game, can be used for PCs as for   */
    /* mobiles with SPECIAL flag set */
    char* mob_options; /* mobs: options text for mob programs (prototype-owned, shared); 0 = none */
    struct info_script* script_info; /* Pointer to char_script (protos.h) */
    /* 0 if no script */
    int script_number; /* vnum of script */

    union {
        int reply_number;
        int* prog_point; /* and the call point list for that*/
    } union2;

    struct memory_rec* memory; /* List of attackers to remember */
    sh_int current_bodypart; /* The number of current bodypart */

    /* Never saved. A caller that must know a save worked clears both, calls
     * save_char / Crash_crashsave, and reads them: each is set only where its
     * file was really written. Nothing else looks at them. */
    bool saved_character_file;
    bool saved_object_file;

    ubyte tactics; /* combat tactics of a person */
    /* also, program pointer in call list for npc */

    int prompt_number; /* which prompt to use if PRF_DISPTEXT is set */
    /* for players, and difficulty_coof for mobs */

    int prompt_value; /* value to be inserted into text prompt */
    /* or zon_table index for NPC */
    int homezone; /* zone where it was loaded */
    int load_line; /* the line in zone that loaded the mob */
    int load_room; /* real room + 1 that line loaded the mob into; 0 if none */

    byte trophy_line; /* for mobs, 0-4 in each zone */

    int board_point[MAX_MAXBOARD]; /* pointers on the current messages */

    int null_speed; /*UPDATE* For temporary use, should be removed later*/
    int str_speed; /*UPDATE* For temporary use, should be removed later*/

    int butcher_item; /* virtual item to load when buther corpse, 0 if none*/

    int was_ambushed; // Remaining ambush-recovery penalty counter.
    int attacked_level; // Highest level of attackers (NPC only).
    byte hide_value; // Current hide strength (0 if not hidden).

    int mental_delay; // Remaining mental-combat delay ticks.
    int trap_number; /* used to determine #s in trap */
    char* recite_lines; /* A reciter's own copy of what it has left to read */
    ubyte shooting; /* shooting speed for archery spec*/
    ubyte casting; /*  casting speed for spell casters*/
};

/* defines for hide_flags */
inline constexpr int HIDING_WELL = 0x01;
inline constexpr int HIDING_SNUCK_IN = 0x04;

// Persistent character flags, conditions, and progression fields (serialized in char_file_u;
// changes may require serialization updates).
struct char_special2_data {
    long idnum; /* player's idnum			*/
    int load_room; /* Which room to place char in		*/
    int spells_to_learn; /* How many can you learn yet this level*/
    int alignment; /* +-1000 for alignments          */
    long act; /* act flag for NPC's; player flag for PC's */
    long pref; /* preference flags for PC's,
                                                racial agg/non-agg NPCs		*/
    int wimp_level; /* Below this # of hit points, flee! */
    byte freeze_level; /* Level of god who froze char, if any	*/
    int bad_pws; /* number of bad password attemps	*/
    /* also a call mask for special mobiles */
    int saving_throw; /* saving throw for new mobiles */
    int rawPerception; /* a raw value without any overrides applied. can be outside of the 0 to 100
                          range */
    int perception; /* perception changes between 0 and 100 */
    int conditions[3]; /* Drunk full etc.			*/

    int mini_level; // Current sub-level progress (100 per level).
    int max_mini_level; // Highest mini_level ever reached (gates HP gains).
    int morale; // Zone/character morale value.
    int owner; // Owner player idnum (if applicable).

    ubyte rerolls; // Number of stat rerolls used.
    int leg_encumb; // Leg encumbrance affecting movement and dodge.
    int rp_flag; // PC roleplay flag or NPC racial-behavior bitvector.
    int retiredon; // Unix timestamp of retirement (0 if not retired).
    int hide_flags; // Bitmask of HIDING_* flags.
    long will_teach; // Bitvector of races an NPC guildmaster will teach.
    int tactics; // Saved combat tactics stance.
    int shooting; // Saved archery shooting speed.
    int casting; // Saved spell casting speed.
    int two_handed; // Saved two-handed wield flag.
};

// Origin category for an affection_source record.
enum source_type {
    SOURCE_PLAYER,
    SOURCE_MOB,
    SOURCE_ROOM,
    SOURCE_ITEM,
    SOURCE_OTHER,
    SOURCE_INVALID,
};

// Identifies the entity that applied an affect.
struct affection_source {
    source_type type; // Kind of source entity.
    int source_id; // Source entity ID/vnum.
    void* source; // Raw pointer to the source entity.
};

// Active spell/skill affect node on a character or room (serialized in char_file_u; change with
// the utmost care).
struct affected_type {
    sh_int type; // Skill/spell ID (or ROOMAFF_* for room affects).

    int duration; // Remaining duration ticks (negative = permanent; see affect_is_permanent).
    char time_phase; // Fast-update phase when cast (set in affect_to_char / affect_to_room).

    sh_int modifier; // Numeric modifier for location.
    sh_int location; // Stat/apply target (APPLY_*) or spell ID for ROOMAFF_SPELL.
    long bitvector; // Affect bits (AFF_*) or room flags to set.
    sh_int counter; // Auxiliary counter (e.g. maul stacks or fame-war profession coeff).
    int effect_modifier = 0; // Percentage magnitude for resistances (0 = none).

    struct affected_type* next; // Next affect in the linked list.
};

// Returns true if duration is negative (never expired by affect_update; skipped on player save
// because permanent player affects are re-applied from worn items on login).
inline bool affect_is_permanent(int duration)
{
    return duration < 0;
}

// Linked-list node for a leader's followers (char_data::followers).
struct follow_type {
    int fol_number; // Follower's abs_number for liveness checks.
    struct char_data* follower; // Following character.
    struct follow_type* next; // Next follower in list.
};

// Mount and rider linkage embedded in char_data::mount_data.
struct mount_data_type {
    struct char_data* mount; // Mount being ridden (null if not riding).
    int mount_number; // Mount's abs_number for liveness checks.

    struct char_data* rider; // Head of rider list riding this character (null if unmounted).
    int rider_number; // Head rider's abs_number.

    struct char_data* next_rider; // Next rider sharing the same mount.
    int next_rider_number; // Next rider's abs_number.
};

inline constexpr int MAX_ALIAS_KEYWORD_LENGTH = 19;

// Linked-list node for a player's command aliases (char_special_data::alias).
struct alias_list {
    char keyword[MAX_ALIAS_KEYWORD_LENGTH + 1]; // Alias trigger keyword.
    char* command; // Expansion command string.
    struct alias_list* next; // Next alias in list.
};

// Player profession levels, coefficients, specialization, and color preferences (serialized).
struct char_prof_data {
    int prof_coof[MAX_PROFS + 1]; // Raw profession points (100 = 100%; square_root[0..170] index).
    int prof_level[MAX_PROFS + 1]; // Current level in each profession.
    long prof_exp[MAX_PROFS + 1]; // Accumulated profession experience.
    int specializations[5]; // Legacy specialization slots.

    // Legacy packed colours (3 bits per slot, first 10 slots); convert_old_colormask() copies
    // them into colors[].
    long color_mask;
    char colors[16]; // Legacy per-category ANSI color codes.
    color_slot_data color_settings[MAX_COLOR_FIELDS]; // Active per-category color settings.
    int specialization; // Active player_specs / PLRSPEC_* ID.
};

// Base interface for per-specialization runtime state owned by specialization_data.
struct specialization_info {
    virtual ~specialization_info() { }

    // Formats a player-facing summary of this specialization's effects and state.
    virtual std::string to_string(char_data& character) const = 0;
};

// Shared runtime state for mage specializations that support expose-elements targeting.
struct elemental_spec_data : public specialization_info {
    elemental_spec_data()
        : exposed_target(NULL)
        , spell_id(0)
    {
    }

    // Clears any active expose-elements target and spell mark.
    void reset()
    {
        exposed_target = NULL;
        spell_id = 0;
        exposed_target_freed = false;
    }

    // Target (if any) currently exposed to spell_id.
    char_data* exposed_target;
    int spell_id; // Skill/spell ID the target is exposed to (0 if none).
    // True once the exposed target has been freed; cleared and reported by clean_expose_elements().
    bool exposed_target_freed = false;

    virtual std::string to_string(char_data& character) const;

protected:
    // Appends the currently exposed target/spell line to message_writer if exposed_target != null.
    void report_exposed_data(std::ostringstream& message_writer) const;
};

// Runtime state and cast statistics for Cold mage specialization.
struct cold_spec_data : public elemental_spec_data {
public:
    cold_spec_data()
        : total_chill_ray_count(0)
        , successful_chill_ray_count(0)
        , failed_chill_ray_count(0)
        , total_chill_ray_damage(0)
        , total_cone_of_cold_count(0)
        , successful_cone_of_cold_count(0)
        , failed_cone_of_cold_count(0)
        , total_cone_of_cold_damage(0)
        , total_energy_sapped(0)
    {
    }

    // Records a landed chill ray hit and its damage.
    void on_chill_ray_success(int damage);
    // Records a saved/failed chill ray cast and its damage.
    void on_chill_ray_fail(int damage);

    // Records a landed cone of cold hit and its damage.
    void on_cone_of_cold_success(int damage);
    // Records a saved/failed cone of cold cast and its damage.
    void on_cone_of_cold_failed(int damage);

    // Accumulates energy sapped by chill effects.
    void on_chill_applied(int chill_amount);

    int get_chill_ray_count() const { return total_chill_ray_count; }
    int get_successful_chills() const { return successful_chill_ray_count; }
    int get_saved_chills() const { return failed_chill_ray_count; }
    // Returns successful_chill_ray_count / total_chill_ray_count.
    // Bug: divides by total_chill_ray_count without checking for zero.
    double get_chill_success_percentage() const
    {
        return double(successful_chill_ray_count) / double(total_chill_ray_count);
    }

    int get_cone_count() const { return total_cone_of_cold_count; }
    int get_successful_cones() const { return successful_cone_of_cold_count; }
    int get_saved_cones() const { return failed_cone_of_cold_count; }
    // Returns successful_cone_of_cold_count / total_cone_of_cold_count.
    // Bug: divides by total_cone_of_cold_count without checking for zero.
    double get_cone_success_percentage() const
    {
        return double(successful_cone_of_cold_count) / double(total_cone_of_cold_count);
    }

    long get_total_energy_sapped() const { return total_energy_sapped; }

    virtual std::string to_string(char_data& character) const;

private:
    /* Total number of chill rays cast. */
    int total_chill_ray_count;

    /* Successful chill ray casts. */
    int successful_chill_ray_count;

    /* Failed chill ray casts. */
    int failed_chill_ray_count;

    /* Total damage dealt by chill ray. */
    int total_chill_ray_damage;

    /* Total number of cone of cold casts. */
    int total_cone_of_cold_count;

    /* Successful cone of cold casts. */
    int successful_cone_of_cold_count;

    /* Failed cone of cold casts. */
    int failed_cone_of_cold_count;

    /* Total damage from cone of cold. */
    int total_cone_of_cold_damage;

    /* Total energy sapped from the target. */
    long total_energy_sapped;
};

// Runtime state for Fire mage specialization.
struct fire_spec_data : public elemental_spec_data {
    virtual std::string to_string(char_data& character) const;
};

// Runtime state for Lightning mage specialization.
struct lightning_spec_data : public elemental_spec_data {
    virtual std::string to_string(char_data& character) const;
};

// Runtime state for Darkness mage specialization.
struct darkness_spec_data : public elemental_spec_data {
    virtual std::string to_string(char_data& character) const;
};

// Runtime state for Arcane mage specialization.
struct arcane_spec_data : public elemental_spec_data {
    virtual std::string to_string(char_data& character) const;
};

// Runtime state for Defender warrior specialization (block cooldown and absorbed damage).
struct defender_data : public specialization_info {
    defender_data()
        : last_block_time(0)
        , next_block_available(0)
        , is_blocking(false)
        , blocked_damage(0) {};

    // Last timestamp the player used the "block" command.
    time_t last_block_time;

    // Earliest timestamp "block" may be used again.
    time_t next_block_available;

    // True while actively blocking.
    bool is_blocking;

    void add_blocked_damage(int damage) { blocked_damage += damage; }
    unsigned int get_total_blocked_damage() { return blocked_damage; }

    virtual std::string to_string(char_data& character) const;

private:
    // Total damage blocked this session.
    unsigned int blocked_damage;
};

// Runtime state for Battle Mage specialization (exposes targets via dark bolt or firebolt).
struct battle_mage_spec_data : public elemental_spec_data {
    virtual std::string to_string(char_data& character) const;
};

// Runtime state for Wild Fighting warrior specialization (frenzy and rush damage).
struct wild_fighting_data : public specialization_info {
    wild_fighting_data()
        : is_frenzying(false)
        , rush_forward_damage(0) {};

    // True while in frenzy.
    bool is_frenzying;

    // Returns the energy regeneration multiplier for current_hp / max_hp.
    double get_eneregy_regen_multiplier(int current_hp, int max_hp);

    // Returns the damage multiplier for current_hp / max_hp.
    double get_damage_multiplier(int current_hp, int max_hp);

    void add_rush_damage(int damage) { rush_forward_damage += damage; }
    unsigned int get_total_rush_damage() { return rush_forward_damage; }

    virtual std::string to_string(char_data& character) const;

private:
    // Total extra damage dealt via wild rush.
    unsigned int rush_forward_damage;
};

// Runtime state for Light Fighting warrior specialization (off-hand weapon and proc count).
struct light_fighting_data : public specialization_info {
    // Bug: leaves off_hand_weapon, off_hand_energy, and off_hand_energy_regen uninitialized.
    light_fighting_data()
        : light_fighting_extra_hits(0) {};

    // Weapon currently used in the off-hand.
    obj_data* off_hand_weapon;

    // Current attack energy of the off-hand.
    sh_int off_hand_energy;

    // Energy regeneration rate for the off-hand.
    sh_int off_hand_energy_regen;

    void add_light_fighting_proc() { ++light_fighting_extra_hits; }
    unsigned int get_total_light_fighting_procs() { return light_fighting_extra_hits; }

    virtual std::string to_string(char_data& character) const;

private:
    // Total extra hits triggered by light fighting.
    unsigned int light_fighting_extra_hits;
};

// Runtime state for Heavy Fighting warrior specialization.
struct heavy_fighting_data : public specialization_info {
    heavy_fighting_data()
        : heavy_fighting_damage(0) {};

    void add_heavy_fighting_damage(int damage) { heavy_fighting_damage += damage; }
    unsigned int get_total_heavy_fighting_damage() { return heavy_fighting_damage; }

    virtual std::string to_string(char_data& character) const;

private:
    // Total extra damage added by heavy fighting.
    unsigned int heavy_fighting_damage;
};

// Owning wrapper for a character's active specialization_info instance.
struct specialization_data {
    specialization_data()
        : current_spec_info(NULL)
        , current_spec(game_types::PS_None) {};

    ~specialization_data() { reset(); }

    // Deletes current_spec_info and resets current_spec to PS_None.
    void reset();

    // Rebuilds current_spec_info to match utils::get_specialization(character).
    void set(char_data& character);

    specialization_info* current_spec_info; // Owned runtime state for current_spec, or NULL.

    // Returns true if current_spec is one of the elemental or battle-mage specializations.
    bool is_mage_spec() const
    {
        if (current_spec == game_types::PS_None)
            return false;

        return current_spec == game_types::PS_Darkness || current_spec == game_types::PS_Arcane || current_spec == game_types::PS_Fire || current_spec == game_types::PS_Cold || current_spec == game_types::PS_Lightning || current_spec == game_types::PS_BattleMage;
    }

    // Returns current_spec_info as elemental_spec_data* for mage specs, or NULL otherwise.
    elemental_spec_data* get_mage_spec() const
    {
        if (is_mage_spec()) {
            return dynamic_cast<elemental_spec_data*>(current_spec_info);
        }

        return NULL;
    }

    // Returns the active player_specs enum value.
    game_types::player_specs get_current_spec() const { return current_spec; }
    // Formats a player-facing description of the active specialization.
    std::string to_string(char_data& character) const;

private:
    game_types::player_specs current_spec;
};

// Skill practice and computed knowledge arrays for a player character.
struct player_skill_data {
    byte skills[MAX_SKILLS]; // Practice sessions spent per skill.
    byte knowledge[MAX_SKILLS]; // Effective skill knowledge computed from skills[] at logon.
};

// Accumulates hit count, total damage, and peak single-hit damage for one damage bucket.
class damage_details {
public:
    damage_details()
        : total_damage(0)
        , instance_count(0)
        , largest_damage(0)
    {
    }

    virtual ~damage_details() { }

    // Records one damage instance of amount damage.
    void add_damage(int damage)
    {
        total_damage += damage;
        instance_count++;
        largest_damage = std::max(largest_damage, damage);
    }

    // Returns total_damage / instance_count.
    // Bug: divides by instance_count without checking for zero.
    float get_average_damage() const
    {
        return static_cast<float>(total_damage) / static_cast<float>(instance_count);
    }

    int get_total_damage() const { return total_damage; }
    int get_instance_count() const { return instance_count; }
    int get_largest_damage() const { return largest_damage; }

    // Zeroes all accumulated damage counters.
    virtual void reset()
    {
        total_damage = 0;
        instance_count = 0;
        largest_damage = 0;
    }

private:
    int total_damage;
    int instance_count;
    int largest_damage;
};

// Per-character damage meter tracking damage_details keyed by skill/attack ID and combat time.
class player_damage_details {
public:
    player_damage_details()
        : damage_map()
        , elapsed_combat_seconds(0) {};

    // Records damage dealt under skill_id.
    void add_damage(int skill_id, int damage) { damage_map[skill_id].add_damage(damage); }
    // Adds delta seconds to elapsed_combat_seconds.
    void tick(float delta) { elapsed_combat_seconds += delta; }
    // Clears all recorded damage entries and resets elapsed_combat_seconds to 0.
    void reset()
    {
        damage_map.clear();
        elapsed_combat_seconds = 0;
    }

    // Formats a per-ability damage breakdown report for character.
    std::string get_damage_report(const char_data* character) const;

private:
    std::map<int, damage_details> damage_map;
    float elapsed_combat_seconds;
};

// Extends damage_details with elapsed combat duration for DPS reporting.
class timed_damage_details : public damage_details {
public:
    timed_damage_details()
        : damage_details()
        , elapsed_combat_seconds(0)
    {
    }
    virtual ~timed_damage_details() { }

    float get_combat_time() const { return elapsed_combat_seconds; }
    // Returns total damage divided by max(elapsed_combat_seconds, 0.5f).
    float get_dps() const
    {
        return static_cast<float>(get_total_damage()) / std::max(elapsed_combat_seconds, 0.5f);
    }
    // Adds delta seconds to elapsed_combat_seconds.
    void tick(float delta) { elapsed_combat_seconds += delta; }

    virtual void reset()
    {
        damage_details::reset();
        elapsed_combat_seconds = 0;
    }

private:
    float elapsed_combat_seconds;
};

// Per-group damage meter tracking timed_damage_details keyed by member char_data*.
class group_damaga_data {
public:
    group_damaga_data()
        : damage_map() {};

    // Records damage dealt by character.
    void add_damage(struct char_data* character, int damage)
    {
        damage_map[character].add_damage(damage);
    }
    // Adds elapsed_seconds of combat time for character.
    void track_time(struct char_data* character, float elapsed_seconds)
    {
        damage_map[character].tick(elapsed_seconds);
    }
    // Removes character's entry from damage_map.
    void remove(struct char_data* character) { damage_map.erase(character); }
    // Clears all member damage entries.
    void reset() { damage_map.clear(); }

    // Formats a per-member group damage breakdown report.
    std::string get_damage_report() const;

private:
    std::map<struct char_data*, timed_damage_details> damage_map;
};

// Active party/group container owning member list, PC count, and group damage meter.
class group_data {
public:
    // Creates a group led by in_leader (automatically adding in_leader as a member).
    group_data(struct char_data* in_leader)
        : leader(in_leader)
        , pc_count(0)
    {
        add_member(in_leader);
    };

    // Adds member to the group if not already present and sets member->group = this.
    void add_member(struct char_data* member);
    // Removes non-leader member from the group and clears member->group; returns false if leader
    // or absent.
    bool remove_member(struct char_data* member);

    // Records damage dealt by character in the group damage meter.
    void track_damage(struct char_data* character, int damage)
    {
        damage_report.add_damage(character, damage);
    }
    // Adds elapsed_seconds of combat time for character in the group damage meter.
    void track_combat_time(struct char_data* character, float elapsed_seconds);
    // Resets the group damage meter and notifies all members.
    void reset_damage();
    // Formats the group's damage report.
    std::string get_damage_report() const { return damage_report.get_damage_report(); }

    struct char_data* get_leader() const { return leader; }
    // Returns true if character is currently a member of this group.
    bool is_member(const struct char_data* character) const;
    bool is_leader(const struct char_data* character) const { return character == leader; }
    int get_pc_count() const { return pc_count; }

    // Appends all PC members currently in room_number to pc_vec.
    void get_pcs_in_room(char_vector& pc_vec, int room_number) const;
    size_t size() const { return members.size(); }
    char_iter begin() { return members.begin(); }
    char_iter end() { return members.end(); }
    const_char_iter begin() const { return members.begin(); }
    const_char_iter end() const { return members.end(); }
    struct char_data* at(size_t index) { return members.at(index); }
    bool contains(const char_data* character)
    {
        return std::find(members.begin(), members.end(), character) != members.end();
    }

private:
    struct char_data* leader;
    char_vector members;

    group_damaga_data damage_report;
    int pc_count;
};

// Runtime representation of a player character (PC) or mobile (NPC).
struct char_data {
public:
    // Current (tmpabilities) and base-max (abilities) stat accessors.
    int get_cur_str() const { return tmpabilities.str; }
    int get_cur_int() const { return tmpabilities.intel; }
    int get_cur_wil() const { return tmpabilities.wil; }
    int get_cur_dex() const { return tmpabilities.dex; }
    int get_cur_con() const { return tmpabilities.con; }
    int get_cur_lea() const { return tmpabilities.lea; }

    int get_max_str() const { return abilities.str; }
    int get_max_int() const { return abilities.intel; }
    int get_max_wil() const { return abilities.wil; }
    int get_max_dex() const { return abilities.dex; }
    int get_max_con() const { return abilities.con; }
    int get_max_lea() const { return abilities.lea; }

    // Returns player.level.
    int get_level() const { return player.level; }
    // Returns true if player.level >= LEVEL_MAX.
    bool is_legend() const { return player.level >= LEVEL_MAX; }
    // Returns min(player.level, LEVEL_MAX).
    int get_capped_level() const { return std::min(get_level(), LEVEL_MAX); }

    // Returns the leader of the character's group, or NULL if ungrouped.
    char_data* get_group_leader() const { return group ? group->get_leader() : NULL; }

    // Sums practice sessions spent across skills[0..MAX_SKILLS-1] (0 if skills is null).
    int get_spent_practice_count() const;
    // Computes total lifetime practice sessions earned from level, max LEA, and 10 free pracs.
    int get_max_practice_count() const;
    // Sets specials2.spells_to_learn = get_max_practice_count() - get_spent_practice_count().
    void update_available_practice_sessions();

    // Resets all known skills and practice sessions for a character.
    void reset_skills();

    // Returns true if affected != NULL.
    bool is_affected() const;

    // Returns points.dodge.
    int get_dodge() const { return points.dodge; }

public:
    int abs_number; /* bit number in the control array */
    int player_index; /* Index in player table */
    int nr; /* monster nr (pos in file)      */
    int in_room; /* Location                      */

    struct char_player_data player; /* Normal data                   */
    struct char_ability_data abilities; /* Max. Abilities                 */
    struct char_ability_data tmpabilities; /* Current abilities    */
    struct char_ability_data constabilities; /* Rolled abilities */
    struct char_point_data points; /* Points                        */
    struct char_special_data specials; /* Special playing constants      */
    struct char_special2_data specials2; /* Additional special constants  */
    struct char_prof_data* profs; /* prof cooficients */
    specialization_data extra_specialization_data; /* extra data used by some specializations */
    // The personal damage meter behind the `damage` report: null until the character first needs
    // one (see keeps_damage_meter in damage_meters.h), owned by the character and deleted by
    // free_char. A whole-character copy must not share it.
    player_damage_details* damage_details = nullptr;
    byte* skills; /* dynam. alloc. array of pracs spent                                         on
                     skills */
    byte* knowledge; /* array of knowledge, computed from
                                                                                        pracs spent
                        at logon */
    struct affected_type* affected; /* affected by what spells       */
    struct obj_data* equipment[MAX_WEAR]; /* Equipment array               */

    struct obj_data* carrying; /* Head of list                  */
    struct descriptor_data* desc; /* NULL for mobiles              */

    struct char_data* next_in_room; /* For room->people - list         */
    struct char_data* next; /* For either monster or ppl-list  */
    struct char_data* next_fighting; /* For fighting list               */
    struct char_data* next_fast_update; /* For fast-update list            */

    struct follow_type* followers; // List of characters following this one.
    struct char_data* master; // Character being followed (null if none).
    int master_number; // Master's abs_number for liveness checks.

    struct mount_data_type mount_data; // Mount and rider linkage.
    group_data* group; // Group this character belongs to (null if ungrouped).

    void* temp; // Active shaping-editor session pointer (see protos.h), or null.
    struct waiting_type delay; // Active delayed-command state.
    struct char_data* next_die; // Next character in death_waiting_list.
    int classpoints; // Character creation class points (interpre.cpp).
    int interrupt_count = 0; // Spell interrupt count for NPC casters.
    int interrupt_time = 0; // Countdown ticks until interrupt_count decrements.
    int debug_flag = 0; // Non-zero enables verbose immortal debug messages.

    // Runtime-only (never serialized): true once account PPC has been loaded into this character.
    // ppc_store_character_to_account() refuses to write until true so a character's stale
    // pre-login state cannot overwrite a sibling character's shared settings. clear_char()
    // memsets char_data, so this starts false regardless of login call ordering.
    bool ppc_account_loaded = false;

    // When this mobile entered the world, on the world timeline; its age is measured from here.
    // Set when an NPC is loaded and unused for players. Runtime only: it is never saved.
    WorldClock::time_point spawned_at {};
};

// Per-bodytype hit-location table defining body part names, hit weights, and armor slots.
struct race_bodypart_data {
    char* parts[MAX_BODYPARTS]; // Display names of each body part.
    sh_int percent[MAX_BODYPARTS]; // Hit probability weight per body part.
    sh_int bodyparts; // Number of active body parts in this table.
    ubyte armor_location[MAX_BODYPARTS]; // Corresponding WEAR_* equipment slot per part.
};

/* ======================================================================== */
/* ====================== Weather structures and defines ================== */
/* ======================================================================== */
/* How much light is in the land ? */
inline constexpr int SUN_DARK = 0;
inline constexpr int SUN_RISE = 1;
inline constexpr int SUN_LIGHT = 2;
inline constexpr int SUN_SET = 3;

/* And how is the sky ? */
inline constexpr int SKY_CLOUDLESS = 0;
inline constexpr int SKY_CLOUDY = 1;
inline constexpr int SKY_RAINING = 2;
inline constexpr int SKY_LIGHTNING = 3;
inline constexpr int SKY_SNOWING = 4;
inline constexpr int SKY_BLIZZARD = 5;

/* And the moon's condition? eight phases total (see weather.cc) */
inline constexpr int MOON_NEW = 0;
inline constexpr int MOON_QUART1 = 1;
inline constexpr int MOON_HALF1 = 2;
inline constexpr int MOON_QUART2 = 3;
inline constexpr int MOON_FULL = 4;
inline constexpr int MOON_QUART3 = 5;
inline constexpr int MOON_HALF2 = 6;
inline constexpr int MOON_QUART4 = 7;

/* What season is it? */
inline constexpr int SEASON_SPRING = 0;
inline constexpr int SEASON_SUMMER = 1;
inline constexpr int SEASON_AUTUMN = 2;
inline constexpr int SEASON_WINTER = 3;

// Global weather, sunlight, moonlight, and per-sector sky/snow state.
struct weather_data {
    int pressure; // Barometric pressure (mbar, 960..1040).
    int change; // Current pressure delta (-12..12).
    int sky[13]; // SKY_* condition per sector_type.
    int sunlight; // Current SUN_* lighting level.
    int moonlight; // Non-zero while the moon is up and visible (non-new).
    int moonphase; // Current MOON_* phase (0..7).
    int temperature[13]; // Per-sector temperature (currently unused).
    int snow[13]; // Accumulated snow ticks per sector_type.
};

/* ***********************************************************************
   File element for player file.  Changes here require changes in
   save/load code in the database.
*************************************************************************/
struct char_file_u {
    byte sex;
    byte prof;
    byte race;
    byte bodytype;
    byte level;
    byte language;
    int player_index; /* Index in player table */
    time_t birth; /* Time of birth of character     */
    int played; /* Number of secs played in total */

    int weight;
    int height;

    char title[80];
    sh_int hometown;
    char description[512];
    byte talks[MAX_TOUNGE];

    struct char_ability_data tmpabilities;
    struct char_ability_data constabilities;

    struct char_point_data points;

    byte skills[MAX_SKILLS];

    struct affected_type affected[MAX_AFFECT];

    struct char_special2_data specials2;
    struct char_prof_data profs;

    time_t last_logon; /* Time (in secs) of last logon */
    char host[HOST_LEN + 1]; /* host of last logon */

    /* char data */
    char name[MAX_NAME_LENGTH + 1];
    char pwd[MAX_PWD_LENGTH + 1];
};

// On-disk follower record in crash/rent files (objsave.cpp), written raw: changing its layout
// loses saved followers and equipment.
struct follower_file_elem {
    int fol_vnum; // Follower mobile vnum.
    int mount_vnum; // Mount mobile vnum (if applicable).
    int wimpy; // Saved wimpy threshold.
    int exp; // Saved follower experience.
    int flag_config; // Follower role tag (FOL_MOUNT/FOL_ORC_FRIEND/FOL_TAMED/FOL_GUARDIAN).
    int spare1; // Reserved spare slot.
    int spare2; // Reserved spare slot.
};

/* ************************************************************************
 *  file element for object file. BEWARE: Changing it will ruin rent files *
 ************************************************************************ */

constexpr const sh_int SENTINEL_ITEM_ID_VALUE = -17;
constexpr const sh_int DEPRECATED_ID_VALUE = -255;
// A record whose item_number_deprecated is VERSIONED_ID_VALUE is followed by one int, the object
// version (obj_flag_data::version). Only objects with a non-zero version are written this way, so a
// save holding no versioned objects is byte-for-byte what it was before versions existed.
constexpr const sh_int VERSIONED_ID_VALUE = -254;
// A record whose item_number_deprecated is ENCHANTED_ID_VALUE is followed by one obj_file_extra.
// Only objects carrying an enchant are written this way.
constexpr const sh_int ENCHANTED_ID_VALUE = -253;
struct obj_file_elem {

    sh_int item_number_deprecated; // this used to be the ID number, but it wasn't big enough.

    sh_int value[5];
    int extra_flags;
    int weight;
    int timer;
    long bitvector;
    struct obj_affected_type affected[MAX_OBJ_AFFECT];
    sh_int wear_pos;
    int loaded_by; // idnum of immortal who loaded object.  0 if loaded by a zone command etc.
    int item_number; // this used to be spare2, but we needed more item numbers.
};

// What a saved object carries beyond its obj_file_elem; all zero for a plain record.
struct obj_file_extra {
    int version; // obj_flag_data::version
    struct obj_enchant_type enchants[MAX_OBJ_ENCHANT];
};

inline constexpr int RENT_UNDEF = 0;
inline constexpr int RENT_CRASH = 1;
inline constexpr int RENT_RENTED = 2;
inline constexpr int RENT_CAMP = 3;
inline constexpr int RENT_FORCED = 4;
inline constexpr int RENT_TIMEDOUT = 5;
inline constexpr int RENT_QUIT = 6;

// Header record at the start of a player's crash/rent object file.
struct rent_info {
    int time; // Unix timestamp when the file was saved.
    int rentcode; // Save reason (RENT_*).
    int net_cost_per_hour; // Net rent cost per hour.
    int gold; // Gold snapshot at save time.
    int nitems; // Number of saved items.
    sh_int spare0;
    sh_int spare1;
    sh_int spare2;
    int spare3;
    int spare4;
    int spare5;
    int spare6;
    int spare7;
};

// Linked-list node holding a text line/buffer in a descriptor's input/output queues.
struct txt_block {
    char* text; // Owned C-string payload.
    struct txt_block* next; // Next block in queue or pool.
};

// FIFO queue of txt_block nodes.
struct txt_q {
    struct txt_block* head; // First queued block (null when empty).
    struct txt_block* tail; // Last queued block (null when empty).
};

/* modes of connectedness */

inline constexpr int CON_PLYNG = 0;
inline constexpr int CON_NME = 1;
inline constexpr int CON_NMECNF = 2;
inline constexpr int CON_PWDNRM = 3;
inline constexpr int CON_PWDGET = 4;
inline constexpr int CON_PWDCNF = 5;
inline constexpr int CON_QSEX = 6;
inline constexpr int CON_RMOTD = 7;
inline constexpr int CON_SLCT = 8;
inline constexpr int CON_EXDSCR = 9;
inline constexpr int CON_QPROF = 10;
inline constexpr int CON_LDEAD = 11;
inline constexpr int CON_PWDNQO = 12;
inline constexpr int CON_PWDNEW = 13;
inline constexpr int CON_PWDNCNF = 14;
inline constexpr int CON_CLOSE = 15;
inline constexpr int CON_DELCNF1 = 16;
inline constexpr int CON_DELCNF2 = 17;
inline constexpr int CON_QRACE = 18;
inline constexpr int CON_QOWN = 19;
inline constexpr int CON_QOWN2 = 20;
inline constexpr int CON_CREATE = 21;
inline constexpr int CON_CREATE2 = 22;
inline constexpr int CON_LINKLS = 23;
inline constexpr int CON_LATIN = 24;
inline constexpr int CON_COLOR = 25;
inline constexpr int CON_ACCTPWD = 26;
inline constexpr int CON_ACCTSLCT = 27;
/* 28 was CON_ACCTLINKPWD (in-game linkaccount, removed) */
inline constexpr int CON_ACCTNEWCNF = 29;
inline constexpr int CON_ACCTNEWPWD = 30;
inline constexpr int CON_ACCTNEWPWDCNF = 31;
inline constexpr int CON_ACCTMENU = 32;
inline constexpr int CON_ACCTLINKNAME = 33;
inline constexpr int CON_ACCTRESETOLD = 34;
inline constexpr int CON_ACCTRESETNEW = 35;
inline constexpr int CON_ACCTRESETCNF = 36;
inline constexpr int CON_ACCTNEWCHAR = 37;
inline constexpr int CON_ACCTLEGPWD = 38;
inline constexpr int CON_ACCTVERIFY = 39;
inline constexpr int CON_ACCTDELCNF1 = 40;
inline constexpr int CON_ACCTPWDFAIL = 41;
inline constexpr int CON_ACCTFORGOTCODE = 42;
inline constexpr int CON_ACCTFORGOTNEW = 43;
inline constexpr int CON_ACCTFORGOTCNF = 44;

/* modes for flags */
inline constexpr int DFLAG_IS_SPAMMING = 1;

// Snoop relationship links for a connected descriptor.
struct snoop_data {
    struct char_data* snooping; // Character this descriptor is snooping (null if none).
    struct char_data* snoop_by; // Immortal snooping this descriptor (null if none).
};

inline constexpr int BLOCK_STR_LEN = 512; /* how much to allocate initially
           for string_add messages */
inline constexpr int MAX_NOTE_LENGTH = 1000; /* most characters a note written with `write` may hold */
/* Most characters the text editor keeps in any text; string_add_finish explains the headroom. */
inline constexpr int MAX_EDITED_TEXT_LENGTH = MAX_STRING_LENGTH - 257;

// Per-client network connection, login/account state, editor state, and I/O buffers.
struct descriptor_data {
    SocketType descriptor; /* file descriptor for socket	*/
    char* name; /* ptr to name for mail system		*/
    char host[50]; /* hostname				*/
    uint32_t proxy_peer_address; /* pending proxy peer address */
    byte proxy_peer_bytes_read; /* bytes read for pending proxy header */
    bool waiting_for_proxy_header; /* descriptor is waiting for proxy header completion */
    char pwd[MAX_PWD_LENGTH + 1]; /* password			*/
    char account_name[MAX_INPUT_LENGTH]; /* authenticated account login */
    char account_email[MAX_INPUT_LENGTH]; /* authenticated account email */
    char account_password[MAX_ACCOUNT_PASSWORD_LENGTH + 1]; /* transient account password */
    char account_character_name[MAX_INPUT_LENGTH]; /* pending account character action */
    int roster_sort; /* account::RosterSort for this session's roster */
    int roster_filter; /* account::RosterFilter; transient, never persisted */
    bool roster_sort_dirty; /* sort changed this visit; write it on leaving the roster */
    int bad_pws; /* number of bad pw attemps this login	*/
    time_t state_deadline; /* absolute time the current connection state expires; 0 = none */
    int pos; /* position in player-file		*/
    int connected; /* mode of 'connectedness'		*/
    //   int	wait;			/* wait for how many loops    	*/
    int desc_num; /* unique num assigned to desc		*/
    long login_time; /* when the person connected		*/
    char* showstr_head; /* for paging through texts		*/
    char* showstr_point; /*		-			*/
    char** str; /* for the modify-str system		*/
    unsigned int max_str; /*  allocated length of *str		*/
    unsigned int str_limit; /* most characters string_add lets *str hold; 0 = no limit */
    unsigned int len_str; /* present length of *str               */
    unsigned int cur_str; /* current pointer position in *str     */
    // The note this descriptor's editor writes on (note_writing.h); null when it writes none.
    struct obj_data* written_note = nullptr;
    // The editor's text for written_note, which str points at while it is written; this
    // descriptor owns it.
    char* written_note_text = nullptr;
    int prompt_mode; // Controls whether this pulse prints a prompt after flushing output.
    // True if the last socket write ended with a bare prompt/menu without a newline, so the next
    // flush needs a leading break (kept separate from prompt_mode: merging the two let a new
    // command's prompt_mode suppress the break a previous pulse's prompt still needed).
    bool bare_prompt_pending;
    char buf[MAX_STRING_LENGTH]; /* buffer for raw input			*/
    char last_input[MAX_INPUT_LENGTH]; /* the last input			*/
    char small_outbuf[SMALL_BUFSIZE]; /* standard output bufer		*/
    char* output; /* ptr to the current output buffer	*/
    int bufptr; /* ptr to end of current output		*/
    int bufspace; /* space left in the output buffer	*/
    unsigned char dflags; /* flags for this descriptor            */
    time_t last_input_time; /* time(0) of last_input               */
    struct txt_block* large_outbuf; /* ptr to large buffer, if we need it */
    struct txt_q input; /* q of unprocessed input		*/
    struct char_data* character; /* linked to char			*/
    struct char_data* original; /* original char if switched		*/
    struct snoop_data snoop; /* to snoop people			*/
    struct descriptor_data* next; /* link to next descriptor		*/
    protocol_t* pProtocol; // Telnet/MSDP/MSSP protocol state (protocol.h).
};

// Perspective-specific combat message triple (attacker, victim, room).
struct msg_type {
    char* attacker_msg; /* message to attacker */
    char* victim_msg; /* message to victim   */
    char* room_msg; /* message to room     */
};

// Variant set of combat messages (die/miss/hit/sanctuary/god) for one attack type.
struct message_type {
    struct msg_type die_msg; /* messages when death			*/
    struct msg_type miss_msg; /* messages when miss			*/
    struct msg_type hit_msg; /* messages when hit			*/
    struct msg_type sanctuary_msg; /* messages when hit on sanctuary	*/
    struct msg_type self_msg; /* messages when hit on god		*/
    struct message_type* next; /* to next messages of this kind.	*/
};

// Table entry grouping all message_type variants for one attack/spell type.
struct message_list {
    int a_type; /* Attack type				*/
    int number_of_attacks; /* How many attack messages to chose from. */
    struct message_type* msg; /* List of messages.			*/
};

// Prompt text/value pair.
struct prompt_type {
    char* message; // Prompt text string.
    int value; // Numeric parameter for the prompt.
};

// Generic pooled linked-list node pointing to a character, room, or object (see affected_list).
struct universal_list {
    int type; // Active pointer tag (TARGET_CHAR / TARGET_ROOM / TARGET_OBJ).
    int number; // Character abs_number, room vnum, or object identifier.
    union {
        char_data* ch;
        room_data* room;
        obj_data* obj;
    } ptr; // Target entity pointer selected by type.

    universal_list* next; // Next node in list or pool.
};

// Pairs a character name with a random roll value for group loot rolls.
class group_roll {
public:
    char* character_name; // Non-owning pointer to character->player.name.
    int roll; // Rolled integer value.

    group_roll(const char_data* character_name, int roll)
        : character_name(character_name->player.name)
        , roll(roll)
    {
    }
};

#endif /* STRUCTS_H */
