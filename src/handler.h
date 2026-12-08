/* ************************************************************************
 *   File: handler.h                                     Part of CircleMUD *
 *  Usage: header file: prototypes of handling and utility functions       *
 *                                                                         *
 *  All rights reserved.  See license.doc for complete information.        *
 *                                                                         *
 *  Copyright (C) 1993 by the Trustees of the Johns Hopkins University     *
 *  CircleMUD is based on DikuMUD, Copyright (C) 1990, 1991.               *
 ************************************************************************ */

#ifndef HANDLER_H
#define HANDLER_H

#include "platdef.h" /* For sh_int, ush_int, byte, etc. */
#include "structs.h" /* For the RENT_CRASH macro */

// Mode flags for affect_total() / affect_total_room() bitmask passes.
inline constexpr int AFFECT_TOTAL_UPDATE = 3; // Remove + set (full recalculation).
inline constexpr int AFFECT_TOTAL_SET = 1; // Re-apply gear and spell affects.
inline constexpr int AFFECT_TOTAL_REMOVE = 2; // Strip gear and spell affects and reset naked stats.
inline constexpr int AFFECT_TOTAL_TIME = 4; // Time-tick pass (re-applies race affect bits only).

// Mode arguments for affect_modify() / affect_modify_room().
inline constexpr int AFFECT_MODIFY_SET = 1; // Apply modifier and set bitvector bits.
inline constexpr int AFFECT_MODIFY_REMOVE = 0; // Negate modifier and clear bitvector bits.
inline constexpr int AFFECT_MODIFY_TIME = 2; // Re-assert race affects only; skip stat changes.

// No-op placeholder for room affect totals.
void affect_total_room(const struct room_data* room, int mode = AFFECT_TOTAL_UPDATE);
// Sets or removes non-PERMAFFECT bitvector flags on room->room_flags (add: AFFECT_MODIFY_*).
void affect_modify_room(struct room_data* room, byte loc, int mod, long bitv, char add);
// Prepends a copy of af to room->affected, registering room on affected_list if needed.
void affect_to_room(struct room_data* room, const struct affected_type* af);
// Unlinks and pools af from room->affected, reversing its flags and pruning affected_list.
void affect_remove_room(struct room_data* room, struct affected_type* af);
// Declared only: no definition or caller exists.
void affect_from_room(struct room_data* room, byte skill);

// Recalculates ch's stats by running remove/set/time passes over gear and affects, then clamping
// core abilities (str/dex to [1, 100], others to [0, 100]).
void affect_total(struct char_data* ch, int mode = AFFECT_TOTAL_UPDATE);
// Applies or removes one affect modifier (loc/mod/bitv/counter) on ch (add: AFFECT_MODIFY_*).
void affect_modify(struct char_data* ch, byte loc, int mod, long bitv, char add, sh_int counter);
// Copies af into ch->affected, registers ch on affected_list if needed, and updates stats.
void affect_to_char(struct char_data* ch, const struct affected_type* af);
// Bound-checked lookup into spell_wear_off_msg[] (shorter than MAX_SKILLS).
// Returns NULL if spell_number has no entry, otherwise the entry (possibly empty).
const char* spell_wear_off_message(int spell_number);

// Sends af's wear-off message (if any and ch is not writing), then calls affect_remove().
void affect_remove_notify(struct char_data*, struct affected_type*);
// Removes af from ch->affected, reverses its effects, frees it, and recalculates totals.
// af must be on ch->affected: its effects are reversed before the list is searched.
void affect_remove(struct char_data* ch, struct affected_type* af);
// Sends skill's wear-off message (if any and ch is not writing), then calls affect_from_char().
void affect_from_char_notify(struct char_data*, byte);
// Removes every affect of type skill from ch->affected via affect_remove().
void affect_from_char(struct char_data* ch, byte skill);

#include <stddef.h>

class death_watch;

// Returns the first affect of type skill on character starting at firstaf (or ch->affected),
// scanning at most MAX_AFFECT nodes, or NULL if not found.
affected_type* affected_by_spell(const char_data* character, byte skill, affected_type* firstaf = 0);
// Returns the matching affect on character if it is the sole affect of aff->type from
// start_affect onward, or NULL otherwise.
affected_type* removeable_spell_affection(const char_data* character, const affected_type* aff, affected_type* start_affect);
// Returns the first ROOMAFF_SPELL affect for spell on room, or NULL if none.
affected_type* room_affected_by_spell(const room_data* room, int spell);

// Replaces any existing affect of af->type on ch with af, adding existing duration/modifier when
// af's value is smaller (avg_dur and avg_mod are currently ignored).
void affect_join(struct char_data* ch, struct affected_type* af,
    char avg_dur, char avg_mod);

// Utility

// Allocates and links into object_list an ITEM_MONEY object worth amount copper (exits if <= 0).
struct obj_data* create_money(int amount);
// Case-insensitive keyword match of str against namelist; full != 0 requires a whole-word match
// (forced on when strlen(str) < 3 or > 4). Returns 1 on match, 0 otherwise.
int isname(const char* str, const char* namelist, char full = 1);
// Returns the leading alphabetic word of namelist in a shared static buffer (not thread-safe).
char* fname(const char* namelist);

// Objects

// Moves object into ch's inventory, clearing its timer and updating carry weight/count and
// mount weight (flags PCs PLR_CRASH).
void obj_to_char(struct obj_data* object, struct char_data* ch);
// Removes object from its carrier's inventory (or unequips it if worn), updating carry weight
// and count and clearing carried_by/ITEM_WILLPOWER.
void obj_from_char(struct obj_data* object);

/* How equip_char and unequip_char treat an item's spells (APPLY_SPELL) and its poison. Its stat
 * affects are given or taken either way. */
enum class gear_change {
    /* Someone puts the item on or takes it off: its spells are cast on the wearer, and its
     * poison hurts the wearer. */
    cast,
    // The game dresses or strips someone coming into or leaving the game (login, rent, quit,
    // removal): only a spell that gives a lasting affect for as long as the item is worn
    // (item_spell_is_worn_affect) gives or takes it. No other spell is cast and the poison hurts
    // nobody, so the wearer and the item are never freed. cast_quietly_worn_gear casts the rest.
    quiet,
};

/* Puts <obj>, held by nobody, on <ch> in <pos>. With gear_change::cast, putting it on can hurt
 * the wearer: a spell the item casts on its wearer, or the poison it gives (5 damage, and death
 * at 0 hit points or fewer). The blow can kill the wearer or set off a script that removes the
 * wearer or the item. Returns false when the wearer or the item was freed: the caller must touch
 * neither again, and one that must know which watches it with a freed_watch. Returns true
 * otherwise, whether or not the item is worn: an item refused for its alignment or race goes into
 * the inventory, and one a death stripped off lies in the corpse. */
bool equip_char(struct char_data* ch, struct obj_data* obj, int pos,
    gear_change change = gear_change::cast);
/* Takes the item in <pos> off <ch> and returns it; logs and returns null when nothing is worn
 * there. The item is left for the caller to put somewhere. With gear_change::cast, taking it off
 * can hurt the wearer as putting it on can (equip_char), unless the wearer is dead or in no
 * room, so it can free the wearer: a caller that uses the wearer afterwards watches it with a
 * freed_watch, and puts the item where the wearer was if it is gone. The item a freed wearer
 * took off is held by nobody. */
struct obj_data* unequip_char(struct char_data* ch, int pos,
    gear_change change = gear_change::cast);
// Takes off every item <wearer> has equipped, as unequip_char does with <change>, and extracts
// each one. Returns false as soon as taking an item off frees <wearer> (only with
// gear_change::cast; see unequip_char); the caller must not touch <wearer> again. Returns true
// when the wearer is still in the game.
[[nodiscard]] bool extract_worn_gear(char_data* wearer, gear_change change = gear_change::cast);
// Extracts every object in <holder>'s inventory, with its contents.
void extract_carried_objects(char_data* holder);
// Whether a character was poisoned before its gear went on, for cast_quietly_worn_gear.
enum class poison_before_gear {
    absent,
    present,
};
// Casts on <wearer> what putting its gear on quietly (gear_change::quiet) passed over: each item
// spell that is not a worn affect, then the poison's blow once if <prior_poison> is absent and
// <wearer> is poisoned now. Call it once, when <wearer> stands in its room. A cast may free or
// strip any item or kill anyone in the room; nothing more is cast once <stop_at_death> (null for
// none) reports a death. Returns false when <wearer> was freed: do not touch it again. A null
// <wearer> is logged and nothing is cast.
bool cast_quietly_worn_gear(struct char_data* wearer, poison_before_gear prior_poison,
    const death_watch* stop_at_death = nullptr);
/* Encumbrance weight an item of this weight adds when worn in this slot. */
int worn_encumb_weight(int weight, int slot);

// Finds the Nth object in list matching name (supports "N.keyword"), or NULL.
struct obj_data* get_obj_in_list(const char* name, struct obj_data* list);
// Finds the first object in list with prototype real number num, or NULL.
struct obj_data* get_obj_in_list_num(int num, struct obj_data* list);
// Finds the first object in list with virtual number vnum (returns NULL if vnum == 0).
struct obj_data* get_obj_in_list_vnum(int vnum, struct obj_data* list);
// Recursively searches list->contains and list for the first object with real number num, or NULL.
struct obj_data* get_obj_in_list_num_containers(int num, struct obj_data* list);
// Counts objects in list with item_number == num, or all objects in list when num == 0.
int count_obj_in_list(int num, struct obj_data* list);

// Finds the Nth object in global object_list matching name, or NULL.
struct obj_data* get_obj(const char* name);
// Finds the first object in global object_list with real number nr, or NULL.
struct obj_data* get_obj_num(int nr);

// Places object on room's floor contents list, updating room light for lit lights (no-op if null).
void obj_to_room(struct obj_data* object, int room);
// Removes object from its room's floor contents list and decrements room light if lit.
void obj_from_room(struct obj_data* object);
// Places obj inside container obj_to, propagating weight upward (and updating worn keyrings)
// when change_weight is non-zero.
void obj_to_obj(struct obj_data* obj, struct obj_data* obj_to, char change_weight = 1);
// Removes obj from obj->in_obj and subtracts its weight upward (aborts if obj->in_obj is null).
void obj_from_obj(struct obj_data* obj);
// Recursively sets carried_by = ch on list, its siblings, and all nested contents.
void object_list_new_owner(struct obj_data* list, struct char_data* ch);

// Unlinks obj from room/carrier/container and object_list, recursively extracts contents,
// decrements obj_index count, and frees obj.
void extract_obj(struct obj_data* obj);

// Characters

// Returns 1 if character and other are on opposing sides, or 0 if allied, god, or uncharmed NPC.
int other_side(const char_data* character, const char_data* other);
// Returns 1 if ch_race and i_race are on opposing race-war sides, or 0 otherwise.
int other_side_num(int ch_race, int i_race);

// Finds the Nth character in room matching name (no visibility check), or NULL.
struct char_data* get_char_room(const char* name, int room);
// Finds the first character in character_list with prototype real number nr, or NULL.
struct char_data* get_char_num(int nr);
// Finds the Nth character in character_list matching name (no visibility check), or NULL.
struct char_data* get_char(const char* name);

// Removes ch from its current room (ending any room_lend first), updating room light, zone power,
// and stopping combat.
void char_from_room(struct char_data* ch);
// Appends ch to world[room].people and updates room light and zone power.
void char_to_room(struct char_data* ch, int room);
// Removes ch from the world (dropping/extracting gear, ending combat/following/riding/delays).
// Frees NPCs and linkless PCs; for connected PCs, moves to new_room if >= 0 or returns to menu.
void extract_char(struct char_data* ch, int new_room = -1);

/* Lends a character a room it does not stand in, for code that asks where it is (the procedures
 * on the far side of a door it knocks on), while it stays on its own room's list of people.
 * char_from_room and extract_char first end any lend of the character they are given, putting it
 * back where it stands, so that it leaves the right room, and free_char ends any lend of the
 * character it frees; otherwise the lend puts it back when it goes out of scope. A lend must be a local variable: lends nest, and each ends in the reverse
 * order of its making. */
class room_lend {
public:
    /* Lends <character>, which stands in a room, the room <lent_room>. */
    room_lend(char_data* character, int lent_room);
    ~room_lend();

    room_lend(const room_lend&) = delete;
    room_lend& operator=(const room_lend&) = delete;

    /* Ends every lend of <character>, putting it back in the room it stands in. */
    static void end_for(char_data* character);

private:
    // The newest lend still in scope; each points on to the one made before it. Null when nothing
    // is lent, which is nearly always, so char_from_room pays one test.
    static room_lend* newest;

    // The character lent the room; null once the lend has ended.
    char_data* m_character;
    // The room the character stands in, given back when the lend ends.
    int m_own_room;
    // The lend made before this one, which is the newest again once this one goes.
    room_lend* m_older;
};

// Returns 1 if ch appears in the global affected_list, 0 otherwise.
int in_affected_list(const struct char_data* ch);

// Visibility-aware lookups

// Returns non-zero if keyword matches vict as perceived by ch (race keywords for opposing sides,
// otherwise vict->player.name).
int keyword_matches_char(const struct char_data*, const struct char_data*, const char*);
// Finds the Nth character in ch's room matching name and visible to ch (dark_ok overrides dark).
struct char_data* get_char_room_vis(struct char_data* ch, const char* name,
    int dark_ok = 0);
// Finds a PC in character_list whose exact name matches name and is visible to ch, or NULL.
struct char_data* get_player_vis(struct char_data* ch, const char* name);
// Finds the Nth visible character matching name, checking ch's room first then character_list.
struct char_data* get_char_vis(struct char_data* ch, const char* name,
    int dark_ok = 0);
// Finds an object in list: by 1-based ordinal when num < 9999, or by "N.name" with visibility
// check when num >= 9999. only_type filters by item type (-1 matches any type).
struct obj_data* get_obj_in_list_vis(const struct char_data* ch, const char* name,
    struct obj_data* list, int num, int only_type = -1);
// Finds the Nth visible object matching name across inventory, current room, then object_list.
struct obj_data* get_obj_vis(const struct char_data* ch, const char* name);
// Finds the first equipped item visible to ch matching arg, writing its slot index to *j, or NULL.
struct obj_data* get_object_in_equip_vis(const struct char_data* ch,
    const char* arg, struct obj_data* equipment[], int* j);

/* Splits "N.name": returns N (1 with no number, 0 if N is not a number)
 * and leaves just the keyword in *name. */
int get_number(char** name);
/* A container named by arg for put, get, look and examine: generic_find
 * with bits and FIND_OBJ_BELT_KEYRING. */
int find_container(struct char_data* ch, const char* arg, int bits,
    struct char_data** tar_ch, struct obj_data** tar_obj);
/* The keyring on this belt slot if it answers to name by any keyword
 * (nullptr name: any keyring), else nullptr. */
struct obj_data* belt_keyring(struct char_data* ch, int slot, const char* name);
/* A keyring is always open and has no lock: for a keyring, tells ch so and
 * returns true; false for anything else. */
enum class keyring_action { open_close,
    lock };
bool refuse_keyring(struct char_data* ch, const struct obj_data* obj, keyring_action action);

// Links ch as a follower of leader for FOLLOW_MOVE (call circle_follow() first).
void add_follower(struct char_data* ch, struct char_data* leader, int mode);
// Detaches ch from ch->master (FOLLOW_MOVE also clears charm/tame/pet bonuses; FOLLOW_REFOL only
// unlinks without clearing charm).
void stop_follower(struct char_data* ch, int mode);
// Returns TRUE if making ch follow victim would create a master-chain cycle, FALSE otherwise.
char circle_follow(const struct char_data* ch, struct char_data* victim, int mode);
// Detaches ch from its master, followers, and group on death/extraction.
void die_follower(struct char_data* ch);
// True if <entry> is on <leader>'s follower list and still stands for <follower>. <entry> and
// <follower> are compared by address until <entry> is found there, so either may have gone (a
// null one is never found).
bool is_follower_entry(const char_data* leader, const follow_type* entry, const char_data* follower);

// Follower mode tags for add_follower() / stop_follower().
inline constexpr int FOLLOW_MOVE = 1;
inline constexpr int FOLLOW_GROUP = 2;
inline constexpr int FOLLOW_REFOL = 3;

// Parses "all" / "all.<kw>" / "<kw>" in arg (stripping leading "all." in place) and returns
// FIND_ALL, FIND_ALLDOT, or FIND_INDIV.
int find_all_dots(char* arg);

// Return values of find_all_dots().
inline constexpr int FIND_INDIV = 0;
inline constexpr int FIND_ALL = 1;
inline constexpr int FIND_ALLDOT = 2;

// Searches scopes selected in bitvector (FIND_*) for arg on behalf of ch, writing *tar_ch or
// *tar_obj and returning the matching FIND_* bit (or 0 if not found).
int generic_find(const char* arg, int bitvector, struct char_data* ch,
    struct char_data** tar_ch, struct obj_data** tar_obj);

// Scope bitmask flags for generic_find().
inline constexpr int FIND_CHAR_ROOM = 1;
inline constexpr int FIND_CHAR_WORLD = 2;
inline constexpr int FIND_OBJ_INV = 4;
inline constexpr int FIND_OBJ_ROOM = 8;
inline constexpr int FIND_OBJ_WORLD = 16;

inline constexpr int FIND_OBJ_EQUIP = 32;
// Belt keyrings come last (put, get, look in, examine): the worn-gear step passes over belt
// keyrings, then searches them after the room with "N.name" numbering past the longer of the
// inventory and room match lists. Returns FIND_OBJ_BELT_KEYRING when matched.
inline constexpr int FIND_OBJ_BELT_KEYRING = 64;

// Crash-save system (objsave.cpp)

// Formats orig_name's crash-file path into filename; returns 0 only if orig_name is empty, else 1.
int Crash_get_filename(const char* orig_name, char* filename);
// Deletes the crash-save file for character name; returns 0 on invalid name, else 1 (even if
// unlink fails).
int Crash_delete_file(const char* name);
// Deletes ch's crash-save file if it opens and is marked RENT_CRASH; returns 1 whenever the file
// opens (deleted or not), 0 otherwise.
int Crash_delete_crashfile(const struct char_data* ch);
// Boot-time probe: opens name's crash file read/write so permission errors are logged, reads its
// rent header, and deletes nothing; always returns 0.
int Crash_clean_file(const char* name);
// Lists rented objects stored in name's crash-save file to ch.
void Crash_listrent(const struct char_data* ch, const char* name);
// int	Crash_load(struct char_data *ch);
// Writes ch's inventory, equipment, aliases, and followers to disk with rent_code.
void Crash_crashsave(struct char_data* ch, int rent_code = RENT_CRASH);
// Strips unrentable items, saves an idled-out character's gear with RENT_TIMEDOUT, and extracts
// carried items.
void Crash_idlesave(struct char_data* ch);
// Crash-saves every connected PC each cadence (no PLR_CRASH gate) and writes its player file;
// Crash_crashsave() clears PLR_CRASH.
void Crash_save_all(void);
// Opens character name's crash-save file with fopen mode, returning NULL on error.
FILE* Crash_get_file_by_name(const char* name, const char* mode);
// Loads ch's saved items from crash-save storage (or staged account bytes) and returns the open
// FILE* positioned past objects (or NULL on failure).
FILE* Crash_load(struct char_data* ch);
// Brings <ch>, just read from its player file, into its room with its gear, aliases and followers,
// then casts what the quiet dressing passed over (cast_quietly_worn_gear): <ch>'s gear first, then
// each follower's as it comes in. Nothing more is cast once <ch> dies. Returns false when a cast
// freed <ch>: the caller must not touch it again.
[[nodiscard]] bool load_character(struct char_data* ch);
// What a follower record's flag_config says the follower was when it was saved.
inline constexpr int FOL_MOUNT = 0;
inline constexpr int FOL_ORC_FRIEND = 1;
inline constexpr int FOL_TAMED = 2;
inline constexpr int FOL_GUARDIAN = 3;
// Stages raw object-save bytes in memory for ch's next Crash_load() call.
void stage_account_backed_object_bytes_for_character(const struct char_data* ch, const char* bytes, size_t length);
// Clears any staged account-backed object-save bytes for ch.
void clear_account_backed_object_bytes_for_character(const struct char_data* ch);

// Combat and mob memory (fight.cpp, mobact.cpp)

// Engages ch in combat against victim, linking ch onto combat_list.
void set_fighting(struct char_data* ch, struct char_data* victim);
// Disengages ch from combat and removes ch from combat_list.
void stop_fighting(struct char_data* ch);
// Legacy 1-arg prototype (2-arg overload above is defined in handler.cpp).
void stop_follower(struct char_data* ch);
// Executes one melee attack round from ch against victim with weapon/attack type.
void hit(struct char_data* ch, struct char_data* victim, int type);
// Removes victim's ID from NPC ch's aggro memory list (mobact.cpp).
void forget(struct char_data* ch, const struct char_data* victim);
// Adds victim's ID to NPC ch's aggro memory list (mobact.cpp).
void remember(struct char_data* ch, struct char_data* victim);
// Deals dam damage of attacktype to victim at hit_location; returns 1 if victim dies or is freed.
int damage(struct char_data* ch, struct char_data* victim, int dam, int attacktype, int hit_location);
// Checks sanctuary protection on victim against ch; returns 1 if attack proceeds, 0 if blocked.
int check_sanctuary(char_data* ch, char_data* victim);
// Where the wearable gear in a dead character's containers goes when its corpse is made.
enum class CorpseGear { LEFT_IN_CONTAINERS, GATHERED };
// Makes <character>'s corpse, holding its gear, in the room it stands in, and returns it.
// Declared here for the tests (object_text_tests.cpp).
obj_data* make_physical_corpse(char_data* character, CorpseGear corpse_gear, int attack_type);

// Formats sum (in copper) as gold/silver/copper text in a shared static buffer (mode != 0 appends
// " coin"/" coins").
char* money_message(int sum, int mode = 0);

// Returns non-zero if character slot num is currently marked active in char_control_array.
int char_exists(int num);
// Marks character slot num active in char_control_array (no-op if out of range).
void set_char_exists(int num);
// Clears character slot num in char_control_array (no-op if out of range).
void remove_char_exists(int num);
// Allocates a free slot in char_control_array, assigns mob->abs_number, and returns it (-1 if
// mob is null; exits if full).
int register_npc_char(struct char_data*);
// Allocates a free slot for PC ch (delegates to register_npc_char()).
int register_pc_char(struct char_data*);

// Returns TRUE if ch can traverse water (shadow, swim flag/skill/affect, flying NPC, or boat).
int can_swim(const struct char_data* ch);

// Dismounts ch (and recursively any riders on ch), updating mount carry weight.
void stop_riding(struct char_data* ch);
// Emergency dismount: calls stop_riding() for every character currently riding mount.
void stop_riding_all(const struct char_data* mount);
// Returns race-war zone power weight for character level lev (0 for immortals).
int char_power(int lev);
// Recomputes white_power, dark_power, and magi_power across all zones from online PCs.
void recalc_zone_power();
// Returns 1 if good dominates (for evil/magi), -1 if an evil/magi enemy dominates, or 0 otherwise.
int report_zone_power(const char_data* ch);

#endif /* HANDLER_H */
