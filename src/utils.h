/* ************************************************************************
 *   File: utils.h                                       Part of CircleMUD *
 *  Usage: header file: utility macros and prototypes of utility funcs     *
 *                                                                         *
 *  All rights reserved.  See license.doc for complete information.        *
 *                                                                         *
 *  Copyright (C) 1993 by the Trustees of the Johns Hopkins University     *
 *  CircleMUD is based on DikuMUD, Copyright (C) 1990, 1991.               *
 ************************************************************************ */

#ifndef UTILS_H
#define UTILS_H

#include "ascii.h"
#include "platdef.h" /* For byte, sh_int, ush_int, etc. */
#include "structs.h" /* For time_info_data */

#include <initializer_list>
#include <string>

extern struct weather_data weather_info;
extern sh_int square_root[];
extern char get_current_time_phase(); // returns the portion number of the tick
// Publishes the game hour's fast-update phase that get_current_time_phase() returns until
// the next call. time_phase must be 0 to FAST_UPDATE_RATE - 1; any other value is logged
// and ignored.
void set_current_time_phase(int time_phase);
// Returns armor absorption percentage for obj (0 if value[0] == -1).
extern int armor_absorb(const struct obj_data* obj);
// Computes scaled weapon damage (damage * 10 for melee, flat bow formula for bows/crossbows).
// Bug: mutates GET_OBJ_WEIGHT(obj) = 1 if 0 and divides by ene_regen without guarding zero.
extern int get_weapon_damage(struct obj_data* obj);

// Public utility functions

// Recomputes ch's derived abilities (HP/mana/move/base stats) from constabilities and level.
void recalc_abilities(struct char_data*);

// Returns a random double in [0.0, 1.0].
double number();

// Returns a random double in [0.0, max].
double number(double max);

// Returns a random double intended for [from, to].
// Bug: computes number(to) + from (range [from, from + to]) rather than [from, to].
double number_d(double from, double to);

// Converts elapsed real seconds (t2 - t1) into MUD hours, days, moons, months, and years.
struct time_info_data mud_time_passed(time_t, time_t);
// Formats target's name as seen by observer in a static buffer (starred enemy race if opposing
// side, "someone" if unseen unless force_visible is non-zero).
// Bug: for starred enemy names CAP(name) has no effect: the buffer starts with the COLOR_ENMY
// escape (colour on) or the '*' of pc_star_types, so the race text stays lowercase.
char* PERS(struct char_data*, struct char_data*, int, int);
// Marks ch PLR_RETIRED, stamps specials2.retiredon, and logs a retirement exploit record.
void retire(struct char_data*);
// Clears PLR_RETIRED, logs an unretire exploit record, and resets specials2.retiredon to 0.
void unretire(struct char_data*);
// Returns the currently CON_PLYNG character matching player idnum, or NULL if offline.
struct char_data* find_playing_char(int);
// After a successful sneak out, tells ch it left unnoticed if anyone visible is in the room.
void snuck_out(struct char_data*);
// After a successful sneak in: sets a partial hide value, AFF_HIDE and HIDING_SNUCK_IN, tells
// ch if anyone visible is in the room, and adds the sneak wait.
void snuck_in(struct char_data*);
// Computes ch's hide proficiency score (ranger.cpp).
int hide_prof(const struct char_data*);
// Computes the cover value of a finished hide given proficiency and well-hidden flag.
int hide_roll(int prof, bool well);
// Computes seeker's hide-spotting score (ranger.cpp).
int see_hiding(const struct char_data*);
// Maps a Latin-1 accented byte (192-252) to 7-bit ASCII; bytes below 128 are returned unchanged.
// Bug: other bytes >= 128 (e.g. 0xA0, 0xFD-0xFF) return 255 rather than 0. Relies on
// -funsigned-char: with signed char, c < 128 would always be true.
char unaccent(char);
// Allocates a CREATE-managed copy of source (rounded to 256-byte blocks), or NULL if null.
char* str_dup(const char* source);
// Case-insensitive string comparison returning -1, 0, or 1.
int str_cmp(const char* arg1, const char* arg2);
// Case-insensitive string comparison of up to n characters, returning -1, 0, or 1.
int strn_cmp(const char* arg1, const char* arg2, int n);
// Writes a timestamped message line to stderr.
void log(const char* str);
// Logs str to stderr (if file != 0) and broadcasts to immortals >= level with mudlog verbosity
// >= type (clamped to at least LEVEL_AREAGOD).
void mudlog(const char* str, char type, sh_int level, byte file);
// Returns true if mudlog(..., type, level, ...) would currently display a message to ch.
bool mudlog_reaches(const struct char_data* ch, int level, int type);
// Logs buf at SPL/LEVEL_GOD if ch->player.name contains "debug".
void mudlog_debug_mob(const char* buf, const char_data* ch);
// Logs buf at SPL/LEVEL_GOD if ch->player.name contains mob_alias.
void mudlog_aliased_mob(const char* buf, const char_data* ch, const char* mob_alias);
// Returns ch->debug_flag, or 0 if ch is null.
int has_debug_flag(const char_data* ch);
// Sends buf to ch if has_debug_flag(ch) is non-zero.
void debug_flag_msg(const char* buf, const char_data* ch);
// Printf-formatted wrapper around mudlog(..., type, LEVEL_GOD, TRUE).
void vmudlog(char type, const char* format, ...);
// Logs a brief immortal mudlog entry when ch enters a death-trap room.
void log_death_trap(const struct char_data* ch);
// Returns a random integer in [from, to] (swapping if from > to).
// Bug: when upper_end == 0 (32-bit wrap), sets to = from without updating upper_end (div by 0).
int number(int from, int to);
// Rolls number dice of size sides (returns 0 and logs if size < 1).
int dice(int number, int size);
// Formats set bits of 32-bit vektor into result using "\n"-terminated names[] (var selects
// formatting mode: 0 compact, 1 newline-separated identify, 2 "and"-joined).
void sprintbit(long vektor, char* names[], char* result, int var);
// Copies names[type] into result, or "UNDEFINED" if type >= sentinel index.
// Bug: does not check type < 0, reading before names[] on negative type.
void sprinttype(int type, char* names[], char* result);
// Copies str into result with all occurrences of patern stripped.
void remove_pattern(const char* str, char* result, const char* patern);
// Formats resistance or vulnerability bits into result, one per line with effective percentages.
// Bug: increments nr on unset bits before checking the "\n" sentinel, walking past names[].
void sprintbit_resistances(const char_data* ch, long vektor, char* names[], char* result,
    int default_percent, int use_affect_magnitudes);
// Computes ch's effective offensive bonus (OB).
// Bug: the switch's default: case (unrecognised tactics value) leaves tactics uninitialized
// before it is multiplied in.
int get_real_OB(struct char_data* ch);
// Computes ch's effective dodge score.
int get_real_dodge(const struct char_data* ch);
// Computes ch's effective parry score.
int get_real_parry(struct char_data* ch);
// Declared only: no definition or callers in src/.
int CHAR_WEARS_OBJ(struct char_data* ch, struct obj_data* obj);
// Returns ch's configured color index for color category col (color.cpp).
char get_colornum(const char_data* ch, int col);
// Sets ch's configured color index for color category col to value (color.cpp).
void set_colornum(const char_data* ch, int col, int value);

/* Opens the text editor on *str for the descriptor's character.  A non-null *str must be heap
 * text the caller owns: the editor copies it into its own buffer, frees it, and points *str
 * at the buffer. */
void string_add_init(struct descriptor_data*, char**);
// Commits or closes the active text-editor session on d and restores normal input handling.
void string_add_finish(struct descriptor_data*);
/* Ends, unsaved, any edit typing into one of <fields>, which are about to be freed with the
 * object or character holding them; the writer is told.  Only the text editor is stopped: callers
 * clear any shape-editor flags, such as SHAPE_SIMPLE_ACTIVE, themselves. */
void stop_editing_text(std::initializer_list<char**> fields);
// Handles one input line in d's text editor: a %- or ~-prefixed command (%e, %q, %d, ...) or
// text inserted at the cursor.
void string_add(struct descriptor_data*, char*);
// Applies a flag/value edit string ("pN"/"mN", absolute number, or "+N"/"-N") to *value;
// if stopped is non-null, sets *stopped to the first invalid token.
int string_to_new_value(char* arg, int* value, char** stopped = 0);
// Parses a literal "-N" input into *value (returns 1 if parsed, 0 otherwise).
int string_to_negative_value(const char* arg, int* value);
// Returns a malloc-allocated ordinal string ("1st", "2nd", ...) for n (caller must free).
// Bug: checks n == 11/12/13 instead of n % 100, formatting 111..113 as 111st/112nd/113rd.
char* nth(int);
// Formats loc_time_info as "the Nth day of <Month>" into str.
void day_to_str(const time_info_data* loc_time_info, char* str);
// Searches player_table by idnum (or by name if idnum < 0), returning table index or -1 if
// missing or PLR_DELETED.
int find_player_in_table(const char* name, int idnum);

// Copies up to maxlen chars from src to targ, randomly scrambling letters at rate (100 - freq)%.
char* strcpy_lang(char* targ, const char* src, byte freq, int maxlen);
// Randomly permutes the first len elements of arr in place (capped at 254 elements).
void reshuffle(int* arr, int len);

// Backing allocator for CREATE/CREATE1/RECREATE; zero-initializes memory and exits on OOM.
void* create_function(int elem_size, int elem_num, int line, const char* file);
// Backing deallocator for RELEASE; frees pnt if non-null.
void free_function(void* pnt);
/* `text`, which CREATE allocated, as a value; frees it as RELEASE does. Null gives an empty string. */
std::string take_allocated_string(char* text);

// Declared only: no definition or callers in src/.
int get_total_fame(char_data* ch);

// Returns the confuse penalty (duration * 2 - 10) from ch's SPELL_CONFUSE affect, or 0.
int get_confuse_modifier(const char_data* ch);
// Maps attack_type (weapon type, archery, or skill index) to its RESIST_* element.
int resist_type_for_attack(int attack_type);
// Returns victim's highest APPLY_RESIST affect magnitude for resist_type, or 0 (fight.cpp).
int resist_magnitude_for(const char_data* victim, int resist_type);
// Returns effective resistance percent for victim against resist_type, accounting for legacy
// flag-only sources and physical_attack scaling (fight.cpp).
int effective_resist_magnitude(const char_data* victim, int resist_type, bool physical_attack);
// "none", "3 (on)" or "3 (off)" for an obj_flag_data::version value.
std::string object_version_text(int version);
// Brings a saved copy up to its prototype's version when the prototype's version is on (> 0) and
// differs from the copy's. Returns true if it did; see the definition for what is kept.
bool refresh_object_to_prototype_version(obj_data* obj, const obj_data* proto);
// Enchants recorded on an object (obj_data::enchants). object_takes_enchant is whether the object
// as it stands could be given the enchant; apply_object_enchant puts its affect and flags on;
// record_object_enchant notes it in the first free slot (false when there is none).
int count_object_enchants(const obj_data* obj);
std::string object_enchants_text(const obj_data* obj); // "ob +6 (good)", or "none"
bool object_takes_enchant(const obj_data* obj, const obj_enchant_type& enchant);
void apply_object_enchant(obj_data* obj, const obj_enchant_type& enchant);
bool record_object_enchant(obj_data* obj, const obj_enchant_type& enchant);
// Returns the base racial perception for ch.
sh_int get_race_perception(const char_data* ch);
// Returns ch's sunlight penalty from SPELL_ARDA (modifier / 25), or 0 if unaffected.
int get_power_of_arda(const char_data* ch);
// Returns 1 if ch's current STR, DEX, or CON is below 30% of its base value, 0 otherwise.
// Bug: divides by GET_STR_BASE/GET_DEX_BASE/GET_CON_BASE without guarding zero.
int has_critical_stat_damage(const char_data* ch);
// Returns 1 if ch can breathe in ch->in_room, 0 if drowning/underwater without water-breathing.
int can_breathe(const char_data* ch);

// Returns ch's in-game age (mud_time_passed since birth plus 17 starting years).
struct time_info_data age(const struct char_data* ch);

// Registers mage in the active specialized-mage tracking list.
void track_specialized_mage(char_data* mage);
// Removes mage from the active specialized-mage tracking list.
void untrack_specialized_mage(const char_data* mage);
/* Clears every specialised mage's expose-elements mark on <target>, which is about to be freed; each
 * such mage is told at the next clean_expose_elements() sweep, as when a target leaves the room.
 * free_char calls it for every character it frees. A null <target> is logged and changes nothing. */
void forget_freed_exposed_target(const char_data* target);

// Returns 1 if host->player.name contains substring keyword, 0 otherwise.
int has_alias(const char_data* host, const char* keyword);
// Returns 1 if host->specials.store_prog_number equals num, 0 otherwise.
int has_program(const char_data* host, int num);

/* Mob aggression and helping as the mob turn applies them (mobact.cpp),
 * shared with the mob programs that run their own turn. */
bool mob_race_aggressive_to(const char_data* mob, const char_data* victim);
bool mob_flag_aggressive_to(const char_data* mob, const char_data* victim);
bool mob_helper_assist(char_data* ch);
/* Whether a moving mob opens the closed door that way on its own step
 * (do_move): a door, closed, not locked, hidden or a lever door, and the
 * mob not a shadow (do_open refuses those). */
bool mob_opens_door_on_move(const char_data* ch, int dir);

/* defines for fseek */
#ifndef SEEK_SET
#define SEEK_SET 0
inline constexpr int SEEK_CUR = 1;
inline constexpr int SEEK_END = 2;
#endif

/* define for tacticss */

inline constexpr int TACTICS_DEFENSIVE = 1;
inline constexpr int TACTICS_CAREFUL = 2;
inline constexpr int TACTICS_NORMAL = 3;
inline constexpr int TACTICS_AGGRESSIVE = 4;
inline constexpr int TACTICS_BERSERK = 5;

/* defines for shooting speeds*/
inline constexpr int SHOOTING_SLOW = 1;
inline constexpr int SHOOTING_NORMAL = 2;
inline constexpr int SHOOTING_FAST = 3;

/* defines for casting speeds*/
inline constexpr int CASTING_SLOW = 1;
inline constexpr int CASTING_NORMAL = 2;
inline constexpr int CASTING_FAST = 3;

/* defines for mudlog() */

inline constexpr int OFF = 0;
inline constexpr int BRF = 1;
inline constexpr int NRM = 2;
inline constexpr int SPL = 3;
inline constexpr int CMP = 4;

#define TRUE 1

#define FALSE 0

// Boolean-to-label formatting helpers.
#define YESNO(a) ((a) ? "YES" : "NO")
#define ONOFF(a) ((a) ? "ON" : "OFF")
#define YESNO_INV(a) ((a) ? "NO" : "YES")
#define ONOFF_INV(a) ((a) ? "OFF" : "ON")

// The ascii::to_lower and ascii::to_upper of the char c, for legacy callers.
#define LOWER(c) (ascii::to_lower(c))

#define UPPER(c) (ascii::to_upper(c))

/* Functions in utility.c
 #define MAX(a,b) (((a) > (b)) ? (a) : (b))
 #define MIN(a,b) (((a) < (b)) ? (a) : (b)) */

// Character and string helper macros (newline test, null-safe string, in-place capitalize).
#define ISNEWL(ch) ((ch) == '\n' || (ch) == '\r')

#define IF_STR(st) ((st) ? (st) : "\0")

#define CAP(st) (*(st) = UPPER(*(st)))

/* #define CREATE(result, type, number)  do {\
        if (!((result) = (type *) calloc ((number), sizeof(type))))\
                { perror("malloc failure"); abort(); } } while(0) */

// Heap allocation/deallocation macros backed by create_function() / free_function().
#define CREATE(result, type, number)                                                   \
    do {                                                                               \
        result = (type*)create_function(sizeof(type) + 1, number, __LINE__, __FILE__); \
    } while (0)

/* #define CREATE(result, type, number) do{\
       result = (type *)create_function( sizeof(type), number, __LINE__, __FILE__);\
       result = (type *)create_pointer; }while(0) */

#define CREATE1(result, type) CREATE(result, type, 1)
#define RELEASE(pointer)                      \
    do {                                      \
        if ((pointer) && global_release_flag) \
            free_function(pointer);           \
        (pointer) = 0;                        \
    } while (0)

#define RECREATE(result, type, number, numb2)            \
    do {                                                 \
        void* tmpp = 0;                                  \
        CREATE(tmpp, type, number);                      \
        if (numb2 > 0)                                   \
            memmove(tmpp, result, sizeof(type) * numb2); \
        RELEASE(result);                                 \
        result = (type*)tmpp;                            \
    } while (0)
/* #define CREATE(result, type, number) do{\
          if((number) == 0){\
            log("CREATE: Wanted to allocate zero elements");\
            exit(0);\
          }\
          (result) = new type[number];\
          bzero((char *) (result), ((number)*sizeof(type))); }while(0)

#define CREATE1(result, type) do{(result) = new(type);\
                              bzero((char *)(result), sizeof(type));}while(0)

#define RELEASE(pointer) do{\
         if (pointer) delete(pointer);\
          pointer = 0;  } while(0)\

*/

// Bitmask manipulation macros.
#define IS_SET(flag, bit) ((flag) & (bit))
#define SET_BIT(var, bit) ((var) |= (bit))
#define REMOVE_BIT(var, bit) ((var) &= ~(bit))
#define TOGGLE_BIT(var, bit) ((var) = (var) ^ (bit))

// Character identity and act/preference flag accessors and tests.
#define IS_NPC(ch) ((ch) && IS_SET((ch)->specials2.act, MOB_ISNPC))
#define IS_MOB(ch) (IS_NPC(ch) && ((ch)->nr > -1))

#define RETIRED(ch) (IS_SET(PLR_FLAGS((ch)), PLR_RETIRED))

#define MOB_FLAGS(ch) ((ch)->specials2.act)
#define PLR_FLAGS(ch) ((ch)->specials2.act)
#define PRF_FLAGS(ch) ((ch)->specials2.pref)

#define MOB_FLAGGED(ch, flag) (IS_NPC(ch) && IS_SET(MOB_FLAGS(ch), (flag)))
#define PLR_FLAGGED(ch, flag) (!IS_NPC(ch) && IS_SET(PLR_FLAGS(ch), (flag)))
#define PRF_FLAGGED(ch, flag) (IS_SET(PRF_FLAGS(ch), (flag)))

#define PLR_TOG_CHK(ch, flag) ((TOGGLE_BIT(PLR_FLAGS(ch), (flag))) & (flag))
#define PRF_TOG_CHK(ch, flag) ((TOGGLE_BIT(PRF_FLAGS(ch), (flag))) & (flag))

#define PLR_MODE(ch) ((ch)->specials2.mode) /* for flags on spam and autoex (and such) */
#define PLR_MODE_ON(ch, flag) (PLR_MODE(ch) & (flag))
#define PLR_MODE_TOG(ch, flag) (PLR_MODE(ch) ^= (flag))

// XOR-swaps two distinct integer lvalues a and b in place.
#define SWITCH(a, b) \
    {                \
        (a) ^= (b);  \
        (b) ^= (a);  \
        (a) ^= (b);  \
    }

// Returns non-zero if character ch has affect bit skill set.
#define IS_AFFECTED(ch, skill) (IS_SET((ch)->specials.affected_by, (skill)))

// Room lighting checks (world[room] index).
#define IS_DARK(room) (                                                                                                                                                                          \
    !world[room].light && (IS_SET(world[room].room_flags, DARK) || ((world[room].sector_type != SECT_INSIDE && world[room].sector_type != SECT_CITY) && (/*weather_info.sunlight == SUN_SET ||*/ \
                                                                        weather_info.sunlight == SUN_DARK))))

#define IS_LIGHT(room) (!IS_DARK(room))

#define IS_SUNLIT(room) ((weather_info.sunlight == SUN_LIGHT || weather_info.sunlight == SUN_RISE) && IS_LIGHT(room))

#define GET_INVIS_LEV(ch) ((ch)->specials.invis_level)

#define WIMP_LEVEL(ch) ((ch)->specials2.wimp_level)

#define HSHR(ch) ((ch)->player.sex ? (((ch)->player.sex == 1) ? "his" : "her") : "its")

#define HSSH(ch) ((ch)->player.sex ? (((ch)->player.sex == 1) ? "he" : "she") : "it")

#define HMHR(ch) ((ch)->player.sex ? (((ch)->player.sex == 1) ? "him" : "her") : "it")

#define AN(string) (strchr("aeiouAEIOU", *string) ? "an" : "a")

#define ANA(obj) (strchr("aeiouyAEIOUY", *(obj)->name) ? "An" : "A")

#define SANA(obj) (strchr("aeiouyAEIOUY", *(obj)->name) ? "an" : "a")

// Returns "an" or "a" for integer num.
// Bug: tests num >= 80 && num < 89, returning "a" instead of "an" for 89.
#define NANA(num) (num == 8 ? "an" : num == 11 ? "an" \
        : num == 18                            ? "an" \
        : (num >= 80 && num < 89)              ? "an" \
        : (num >= 800 && num < 900)            ? "an" \
        : (num >= 8000 && num < 9000)          ? "an" \
                                               : "a")

// Character stance, position, energy, condition, identity, level, and profession accessors.
#define GET_TACTICS(ch) ((IS_NPC(ch)) ? 0 : (ch)->specials.tactics)
#define SET_TACTICS(ch, value)              \
    do {                                    \
        if (!IS_NPC(ch))                    \
            (ch)->specials.tactics = value; \
    } while (0)

#define GET_SHOOTING(ch) ((IS_NPC(ch)) ? 0 : (ch)->specials.shooting)
#define SET_SHOOTING(ch, value)              \
    do {                                     \
        if (!IS_NPC(ch))                     \
            (ch)->specials.shooting = value; \
    } while (0)

#define GET_CASTING(ch) ((IS_NPC(ch)) ? 0 : (ch)->specials.casting)
#define SET_CASTING(ch, value)              \
    do {                                    \
        if (!IS_NPC(ch))                    \
            (ch)->specials.casting = value; \
    } while (0)

#define GET_POS(ch) ((ch)->specials.position)
#define SET_POS(ch) ((ch)->specials.position)

#define GET_ENERGY(ch) ((ch)->specials.ENERGY)
#define SET_ENERGY(ch) ((ch)->specials.ENERGY)

#define GET_CURRENT_PARRY(ch) ((ch)->specials.current_parry)
#define SET_CURRENT_PARRY(ch) ((ch)->specials.current_parry)

#define GET_COND(ch, i) ((ch)->specials2.conditions[(i)])
#define SET_COND(ch, i) ((ch)->specials2.conditions[(i)])

#define GET_LOADROOM(ch) ((ch)->specials2.load_room)

#define GET_VNUM(ch) (mob_index[ch->nr].virt)
#define GET_INDEX(ch) (IS_NPC(ch) ? -1 : (ch)->player_index)

#define GET_NAME(ch) (IS_NPC(ch) ? (ch)->player.short_descr : (ch)->player.name)

#define GET_TITLE(ch) ((ch)->player.title)

#define GET_LEVEL(ch) ((ch)->player.level)

#define GET_LEVELA(ch) (IS_NPC(ch) ? GET_LEVEL(ch) : std::min(GET_LEVEL(ch), LEVEL_MAX))
#define GET_LEVELB(ch) (IS_NPC(ch) ? GET_LEVEL(ch) : std::min(GET_LEVEL(ch), LEVEL_MAX * 2 / 3 + GET_LEVEL(ch) / 3))

#define GET_PROF_LEVEL(prof, ch) (((prof == PROF_GENERAL) || IS_NPC(ch)) ? GET_LEVEL(ch) : (ch)->profs->prof_level[prof])

#define GET_MAX_RACE_PROF_LEVEL(prof, ch) ((GET_RACE(ch) == RACE_ORC) ? 20 : (GET_RACE(ch) == RACE_URUK) ? (prof == PROF_MAGE) ? 27 : 30 \
                                                                                                         : 30)

#define SET_PROF_LEVEL(prof, ch, val)            \
    do {                                         \
        if (prof != PROF_GENERAL)                \
            (ch)->profs->prof_level[prof] = val; \
    } while (0)

#define GET_URUK_MAGE_PENALTY(prof, ch) ((GET_RACE(ch) == RACE_URUK) ? (prof == PROF_MAGE) ? 100 : 0 : 0)

// (a + b-1) / b will make sure that we round up, not down.
#define GET_PROF_COOF(prof, ch) ((prof == PROF_GENERAL) ? 1000 : (GET_RACE((ch)) == RACE_ORC) ? (square_root[(ch)->profs->prof_coof[(prof)]] * 2 + 2) / 3                         \
        : (GET_RACE((ch)) == RACE_URUK)                                                       ? square_root[(ch)->profs->prof_coof[(prof)]] - GET_URUK_MAGE_PENALTY((prof), (ch)) \
                                                                                              : square_root[(ch)->profs->prof_coof[(prof)]])

#define GET_PROF_POINTS(prof, ch) ((ch)->profs->prof_coof[(int)(prof)])

#define GET_MINI_LEVEL(ch) ((ch)->specials2.mini_level)
#define SET_MINI_LEVEL(ch) ((ch)->specials2.mini_level)

#define GET_MAX_MINI_LEVEL(ch) ((ch)->specials2.max_mini_level)
#define SET_MAX_MINI_LEVEL(ch) ((ch)->specials2.max_mini_level)

#define GET_PROF(ch) ((ch)->player.prof)

#define GET_RACE(ch) ((ch)->player.race)

#define GET_BODYTYPE(ch) ((ch)->player.bodytype)

#define GET_HOME(ch) ((ch)->player.hometown)

#define GET_AGE(ch) (age(ch).year)

#define GET_STR(ch) (((ch)->tmpabilities.str) ? (ch)->tmpabilities.str : -1)
#define GET_STR_BASE(ch) (((ch)->abilities.str) ? (ch)->abilities.str : -1)
#define SET_STR(ch, val) (ch)->tmpabilities.str = (val)
#define SET_STR_BASE(ch, val) (ch)->abilities.str = (val)
// GET_BAL_STR takes account of the unbalancing effects of over-high str
#define GET_BAL_STR(ch) (GET_STR(ch) <= max_race_str[GET_RACE(ch)] ? GET_STR(ch) : (GET_STR(ch) - max_race_str[GET_RACE(ch)]) / 2 + max_race_str[GET_RACE(ch)])

#define GET_LEA(ch) ((ch)->tmpabilities.lea)
#define GET_LEA_BASE(ch) ((ch)->abilities.lea)

#define GET_DEX(ch) ((ch)->tmpabilities.dex)
#define GET_DEX_BASE(ch) ((ch)->abilities.dex)

#define GET_INT(ch) ((ch)->tmpabilities.intel)
#define GET_INT_BASE(ch) ((ch)->abilities.intel)

#define GET_WILL(ch) ((ch)->tmpabilities.wil)
#define GET_WILL_BASE(ch) ((ch)->abilities.wil)

#define GET_CON(ch) ((ch)->tmpabilities.con)
#define GET_CON_BASE(ch) ((ch)->abilities.con)
#define SET_CON_BASE(ch, val) (ch)->abilities.con = (val)
// Bug: assigns (ch)->tmpabilities.str instead of (ch)->tmpabilities.con.
#define SET_CON(ch, val) (ch)->tmpabilities.str = (val)

#define GET_SAVE(ch) ((ch)->specials2.saving_throw)

#define GET_ALIAS(ch) ((ch)->specials.alias)
/* The hit_limit, move_limit, and mana_limit functions are gone.  See
   limits.c for details.
*/
extern struct race_bodypart_data bodyparts[MAX_BODYTYPES];

#define GET_BODYPART(ch, num) ((bodyparts[(ch)->player.race].parts[(num)]))
#define GET_CURRPART(ch) ((bodyparts[(ch)->player.race].parts[((ch)->specials.current_bodypart)]))

#define GET_HIT(ch) ((ch)->tmpabilities.hit)
#define GET_MAX_HIT(ch) ((ch)->abilities.hit)

#define GET_MOVE(ch) ((ch)->tmpabilities.move)
#define GET_MAX_MOVE(ch) ((ch)->abilities.move)

#define GET_MANA(ch) ((ch)->tmpabilities.mana)
#define GET_MAX_MANA(ch) ((ch)->abilities.mana)

#define GET_SPIRIT(ch) ((ch)->points.spirit)

#define GET_GOLD(ch) ((ch)->points.gold)

#define GET_EXP(ch) ((ch)->points.exp)
#define SET_EXP(ch) ((ch)->points.exp)

#define GET_DIFFICULTY(ch) ((ch)->specials.prompt_number)

#define GET_HEIGHT(ch) ((ch)->player.height)

#define GET_WEIGHT(ch) ((ch)->player.weight)

#define GET_SEX(ch) ((ch)->player.sex)

#define GET_DODGE(ch) ((ch)->points.dodge)
#define SET_DODGE(ch) ((ch)->points.dodge)

#define GET_PARRY(ch) ((ch)->points.parry)
#define SET_PARRY(ch) ((ch)->points.parry)

// If:  the adjacent room is not DARK, not INDOORS, and the exit is open or broken:
// and if the adjacent room ain't shadowy either (loman)
#define IS_SUNLIT_EXIT(cur_room, adj_room, door) \
    ((weather_info.sunlight == SUN_LIGHT) && (!IS_SET(world[adj_room].room_flags, DARK)) && (!IS_SET(world[adj_room].room_flags, SHADOWY)) && (!IS_SET(world[adj_room].room_flags, INDOORS)) && ((!IS_SET(world[cur_room].dir_option[door]->exit_info, EX_CLOSED) || (IS_SET(world[cur_room].dir_option[door]->exit_info, EX_ISBROKEN)))))

#define IS_SHADOWY_EXIT(cur_room, adj_room, door) \
    ((IS_SET(world[adj_room].room_flags, SHADOWY)) && (!IS_SET(world[cur_room].dir_option[door]->exit_info, EX_CLOSED)))

#define SUN_PENALTY(ch) (((GET_RACE(ch) == RACE_URUK) || (GET_RACE(ch) == RACE_OLOGHAI) || (GET_RACE(ch) == RACE_ORC) || (GET_RACE(ch) == RACE_MAGUS)) && OUTSIDE(ch) && (weather_info.sunlight == SUN_LIGHT) && (!IS_SET(world[ch->in_room].room_flags, DARK)) && (!IS_SET(world[ch->in_room].room_flags, SHADOWY)))
#define EVIL_RACE(ch) ((GET_RACE(ch) == RACE_URUK) || (GET_RACE(ch) == RACE_ORC) || (GET_RACE(ch) == RACE_MAGUS) || (GET_RACE(ch) == RACE_OLOGHAI) || (GET_RACE(ch) == RACE_HARADRIM))

#define GET_OB(ch) ((ch)->points.OB)
#define SET_OB(ch) ((ch)->points.OB)

#define GET_SPELL_PEN(ch) ((ch)->points.spell_pen)
#define SET_SPELL_PEN(ch) ((ch)->points.spell_pen)

#define GET_SPELL_POWER(ch) ((ch)->points.spell_power)
#define SET_SPELL_POWER(ch) ((ch)->points.spell_power)

#define GET_WILLPOWER(ch) ((ch)->points.willpower)

#define GET_ENE_REGEN(ch) ((ch)->points.ENE_regen)
#define SET_ENE_REGEN(ch) ((ch)->points.ENE_regen)

#define GET_DAMAGE(ch) ((ch)->points.damage)
#define SET_DAMAGE(ch) ((ch)->points.damage)

#define GET_AMBUSHED(ch) ((ch)->specials.was_ambushed)
#define GET_LOADLINE(ch) ((ch)->specials.load_line)
/* The room a zone 'M' line loaded a mob into (real room + 1).  Not
 * GET_LOADROOM: that is the player's start room (specials2.load_room). */
#define GET_MOB_LOADROOM(ch) ((ch)->specials.load_room)

#define GET_LOADZONE(ch) ((ch)->specials.homezone)

#define SPELLS_TO_LEARN(ch) ((ch)->specials2.spells_to_learn)

#define GET_IDNUM(ch) (IS_NPC(ch) ? -1 : (ch)->specials2.idnum)

#define AWAKE(ch) (GET_POS(ch) > POSITION_SLEEPING)

// Skill and knowledge accessors: GET_RAW_SKILL/GET_SKILL read computed percentages from
// ch->knowledge[i] (80 if null, 0 if bodytype == 2), while SET_SKILL writes practice counts
// to ch->skills[i] (recalc_skills() derives knowledge[] from skills[]).
#define GET_RAW_SKILL(ch, i) ((ch)->knowledge ? (GET_BODYTYPE(ch) == 2) ? 0 : (((ch)->knowledge)[i]) : 80)
#define GET_SKILL(ch, i) (IS_AFFECTED(ch, AFF_CONFUSE) ? ((((ch)->knowledge ? (GET_BODYTYPE((ch)) == 2) ? 0 : (((ch)->knowledge)[i]) : 80)) - get_confuse_modifier((ch))) : ((ch)->knowledge ? (GET_BODYTYPE(ch) == 2) ? 0 : (((ch)->knowledge)[i]) : 80))

//*- temporarily prevented pets from having skills.. will need to address it later in a proper way
#define SET_SKILL(ch, i, pct)      \
    {                              \
        if ((ch)->skills)          \
            (ch)->skills[i] = pct; \
    }

#define GET_RAW_KNOWLEDGE(ch, i) ((ch)->knowledge ? (((ch)->knowledge)[i]) : 80)
#define GET_KNOWLEDGE(ch, i) (IS_AFFECTED(ch, AFF_CONFUSE) ? ((((ch)->knowledge ? (((ch)->knowledge)[i]) : 80)) - get_confuse_modifier((ch))) : ((ch)->knowledge ? (((ch)->knowledge)[i]) : 80))

#define SET_KNOWLEDGE(ch, i, pct)     \
    {                                 \
        if ((ch)->knowledge)          \
            (ch)->knowledge[i] = pct; \
    }

#define GET_ABS_NUM(ch) ((ch)->abs_number)

#define GET_POSITION(ch) ((ch)->specials.position)

#define CALL_MASK(ch) ((ch)->specials2.bad_pws)

// Starts a delayed action on character (backing WAIT_STATE_* macros):
// - Waits cycle pulses (-1 until ended externally) before running command/subcommand at priority
//   with affect bit new_flag (plus target info in the full form).
// - If a delay is already active and priority is >= its priority, completes the old delay first;
//   otherwise, or if completing it starts another delay, refuses with a double-delay message
//   (returning any TARGET_TEXT block to the text pool).
// - Returns false only if completing the prior delay freed character (do not touch character
//   afterward, nor anything it owns); true otherwise, whether or not the new delay started.
[[nodiscard]] bool start_wait_state_full(struct char_data* character, int cycle, int command,
    int subcommand, int priority, int flag, int target_number, void* argument, long new_flag,
    int target_type);
// Like start_wait_state_full() with no target, but leaves delay.flg, targ1.ptr, and
// targ1.ch_num unchanged (and logs double-delay differently).
[[nodiscard]] bool start_wait_state_brief(struct char_data* character, int cycle, int command,
    int subcommand, int priority, long new_flag);

#define WAIT_STATE_BRIEF(ch, cycle, commd, subcommd, prir, new_flag) \
    start_wait_state_brief((ch), (cycle), (commd), (subcommd), (prir), (new_flag))

#define WAIT_STATE_FULL(ch, cycle, commd, subcommd, prir, flag, dgt, argument, new_flag, data_type) \
    start_wait_state_full((ch), (cycle), (commd), (subcommd), (prir), (flag), (dgt), (argument), \
        (new_flag), (data_type))

#define WAIT_STATE(ch, cycle) WAIT_STATE_FULL(ch, cycle, 0, 0, 50, 0, 0, 0, AFF_WAITING, TARGET_IGNORE)

#define CHECK_WAIT(ch) ((ch) ? ((ch)->wait > 1) : 0)

#define GET_WAIT_PRIORITY(ch) ((ch)->delay.priority)

// Returns 1 if ch can traverse exit door (exists, leads somewhere, and is open/broken or
// passable by shadow), 0 otherwise.
int CAN_GO(const char_data* ch, int door);
// Returns non-zero if sub can see in its current room (delegates to can_see_in_room()).
int CAN_SEE(const char_data* sub);
// Whether viewer could see in real_room: not blind or writing, and the room lit for it by light,
// infravision, holylight or, outdoors, moonvision under the moon. A shadow always can, and no one
// can in NOWHERE. CAN_SEE(sub) asks this of the room sub stands in. Holylight is a player
// preference; an NPC's preference bits mean something else.
bool can_see_in_room(const char_data& viewer, int real_room);
// Returns 1 if sub can see character obj (light_mode != 0 skips darkness check), 0 otherwise.
int CAN_SEE(char_data* sub, char_data* obj, int light_mode = 0);
// Returns 1 if sub (with AFF_DETECT_HIDDEN) senses hidden character obj, 0 otherwise.
int can_sense(const char_data* sub, const char_data* obj);
// Returns 1 if sub can see obj (shadows see magic/willpower items; others need CAN_SEE(sub)
// and visibility of invisible items), 0 otherwise.
int CAN_SEE_OBJ(const char_data* sub, const obj_data* obj);

/* Object And Carry related macros */

#define IS_ARTIFACT(obj) 0

#define GET_ITEM_TYPE(obj) ((obj)->obj_flags.type_flag)

#define CAN_WEAR(obj, part) (IS_SET((obj)->obj_flags.wear_flags, part))

#define GET_OBJ_WEIGHT(obj) ((obj)->obj_flags.weight)

#define CAN_CARRY_W(ch) (2000 + 1000 * GET_STR(ch))

#define CAN_CARRY_N(ch) (5 + GET_DEX(ch) / 2 + GET_LEVEL(ch) / 2)

#define IS_CARRYING_W(ch) ((ch)->specials.carry_weight)

#define GET_WORN_WEIGHT(ch) ((ch)->specials.worn_weight)

#define GET_ENCUMB_WEIGHT(ch) ((ch)->specials.encumb_weight)

#define IS_CARRYING_N(ch) ((ch)->specials.carry_items)

#define IS_TWOHANDED(ch) ((ch)->specials.affected_by & AFF_TWOHANDED)

#define IS_SHADOW(ch) ((IS_NPC(ch) && IS_SET(MOB_FLAGS(ch), MOB_SHADOW)) || (!IS_NPC(ch) && IS_SET(PLR_FLAGS(ch), PLR_ISSHADOW)))

#define CAN_CARRY_OBJ(ch, obj) \
    (((IS_CARRYING_W(ch) + GET_OBJ_WEIGHT(obj)) <= CAN_CARRY_W(ch)) && ((IS_CARRYING_N(ch) + 1) <= CAN_CARRY_N(ch)))

#define CAN_GET_OBJ(ch, obj) \
    (CAN_WEAR((obj), ITEM_TAKE) && CAN_CARRY_OBJ((ch), (obj)) && CAN_SEE_OBJ((ch), (obj)))

#define IS_OBJ_STAT(obj, stat) (IS_SET((obj)->obj_flags.extra_flags, stat))

#define RACE_GOOD(ch) ((GET_RACE(ch) > 0) ? (GET_RACE(ch) < 10) ? 1 : 0 : 0)
#define RACE_EVIL(ch) ((GET_RACE(ch) > 10) ? 1 : 0)
#define RACE_EAST(ch) ((GET_RACE(ch) == 14) ? 1 : 0)
#define RACE_MAGI(ch) ((GET_RACE(ch) == 15) || (GET_RACE(ch) == 18) ? 1 : 0)

#define GET_REROLLS(ch) ((ch)->specials2.rerolls)

#define OBJS(obj, vict) (CAN_SEE_OBJ((vict), (obj)) ? (obj)->short_description : "something")

#define OBJN(obj, vict) (CAN_SEE_OBJ((vict), (obj)) ? fname((obj)->name) : "something")

#define OUTSIDE(ch) (!IS_SET(world[(ch)->in_room].room_flags, INDOORS))

#define EXIT(ch, door) (world[(ch)->in_room].dir_option[door])

/* #define CAN_GO(ch, door) (EXIT(ch,door)  &&  (EXIT(ch,door)->to_room != NOWHERE) \
                          && (!IS_SET(EXIT(ch, door)->exit_info, EX_CLOSED) || IS_SET(EXIT(ch, door)->exit_info, EX_ISBROKEN)) )
*/

// Alignment, aggression, and teaching predicate macros.
#define GET_ALIGNMENT(ch) ((ch)->specials2.alignment)
#define GET_LAWFULNESS(ch) ((ch)->specials2.lawfulness)
#define IS_GOOD(ch) (GET_ALIGNMENT(ch) >= 100)
#define IS_EVIL(ch) (GET_ALIGNMENT(ch) <= -100)
#define IS_NEUTRAL(ch) (!IS_GOOD(ch) && !IS_EVIL(ch))

#define IS_AGGR_TO(ch, vict) \
    (IS_NPC(ch) && (((ch)->specials2.pref & (1 << GET_RACE(vict))) || ((other_side(ch, vict) && !IS_NPC(vict)) && GET_RACE(ch) != 0)))

#define WILL_TEACH(ch, vict) \
    (IS_NPC(ch) && (((ch)->specials2.will_teach & (1 << GET_RACE(vict))) || ((other_side(ch, vict) && !IS_NPC(vict)) && GET_RACE(ch) != 0)))

// Bug: lacks parentheses around its || clause, so PCs with a matching rp_flag bit evaluate true.
#define RP_RACE_CHECK(ch, vict) (IS_NPC(ch) && (!(ch)->specials2.rp_flag) || ((ch)->specials2.rp_flag & (1 << GET_RACE(vict))))

#define GET_RP_FLAG(ch) ((ch)->specials2.rp_flag)

#define IS_RIDING(ch) (((ch)->mount_data.mount) && char_exists((ch)->mount_data.mount_number))
#define IS_RIDDEN(ch) (((ch)->mount_data.rider) && char_exists((ch)->mount_data.rider_number))

#define PROF_ABBR(ch) (IS_NPC(ch) ? "--" : prof_abbrevs[(int)GET_PROF(ch)])
#define RACE_ABBR(ch) (IS_NPC(ch) ? "--" : race_abbrevs[(int)GET_RACE(ch)])

// Pops a universal_list node from *pool (or allocates one) and prepends it to *list.
universal_list* pool_to_list(universal_list** list, universal_list** pool);
// Unlinks body from *list and frees it (does not return it to *head).
// Bug: dereferences (*list)->next when *list == nullptr and frees body even if not found in
// *list.
void from_list_to_pool(universal_list** list, universal_list** head,
    universal_list* body);

// Returns default weight (in hundredths of a pound) for ch's race and sex.
int get_race_weight(const char_data* ch);
// Returns default height (in cm) for ch's race and sex.
int get_race_height(const char_data* ch);
// Returns ch's base racial perception (see utility.cpp).
sh_int get_race_perception(const char_data* ch);
// Returns ch's unequipped perception (racial base + 2 * cleric prof level for PCs).
sh_int get_naked_perception(const char_data* ch);
// Returns ch's unequipped willpower (cleric prof level + WILL - confuse_modifier / 10).
sh_int get_naked_willpower(const char_data* ch);

// int get_mental_delay(char_data * ch); /* if mental is <= 1, can do it again. */
// Adds value to ch's mental delay, placing ch on combat_list via set_fighting(ch, 0) if starting.
void set_mental_delay(char_data* ch, int value);

#define GET_MENTAL_DELAY(ch) ((ch)->specials.mental_delay)

#define GET_PERCEPTION(ch) (IS_SHADOW(ch)    \
        ? 100                                \
        : ((ch)->specials2.perception == -1) \
        ? get_race_perception((ch))          \
        : std::min(100, std::max(0, (ch)->specials2.perception)))

#define IS_MENTAL(ch) (IS_SHADOW(ch) || (!IS_NPC(ch) && PRF_FLAGGED(ch, PRF_MENTAL)))

#define GET_HIDING(ch) ((ch)->specials.hide_value)

#define GET_SPEC(ch) ((IS_NPC(ch) || !(ch)->profs) ? 0 : (ch)->profs->specialization)
#define SET_SPEC(ch, value)                        \
    do {                                           \
        if (!IS_NPC(ch) && (ch)->profs)            \
            (ch)->profs->specialization = (value); \
    } while (0)

#define GET_RESISTANCES(ch) ((ch)->specials.resistance)
#define GET_VULNERABILITIES(ch) ((ch)->specials.vulnerability)

#define IS_RESISTANT(ch, attackgroup) (GET_RESISTANCES(ch) & (1 << (attackgroup)))
#define IS_VULNERABLE(ch, attackgroup) (GET_VULNERABILITIES(ch) & (1 << (attackgroup)))

#ifdef SUNPROCESSING
void bzero(char*, int);
#endif
#define CLEAR(x) bzero((char*)(x), sizeof(x))

// Displays character i to observer ch according to mode (0 short room line, 1 full look, etc.).
void show_char_to_char(struct char_data* i, struct char_data* ch, int mode,
    const char* pos_line = 0);

// Returns true if world[room] is a swim, noswim, or underwater sector.
#define IS_WATER(room) ((world[(room)].sector_type == SECT_WATER_SWIM) || (world[(room)].sector_type == SECT_WATER_NOSWIM) || (world[(room)].sector_type == SECT_UNDERWATER))

// Returns the guardian type (AGGRESSIVE/DEFENSIVE/MYSTIC_GUARDIAN), or INVALID_GUARDIAN if none.
int get_guardian_type(int race_number, const char_data* in_guardian_mob);

// Returns the global skills array (length MAX_SKILLS).
const struct skill_data* get_skill_array();

// Returns the attack_hit_type entry for weapon/attack index w_type.
const struct attack_hit_type& get_hit_text(int w_type);

// Adds character to group_leader's group (creating the group if needed).
void add_character_to_group(struct char_data* character, struct char_data* group_leader);
// Removes character from group_leader's group (disbanding when only the leader remains).
void remove_character_from_group(struct char_data* character, struct char_data* group_leader);

// C-string comparison and search helpers (defined in char_utils.cpp).
namespace string_func {
// Returns true if a and b are byte-identical (assumes both are non-null).
bool equals(const char* a, const char* b);
// Returns true if a is null or empty.
bool is_null_or_empty(const char* a);
// Returns true if substring b appears in a (assumes both are non-null).
bool contains(const char* a, const char* b);
}

#endif /* UTILS_H */
