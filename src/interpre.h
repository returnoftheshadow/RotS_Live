/* ************************************************************************
 *   File: interpreter.h                                 Part of CircleMUD *
 *  Usage: header file: public procs, macro defs, subcommand defines       *
 *                                                                         *
 *  All rights reserved.  See license.doc for complete information.        *
 *                                                                         *
 *  Copyright (C) 1993 by the Trustees of the Johns Hopkins University     *
 *  CircleMUD is based on DikuMUD, Copyright (C) 1990, 1991.               *
 ************************************************************************ */

#ifndef INTERPRE_H
#define INTERPRE_H

#include "platdef.h" /* For sh_int, ush_int, byte, etc. */
#include "structs.h" /* For the NOWHERE macro */

#include <string>
#include <string_view>

namespace account {
struct AccountData;
}

#define STATE(d) ((d)->connected)

inline constexpr int MAX_CMD_LIST = 350;

#define ACMD(c) \
    void(c)(struct char_data * ch, char* argument, struct waiting_type* wtl, int cmd, int subcmd)

// #define CRYPT(a,b) ((char *) crypt((a),(b)))

#define CRYPT(a, b) ((char*)(a))

typedef int (*special_func)(char_data* host, char_data* character, int cmd, char* argument,
    int callflag, waiting_type* wait_data);
#define SPECIAL(cname)                                                                           \
    int(cname)(struct char_data * host, struct char_data * ch, int cmd, char* arg, int callflag, \
        waiting_type* wtl)

// Call-context flags passed to special procedures (SPECIAL(cname)).
inline constexpr int SPECIAL_NONE = 0;    // Generic/idle, knock, or mob_index delay completion.
inline constexpr int SPECIAL_COMMAND = 1; // Triggered by a command issued in the room.
inline constexpr int SPECIAL_SELF = 2;    // Triggered on the mobile's own activity tick.
inline constexpr int SPECIAL_ENTER = 4;   // Triggered when a character enters the room.
inline constexpr int SPECIAL_DELAY = 8;   // Delay completion for store_prog_number/intelligent.
inline constexpr int SPECIAL_TARGET = 16; // Triggered on parsed command targets (targ1/targ2).
inline constexpr int SPECIAL_DAMAGE = 32; // Triggered before combat damage is applied.
inline constexpr int SPECIAL_DEATH = 64;  // Triggered when ch dies (runs on ch itself).

#define ASSIGNMOB(mob, fname)                         \
    {                                                 \
        if (real_mobile(mob) >= 0)                    \
            mob_index[real_mobile(mob)].func = fname; \
    }

#define ASSIGNREALMOB(mob, fname)            \
    {                                        \
        if (mob->nr >= 0)                    \
            mob_index[mob->nr].func = fname; \
    }

#define ASSIGNREALOBJ(obj, fname)                     \
    {                                                 \
        if (obj->item_number >= 0)                    \
            obj_index[obj->item_number].func = fname; \
    }

#define ASSIGNOBJ(obj, fname)                         \
    {                                                 \
        if (real_object(obj) >= 0)                    \
            obj_index[real_object(obj)].func = fname; \
    }

#define ASSIGNROOM(room, fname)                   \
    {                                             \
        if (real_room(room) >= 0)                 \
            world[real_room(room)].funct = fname; \
    }

// Parses and dispatches a typed command (arg_chr) or a completed delay (arg_wtl) for ch,
// checking level, retirement, freeze, position, targets, and special procedures.
void command_interpreter(struct char_data* ch, char* arg_chr, struct waiting_type* arg_wtl = 0);
// Lowercases arg in place and searches the "\n"-terminated list for an exact (exact != 0) or
// prefix match. Returns the 0-based index, or -1 if not found.
int search_block(char* arg, char** list, char exact);
// Searches the "\n"-terminated list for argument[begin..begin+length) (exact if mode != 0,
// prefix if 0). Returns the 1-based match index (0 when length == 0), or -1.
int old_search_block(const char* argument, int begin, unsigned int length, const char** list, int mode);
// Extracts the first two non-fill words from argument, lowercased into first_arg and second_arg.
void argument_interpreter(const char* argument, char* first_arg, char* second_arg);
// Offers cmd by ch to the special procedures selected by callflag: for SPECIAL_DEATH ch's own;
// for SPECIAL_TARGET and SPECIAL_DAMAGE those of wtl's targets; otherwise in_room's (ch's room
// for NOWHERE), ch's equipment and inventory when that is ch's room, and the people and objects
// there. Returns 1 if a procedure returns nonzero or frees ch (caller must not touch ch); else 0.
int special(struct char_data* ch, int cmd, char* arg, int callflag, waiting_type* wtl,
    int in_room = NOWHERE);
// Runs k's special procedure: for NPCs, mob_index func (if MOB_SPEC and !no_specials), else
// store_prog_number, else intelligent (if union1.prog_number is set); for PCs, store_prog_number.
// Returns 1 if handled, 0 otherwise.
int activate_char_special(char_data* k, char_data* ch, int cmd, char* arg, int callflag,
    waiting_type* wtl, int in_room);

// Extracts the next non-fill word from argument, lowercased into first_arg, and returns a
// pointer to the remainder of argument.
// Bug: passes signed char to isspace (UB on Latin-1 bytes).
char* one_argument(char* argument, char* first_arg);
// Returns nonzero if argument (lowercased in place) is an ignored preposition/article in fill[].
int fill_word(char* argument);
// Splits string into its first word (or '...'-quoted phrase) in arg1 and trimmed remainder in
// arg2, preserving case. Bug: passes signed char to isspace (UB on Latin-1 bytes).
void half_chop(const char* string, char* arg1, char* arg2);
// Advances the pre-game login, account, character-creation, and menu state machine for d.
void nanny(struct descriptor_data* d, char* arg);
// Returns 1 if non-empty arg1 is a case-insensitive prefix of arg2, else 0.
int is_abbrev(const char* arg1, const char* arg2);
// Returns 1 if str is non-empty and contains only ASCII digits '0'..'9', else 0.
int is_number(const char* str);

// The most letters parse_name accepts in a name.
inline constexpr int MAX_PARSED_NAME_LENGTH = 16;

// Reads a character name from 'argument': leading whitespace, then 1 to MAX_PARSED_NAME_LENGTH
// letters and nothing else. On success copies the letters to 'name' with a terminator and returns
// true; otherwise sets 'name' to "" and returns false. 'name' holds at least
// MAX_PARSED_NAME_LENGTH + 1 bytes.
bool parse_name(std::string_view argument, char* name);

// Binds mob_index[mob->nr].func from store_prog_number when MOB_SPEC is set and unbound
// (implemented in spec_ass.cpp).
void virt_assignmob(const struct char_data*);
// Binds obj_index[obj->item_number].func from obj_flags.prog_number when unbound
// (implemented in spec_ass.cpp).
void virt_assignobj(const struct obj_data* obj);
// Grants a one-time unlock allowing account_data to select another character despite a
// restricting active linked session. Returns false and sets *error_message (if non-null) on
// refusal.
bool grant_account_character_selection_unlock(
    const account::AccountData& account_data, std::string* error_message);
// Production seam for tests: drops every pending selection unlock. The game never calls it;
// tests call it so an unlock one test grants is not still pending in the next.
void clear_account_character_selection_unlocks_for_testing();
// Returns true if account_data has an online/linkless linked session blocking selection of a
// different character.
bool account_has_restricting_active_linked_session(const account::AccountData& account_data);

// command_info::mask bits
inline constexpr int CMD_MASK_MOVE_PENALTY = 0x01;    // Command incurs a random move penalty.
inline constexpr int CMD_MASK_STAMINA_PENALTY = 0x02; // Command incurs a random stamina penalty.
inline constexpr int CMD_MASK_NO_UNHIDE = 0x04;       // Command does not break hide.

// Metadata and target-matching rules for one entry in cmd_info[].
struct command_info {
    // Handler implementing the command (ACMD), or null if unimplemented.
    void (*command_pointer)(struct char_data* ch, char* argument, struct waiting_type*, int cmd,
        int subcmd);
    // Minimum POSITION_* required to execute this command.
    byte minimum_position;
    // Minimum character level required to execute this command.
    sh_int minimum_level;
    // Nonzero if retired characters (PLR_RETIRED) may use this command.
    char retired_allowed;
    // Alphabetical sort index used when listing commands.
    sh_int sort_pos;
    // Subcommand discriminator (SCMD_*) passed to command_pointer.
    int subcmd;
    // Nonzero if this entry represents a social action.
    byte is_social;

    // Bitmask of CMD_MASK_* flags.
    unsigned char mask;

    // Indexed by targ1 bit position: allowed TAR_* bitmask for targ2.
    int target_mask[32];
    // ORs value into target_mask[i] for every set bit i in mask_in.
    void add_target(int mask_in, int value)
    {
        for (int index = 0; index < 32; index++) {
            int bit_position_as_int = 1 << index;
            if (bit_position_as_int & mask_in) {
                target_mask[index] |= value;
            }
        }
    }

    // Unused; checks value against target_mask for only the lowest set bit of mask_in.
    bool valid_target(int mask_in, int value)
    {
        for (int index = 0; index < 32; index++) {
            int bit_position_as_int = 1 << index;
            if (bit_position_as_int & mask_in) {
                return (target_mask[index] & value) != 0;
            }
        }

        return false;
    }
};

inline constexpr int SCMD_INFO = 100;
inline constexpr int SCMD_HANDBOOK = 101;
inline constexpr int SCMD_CREDITS = 102;
inline constexpr int SCMD_WIZLIST = 104;
inline constexpr int SCMD_POLICIES = 105;
inline constexpr int SCMD_VERSION = 106;
inline constexpr int SCMD_IMMLIST = 107;
inline constexpr int SCMD_CLEAR = 108;
inline constexpr int SCMD_WHOAMI = 109;
inline constexpr int SCMD_TOP = 110;

inline constexpr int SCMD_TOG_BASE = 201;
inline constexpr int SCMD_NOSUMMON = 201;
inline constexpr int SCMD_NOHASSLE = 202;
inline constexpr int SCMD_BRIEF = 203;
inline constexpr int SCMD_COMPACT = 204;
inline constexpr int SCMD_NOTELL = 205;
// #define SCMD_NARRATE	207
// #define SCMD_CHAT	208
inline constexpr int SCMD_WIZ = 210;
inline constexpr int SCMD_SPAM = 211;
inline constexpr int SCMD_ROOMFLAGS = 212;
inline constexpr int SCMD_ECHO = 213;
inline constexpr int SCMD_HOLYLIGHT = 214;
inline constexpr int SCMD_SLOWNS = 215;
inline constexpr int SCMD_WRAP = 216;
inline constexpr int SCMD_DESCRIP = 218;
inline constexpr int SCMD_INCOGNITO = 219;
inline constexpr int SCMD_TIME = 220;
inline constexpr int SCMD_MENTAL = 221;
inline constexpr int SCMD_SETPROMPT = 222;
inline constexpr int SCMD_SWIM = 223;
inline constexpr int SCMD_LATIN1 = 224;
inline constexpr int SCMD_SPINNER = 225;
inline constexpr int SCMD_ADVANCED_VIEW = 226;
inline constexpr int SCMD_ADVANCED_PROMPT = 227;
inline constexpr int SCMD_LEGACY_EXITS = 228;

inline constexpr int SCMD_PARDON = 301;
inline constexpr int SCMD_NOTITLE = 302;
inline constexpr int SCMD_SQUELCH = 303;
inline constexpr int SCMD_FREEZE = 304;
inline constexpr int SCMD_THAW = 305;
inline constexpr int SCMD_UNAFFECT = 306;
inline constexpr int SCMD_REROLL = 307;
inline constexpr int SCMD_RETIRE = 308;
inline constexpr int SCMD_REACTV = 309;
inline constexpr int SCMD_REHASH = 310;
inline constexpr int SCMD_RENAME = 312;
inline constexpr int SCMD_NOTE = 313;

inline constexpr int SCMD_BOARD = 400;
inline constexpr int SCMD_NEWS = 401;
inline constexpr int SCMD_MAIL = 402;

inline constexpr int SCMD_NARRATE = 0;
inline constexpr int SCMD_CHAT = 1;
inline constexpr int SCMD_YELL = 2;
inline constexpr int SCMD_SING = 3;

inline constexpr int SCMD_TELL = 0;
inline constexpr int SCMD_REPLY = 1;

inline constexpr int SCMD_SHUTDOWN = 1;
inline constexpr int SCMD_QUIT = 1;

inline constexpr int SCMD_COMMANDS = 0;
inline constexpr int SCMD_SOCIALS = 1;
inline constexpr int SCMD_WIZHELP = 2;

inline constexpr int SCMD_GECHO = 0;
inline constexpr int SCMD_QECHO = 1;

inline constexpr int SCMD_POUR = 0;
inline constexpr int SCMD_FILL = 1;

inline constexpr int SCMD_POOFIN = 0;
inline constexpr int SCMD_POOFOUT = 1;

inline constexpr int SCMD_HIT = 0;
inline constexpr int SCMD_MURDER = 1;
inline constexpr int SCMD_WILL = 2;

inline constexpr int SCMD_EAT = 0;
inline constexpr int SCMD_TASTE = 1;
inline constexpr int SCMD_DRINK = 2;
inline constexpr int SCMD_SIP = 3;

inline constexpr int SCMD_NONHANDED = 0;
inline constexpr int SCMD_TWOHANDED = 1;
inline constexpr int SCMD_ONEHANDED = 2;

inline constexpr int SCMD_PAGE = 0;
inline constexpr int SCMD_BEEP = 1;

inline constexpr int SCMD_BUTCHER = 0;
inline constexpr int SCMD_SCALP = 1;

inline constexpr int SCMD_MOVING = 0;
inline constexpr int SCMD_FOLLOW = 1;
inline constexpr int SCMD_MOUNT = 2;
inline constexpr int SCMD_FLEE = 3;
inline constexpr int SCMD_CARRIED = 4;
inline constexpr int SCMD_STALK = 5;

inline constexpr int SCMD_APPLY_POISON = 0;
inline constexpr int SCMD_APPLY_ANTIDOTE = 1;

inline constexpr int SCMD_LOOK_NORM = 0;
inline constexpr int SCMD_LOOK_EXAM = 1;
inline constexpr int SCMD_LOOK_BRIEF = 2;

inline constexpr int OUTDOORS_LIGHT = 0;
inline constexpr int OUTDOORS_WIND = 1;

inline constexpr int PROMPT_HIT = 1;
inline constexpr int PROMPT_MANA = 2;
inline constexpr int PROMPT_MOVE = 4;
inline constexpr int PROMPT_STAT = 8;
inline constexpr int PROMPT_MAUL = 16;
inline constexpr int PROMPT_ARROWS = 32;
inline constexpr int PROMPT_ADVANCED = 64;
inline constexpr int PROMPT_ALL = (PROMPT_HIT | PROMPT_MANA | PROMPT_MOVE);

inline constexpr int SCMD_KICK = 1;
inline constexpr int SCMD_SWING = 2;

inline constexpr int SCMD_BITE = 1;
inline constexpr int SCMD_REND = 2;
inline constexpr int SCMD_MAUL = 3;

inline constexpr int CMD_ENTER = 7;
inline constexpr int CMD_LOOK = 15;
inline constexpr int CMD_SAY = 17;
inline constexpr int CMD_YELL = 18;
inline constexpr int CMD_TELL = 19;
inline constexpr int CMD_SOCIAL = 22;
inline constexpr int CMD_KILL = 23;
inline constexpr int CMD_EMOTE = 27;
inline constexpr int CMD_READ = 45;
inline constexpr int CMD_REMOVE = 48;
inline constexpr int CMD_QUIT = 55;
inline constexpr int CMD_OPEN = 77;
inline constexpr int CMD_CLOSE = 78;
inline constexpr int CMD_BASH = 90;
inline constexpr int CMD_RESCUE = 91;
inline constexpr int CMD_KICK = 92;
inline constexpr int CMD_HIT = 52;
inline constexpr int CMD_PRACRESET = 119;
inline constexpr int CMD_WIZNET = 124;
inline constexpr int CMD_SEARCH = 125;
inline constexpr int CMD_PRAY = 130;
inline constexpr int CMD_JIG = 132;
inline constexpr int CMD_BLOCK = 133;
inline constexpr int CMD_CONCENTRATE = 143;
inline constexpr int CMD_ASSIST = 146;
inline constexpr int CMD_KNOCK = 151;
inline constexpr int CMD_WHISTLE = 179;
inline constexpr int CMD_SWING = 180;
inline constexpr int CMD_AFFECTIONS = 186;
inline constexpr int CMD_TRACK = 195;
inline constexpr int CMD_SHAPE = 200;
inline constexpr int CMD_GATHER_FOOD = 203;
inline constexpr int CMD_PREPARE = 205;
inline constexpr int CMD_FAME = 208;
inline constexpr int CMD_ORC_DELAY = 209;
inline constexpr int CMD_STALK = 215;
inline constexpr int CMD_COVER = 216;
inline constexpr int CMD_SHOOT = 229;
inline constexpr int CMD_MARK = 237;
inline constexpr int CMD_BLINDING = 238;
inline constexpr int CMD_BENDTIME = 239;
inline constexpr int CMD_WINDBLAST = 240;
inline constexpr int CMD_SMASH = 241;
inline constexpr int CMD_FRENZY = 242;
inline constexpr int CMD_STOMP = 243;
inline constexpr int CMD_CLEAVE = 244;
inline constexpr int CMD_OVERRUN = 245;
inline constexpr int CMD_DEFEND = 246;

inline constexpr int CMD_HIDE = 86;
inline constexpr int CMD_AMBUSH = 87;
inline constexpr int CMD_WRITE = 82;
inline constexpr int CMD_EXAMINE = 94;
inline constexpr int CMD_NEXT = 168;
inline constexpr int CMD_SEND = 171;
inline constexpr int CMD_BUY = 38;
inline constexpr int CMD_SELL = 39;
inline constexpr int CMD_VALUE = 40;
inline constexpr int CMD_LIST = 41;
inline constexpr int CMD_GIVE = 54;
inline constexpr int CMD_BALANCE = 138;
inline constexpr int CMD_DEPOSIT = 139;
inline constexpr int CMD_WITHDRAW = 140;
inline constexpr int CMD_CAST = 66;
inline constexpr int CMD_RECITE = 112;
inline constexpr int CMD_USE = 99;
inline constexpr int CMD_PRACTICE = 93;
inline constexpr int CMD_PRACTISE = 98;
inline constexpr int CMD_RENT = 74;
inline constexpr int CMD_OFFER = 75;
inline constexpr int CMD_TAME = 210;
inline constexpr int CMD_CALM = 211;
inline constexpr int CMD_FISH = 212;
inline constexpr int CMD_TRAP = 220;

inline constexpr int CMD_ASK = 68;

inline constexpr int CMD_SCRIPT = 9999; // waiting_list command ID for resuming paused scripts.

// Boarding/disembarking room-pair table for a ferry boat special object.
struct ferry_boat_type {
    // Number of valid entries in from_room and to_room.
    int length;
    // Source rooms (vnums in consts.cpp, converted to rnums at boot).
    int from_room[100];
    // Destination rooms paired with from_room[i] (converted to rnums at boot).
    int to_room[100];
};

// Route schedule, runtime state, and act() messages for a ferry captain mobile.
struct ferry_captain_type {
    int num_of_ferry; // Virtual (then real) object number of the ferry boat.
    int length; // Number of stops in the route arrays.
    int ferry_route[100]; // Rooms along the route where the ferry object is placed.
    int cabin_route[100]; // Cabin rooms where passengers ride at each stop.
    int stop_time[100]; // Mobile-activity passes (PULSE_MOBILE, ~6 s) to wait; 0 = pass through.
    int timer; // Remaining mobile-activity passes (PULSE_MOBILE, ~6 s) before departing.
    int marker; // Current index into ferry_route, cabin_route, and stop_time.
    // act() messages ($n = captain, $o = ferry) for departure, arrival, and transit.
    char leave_to_outside[255]; // Shown outside when departing a stop.
    char leave_to_inside[255]; // Shown inside the cabin when departing a stop.
    char arrive_to_outside[255]; // Shown outside when arriving at a stop.
    char arrive_to_inside[255]; // Shown inside the cabin when arriving at a stop.
    char move_out_outside[255]; // Shown outside as the ferry leaves a room.
    char move_out_inside[255]; // Shown inside the cabin as the ferry leaves a room.
    char move_in_outside[255]; // Shown outside as the ferry enters a non-stop room.
    char move_in_inside[255]; // Shown inside the cabin as the ferry enters a non-stop room.
};

#endif /* INTERPRE_H */
