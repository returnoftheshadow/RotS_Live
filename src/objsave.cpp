/* ************************************************************************
 *   File: objsave.c                                     Part of CircleMUD *
 *  Usage: loading/saving player objects for rent and crash-save           *
 *                                                                         *
 *  All rights reserved.  See license.doc for complete information.        *
 *                                                                         *
 *  Copyright (C) 1993 by the Trustees of the Johns Hopkins University     *
 *  CircleMUD is based on DikuMUD, Copyright (C) 1990, 1991.               *
 ************************************************************************ */

#include "platdef.h"
#include <ctype.h>
#include <cctype>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "rots/storage_keys/player_paths.h"
#include "rots/text_formatting/ascii.h"
#include "char_utils.h"
#include "damage_meters.h"
#include "comm.h"
#include "db.h"
#include "freed_watch.h"
#include "handler.h"
#include "interpre.h"
#include "limits.h"
#include "pkill.h"
#include "spells.h"
#include "structs.h"
#include "utils.h"
#include "account_management.h"
#include "account_management_legacy_conversion.h"

#include <algorithm>
#include <filesystem>
#include <iostream>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

/* these factors should be unique integers */
#define RENT_FACTOR 1
#define CRYO_FACTOR 4
#define RENT_HALFTIME 300
#define FORCERENT_FACTOR 10

#define MIN_RANK 1
#define MAX_RANK 10

int cost_per_day(const struct obj_data* obj);

extern struct room_data world;
extern struct index_data* mob_index;
extern struct index_data* obj_index;
extern struct descriptor_data* descriptor_list;
extern struct player_index_element* player_table;
extern int top_of_p_table;
extern int r_mortal_start_room[];
extern int r_bugged_start_room;

/* Extern functions */

ACMD(do_action);
ACMD(do_tell);
SPECIAL(receptionist);

int Crash_alias_load(struct char_data* ch, FILE* fp);
void Crash_follower_load(struct char_data* ch, FILE* fp);

namespace {

// One item of a follower's gear, read from the object file and held, worn by nobody, until the
// follower stands in a room to put it on.
struct held_item {
    // The item, made from its record: in no room and carried by nobody.
    obj_data* item;
    // The wear slot its record names.
    int slot;
};

// A follower read from an object file and held, in no room and following nobody, until it is
// brought in beside its leader (bring_in_follower).
struct held_follower {
    // The follower, made from its prototype: on the character list, in no room.
    char_data* follower;
    // Its gear, in the order the file lists it.
    std::vector<held_item> gear;
    // Its record, whose flag_config and mount_vnum finish_follower reads.
    follower_file_elem record;
    // Whether the record was read whole; finish_follower leaves one that was not following nobody.
    bool record_complete;
    // Whether it was poisoned before its gear went on, for cast_quietly_worn_gear; set by
    // bring_in_follower.
    poison_before_gear prior_poison;
};

} // namespace

static void read_followers(char_data* leader, FILE* object_file,
    std::vector<held_follower>& out_followers);
static char_data* bring_in_follower(char_data* leader, held_follower& held);
static void finish_follower(char_data* leader, const held_follower& held);
static void forget_freed_gear(held_follower& held, const freed_log& freed);
static void extract_held_gear(held_follower& held);
static void extract_held_followers(std::vector<held_follower>& followers, size_t first,
    const freed_log& freed);
int calc_load_room(struct char_data* ch, int load_result);
int Crash_get_filename(const char* orig_name, char* filename);

int Crash_is_unrentable(const struct obj_data* obj);

namespace {

std::unordered_map<std::string, std::string> g_staged_account_backed_object_bytes;

// Returns the lowercased character name used to key staged account-backed object bytes,
// or an empty string if character is null or unnamed.
std::string account_backed_object_stage_key(const char_data* character)
{
    if (character == nullptr || GET_NAME(character) == nullptr || *GET_NAME(character) == '\0')
        return "";

    std::string key = GET_NAME(character);
    ascii::to_lower_in_place(key);
    return key;
}

// Builds a minimal valid binary .obj stream (RENT_CRASH header + empty section sentinels)
// for a character with no prior object data.
std::string build_empty_account_backed_object_bytes()
{
    std::string bytes;

    rent_info rent {};
    rent.rentcode = RENT_CRASH;
    const follower_file_elem follower_sentinel { -17, 0, 0, 0, 0, 0, 0 };

    obj_file_elem object_sentinel {};
    object_sentinel.item_number = SENTINEL_ITEM_ID_VALUE;
    object_sentinel.item_number_deprecated = DEPRECATED_ID_VALUE;

    const sh_int board_points[MAX_MAXBOARD] = {};
    const char alias_terminator[20] = {};

    bytes.append(reinterpret_cast<const char*>(&rent), sizeof(rent));
    bytes.append(reinterpret_cast<const char*>(&object_sentinel), sizeof(object_sentinel));
    bytes.append(reinterpret_cast<const char*>(board_points), sizeof(board_points));
    bytes.append(alias_terminator, sizeof(alias_terminator));
    bytes.append(reinterpret_cast<const char*>(&follower_sentinel), sizeof(follower_sentinel));
    return bytes;
}

// Reads count elements of size bytes from file into buffer; logs perror or a truncated-data
// SYSERR with context and returns false on short read.
bool read_crashsave_record(FILE* file, void* buffer, size_t size, size_t count, const char* context)
{
    if (std::fread(buffer, size, count, file) == count)
        return true;

    if (std::ferror(file))
        perror(context);
    else {
        sprintf(buf1, "SYSERR: truncated crashsave data while %s.", context);
        log(buf1);
    }

    return false;
}

// Reads one object record and what follows a VERSIONED_ID_VALUE or ENCHANTED_ID_VALUE record.
bool read_crashsave_object(FILE* file, obj_file_elem* object, obj_file_extra* extra, const char* context)
{
    *extra = obj_file_extra {};
    if (!read_crashsave_record(file, object, sizeof(obj_file_elem), 1, context))
        return false;
    if (object->item_number_deprecated == VERSIONED_ID_VALUE) {
        if (!read_crashsave_record(file, &extra->version, sizeof(int), 1, context))
            return false;
        object->item_number_deprecated = DEPRECATED_ID_VALUE;
    } else if (object->item_number_deprecated == ENCHANTED_ID_VALUE) {
        if (!read_crashsave_record(file, extra, sizeof(obj_file_extra), 1, context))
            return false;
        object->item_number_deprecated = DEPRECATED_ID_VALUE;
    }
    return true;
}

// Names of items refreshed to a newer prototype version while a character loaded; shown to the
// player after the room on entering the game (Crash_report_object_refreshes).
std::unordered_map<const char_data*, std::vector<std::string>> g_refreshed_object_names;

// Pops staged account-backed object bytes for character into *bytes (synthesizing an empty
// payload if staged empty); returns false if no bytes were staged.
bool take_staged_account_backed_object_bytes_for_character(const char_data* character, std::string* bytes)
{
    const std::string stage_key = account_backed_object_stage_key(character);
    if (stage_key.empty())
        return false;

    const auto it = g_staged_account_backed_object_bytes.find(stage_key);
    if (it == g_staged_account_backed_object_bytes.end())
        return false;

    *bytes = it->second.empty() ? build_empty_account_backed_object_bytes() : it->second;
    g_staged_account_backed_object_bytes.erase(it);
    return true;
}

// Pops staged account-backed object bytes for character into a rewound tmpfile() stream.
// Caller owns the returned FILE* and must close it; returns nullptr if unstaged or on I/O error.
FILE* open_account_backed_object_stream(const char_data* character)
{
    std::string object_bytes;
    if (!take_staged_account_backed_object_bytes_for_character(character, &object_bytes))
        return nullptr;

    FILE* stream = tmpfile();
    if (stream == nullptr) {
        sprintf(buf1, "SYSERR: unable to create temporary object stream for %s: %s", GET_NAME(character), strerror(errno));
        log(buf1);
        return nullptr;
    }

    if (std::fwrite(object_bytes.data(), sizeof(char), object_bytes.size(), stream) != object_bytes.size()) {
        sprintf(buf1, "SYSERR: unable to stage account-backed object data for %s.", GET_NAME(character));
        log(buf1);
        std::fclose(stream);
        return nullptr;
    }

    if (std::fflush(stream) != 0 || std::fseek(stream, 0, SEEK_SET) != 0) {
        sprintf(buf1, "SYSERR: unable to rewind account-backed object stream for %s.", GET_NAME(character));
        log(buf1);
        std::fclose(stream);
        return nullptr;
    }

    return stream;
}

// Reads the full binary file at path into *bytes; returns false on null args or I/O error.
bool read_binary_file_contents(const char* path, std::string* bytes)
{
    if (path == nullptr || bytes == nullptr)
        return false;

    FILE* file = std::fopen(path, "rb");
    if (file == nullptr)
        return false;

    std::string loaded_bytes;
    char buffer[1024];
    while (true) {
        const size_t bytes_read = std::fread(buffer, sizeof(char), sizeof(buffer), file);
        if (bytes_read > 0)
            loaded_bytes.append(buffer, bytes_read);

        if (bytes_read < sizeof(buffer)) {
            const bool had_error = std::ferror(file) != 0;
            std::fclose(file);
            if (had_error)
                return false;
            break;
        }
    }

    *bytes = std::move(loaded_bytes);
    return true;
}

/* False when the account's copy of the object file should have been written
 * and was not. A character on no account has no copy to write. */
bool refresh_account_backed_object_file(const char_data* character)
{
    if (character == nullptr || IS_NPC(character))
        return false;

    char path[MAX_INPUT_LENGTH];
    if (!Crash_get_filename(const_cast<char*>(GET_NAME(character)), path))
        return false;

    std::string object_bytes;
    if (!read_binary_file_contents(path, &object_bytes))
        return false;

    std::string error_message;
    if (account::write_linked_character_object_file(".", GET_NAME(character), object_bytes, &error_message))
        return true;
    if (!error_message.empty()) {
        sprintf(buf1, "SYSERR: failed to refresh account-native object file for %s: %s",
            GET_NAME(character), error_message.c_str());
        log(buf1);
    }
    return false;
}

} // namespace

// Stages binary .obj bytes (or an empty marker if bytes is null or length is 0) in memory
// for ch's next Crash_load call.
void stage_account_backed_object_bytes_for_character(const struct char_data* ch, const char* bytes, size_t length)
{
    const std::string stage_key = account_backed_object_stage_key(ch);
    if (stage_key.empty())
        return;

    if (bytes == nullptr || length == 0) {
        g_staged_account_backed_object_bytes[stage_key] = std::string();
        return;
    }

    g_staged_account_backed_object_bytes[stage_key] = std::string(bytes, length);
}

// Discards any staged account-backed object bytes for ch.
void clear_account_backed_object_bytes_for_character(const struct char_data* ch)
{
    const std::string stage_key = account_backed_object_stage_key(ch);
    if (stage_key.empty())
        return;

    g_staged_account_backed_object_bytes.erase(stage_key);
}

int Crash_get_filename(const char* orig_name, char* filename)
{

    // Bug: unchecked strcpy into name[30] and sprintf into filename without bounds checks.
    char *ptr, name[30];

    if (!*orig_name)
        return 0;
    strcpy(name, orig_name);
    for (ptr = name; *ptr; ptr++)
        *ptr = ascii::to_lower(*ptr);

    const std::string folder(rots::storage_keys::player_folder(name));
    sprintf(filename, "plrobjs/%s/%s%s", folder.c_str(), name, rots::storage_keys::LEGACY_INVENTORY_SUFFIX);
    return 1;
}

FILE* Crash_get_file_by_name(const char* name, const char* mode)
{
    FILE* fp;

    if (!Crash_get_filename(name, buf))
        return 0;
    if (!(fp = fopen(buf, mode))) {
        const bool suppress_missing_read_side_file = (errno == ENOENT) && (mode != nullptr) && (mode[0] == 'r');
        if (!suppress_missing_read_side_file) {
            snprintf(buf1, sizeof(buf1), "SYSERR: unable to open crashsave file '%s' for %s: %s",
                buf, name, strerror(errno));
            log(buf1);
        }
        return 0;
    }
    return fp;
}

int Crash_delete_file(const char* name)
{

    // Bug: fits any name Crash_get_filename can hold; a 34+ char name overflows here only after
    // overflowing its name[30].
    char filename[50];
    FILE* fl;

    if (!Crash_get_filename(name, filename))
        return 0;
    if (!(fl = fopen(filename, "rb"))) {
        if (errno != ENOENT) { /* if it fails but NOT because of no file */
            sprintf(buf1, "SYSERR: deleting crash file %s (1)", filename);
            perror(buf1);
        }
        return 0;
    }
    fclose(fl);

    if (unlink(filename) < 0) {
        if (errno != ENOENT) { /* if it fails, NOT because of no file */
            sprintf(buf1, "SYSERR: deleting crash file %s (2)", filename);
            perror(buf1);
        }
    }

    return (1);
}

int Crash_clean_file(const char* name)
{

    char fname[MAX_STRING_LENGTH];
    struct rent_info rent;

    FILE* fl;

    if (!Crash_get_filename(name, fname))
        return 0;
    /*
     * open for write so that permission problems will be flagged now,
     * at boot time.
     */

    if (!(fl = fopen(fname, "r+b"))) {
        if (errno != ENOENT) { /* if it fails, NOT because of no file */
            sprintf(buf1, "SYSERR: OPENING OBJECT FILE %s (4)", fname);
            perror(buf1);
        }
        return 0;
    }
    if (!feof(fl))
        fread(&rent, sizeof(struct rent_info), 1, fl);
    fclose(fl);
    return 0;
}

void update_obj_file(void)
{

    int i;

    for (i = 0; i <= top_of_p_table; i++)
        Crash_clean_file((player_table + i)->name);
    return;
}

extern int generic_scalp;

obj_data* load_scalp(int number);

/*
 * Brings a copy just built from a save up to its prototype's version when that is due, and says
 * so in the server log. `idnum` is the player the copy belongs to. Scalps never refresh.
 */
bool Crash_refresh_object(struct obj_data* obj, long idnum)
{
    extern struct obj_data* obj_proto;

    if (obj->item_number < 0 || obj_index[obj->item_number].virt == generic_scalp)
        return false;

    const int old_version = obj->obj_flags.version;
    const int enchants_before = count_object_enchants(obj);
    if (!refresh_object_to_prototype_version(obj, &obj_proto[obj->item_number]))
        return false;

    const char* enchant_note = "";
    if (enchants_before > 0)
        enchant_note = count_object_enchants(obj) == enchants_before ? ", enchant kept" : ", enchant dropped";
    sprintf(buf1, "Object version refresh: obj %d, %d -> %d, player idnum %ld%s",
        obj_index[obj->item_number].virt, old_version, obj->obj_flags.version, idnum, enchant_note);
    log(buf1);
    return true;
}

/* `owner` is the player the object is loading for; with none (the bank vault rebuilding a stored
 * object) the copy is not refreshed here, and the caller does that when it hands the object over. */
struct obj_data*

Crash_obj2char(const struct char_data* ch, const struct obj_file_elem* object, const struct obj_file_extra& extra, const struct char_data* owner)
{
    // Loads prototype object->item_number and overlays saved fields, affects, version, enchants.
    // History: history/objsave.md#crash-obj2char-prototype-overlay
    int j;
    struct obj_data* obj;

    if (real_object(object->item_number) > -1) {
        /* somewhat awkward, accounting for scalps... */
        if (object->item_number == generic_scalp) {

            /* player id numbers exceed sh_int size, so we started stashing the id in extra_flags.
             * scalp items don't use them, and load scalp knows where to put it. */
            int head_number = object->value[4];
            if (object->extra_flags != 0) {
                head_number = object->extra_flags;
            }
            obj = load_scalp(head_number);
        } else {
            obj = read_object(object->item_number, VIRT);
            obj->obj_flags.extra_flags = object->extra_flags;
            obj->obj_flags.timer = object->timer;
            obj->obj_flags.bitvector = object->bitvector;
            obj->loaded_by = object->loaded_by;

            /*
             * drink containers and light sources are the only types of items
             * that should be different in the obj_file_elem than our prototypes
             */
            if (obj->obj_flags.type_flag == ITEM_LIGHT || obj->obj_flags.type_flag == ITEM_DRINKCON) {
                obj->obj_flags.value[0] = object->value[0];
                obj->obj_flags.value[1] = object->value[1];
                obj->obj_flags.value[2] = object->value[2];
                obj->obj_flags.value[3] = object->value[3];
                obj->obj_flags.value[4] = object->value[4];
            }

            for (j = 0; j < MAX_OBJ_AFFECT; j++)
                obj->affected[j] = object->affected[j];

            obj->obj_flags.version = extra.version;
            for (j = 0; j < MAX_OBJ_ENCHANT; j++)
                obj->enchants[j] = extra.enchants[j];
            if (owner && Crash_refresh_object(obj, (long)GET_IDNUM(owner)))
                g_refreshed_object_names[owner].push_back(obj->short_description);
        }
        return obj;
    }
    return 0;
}

const char* overflow_str = "The buffer was overflowed, aborting.\r\n";
const size_t overflow_len = strlen(overflow_str) + 1;

void Crash_listrent(const struct char_data* ch, const char* name)
{
    FILE* fl;
    char buf[MAX_STRING_LENGTH];
    size_t bufpt, max_space;
    struct obj_file_elem object;
    struct obj_data* obj;
    struct rent_info rent;

    /* Get the file by the player's name */
    if (!(fl = Crash_get_file_by_name(name, "rb"))) {
        sprintf(buf, "%s has no rent file.\n\r", name);
        log(buf);
        send_to_char(buf, ch);
        return;
    }

    // Bug: feof is tested before each fread, so after the last read fails the stale (or, for a
    // rent-only file, uninitialized) object is still looked up and listed; the loop also reads
    // past the -17 sentinel into the alias/follower sections.
    if (!feof(fl))
        fread(&rent, sizeof(struct rent_info), 1, fl);

    max_space = MAX_STRING_LENGTH - overflow_len;

    bufpt = snprintf(buf, max_space, "%s rents with:\n\r", name);
    while (!feof(fl)) {
        fread(&object, sizeof(struct obj_file_elem), 1, fl);
        if (ferror(fl)) {
            fclose(fl);
            return;
        }
        if (!feof(fl) && object.item_number_deprecated == VERSIONED_ID_VALUE) {
            int version;
            fread(&version, sizeof(version), 1, fl);
            object.item_number_deprecated = DEPRECATED_ID_VALUE;
        } else if (!feof(fl) && object.item_number_deprecated == ENCHANTED_ID_VALUE) {
            struct obj_file_extra extra;
            fread(&extra, sizeof(extra), 1, fl);
            object.item_number_deprecated = DEPRECATED_ID_VALUE;
        }
        if (!feof(fl))

            if (object.item_number_deprecated != DEPRECATED_ID_VALUE) {
                object.item_number = object.item_number_deprecated;
                object.item_number_deprecated = DEPRECATED_ID_VALUE;
            }

        if (real_object(object.item_number) > -1) {
            obj = read_object(object.item_number, VIRT);

            /* If we would overflow the buffer, don't add anymore */

            if (bufpt >= max_space - strlen(obj->short_description) - 1) {
                snprintf(buf + bufpt, overflow_len, overflow_str);
                send_to_char(buf, ch);
                extract_obj(obj);
                fclose(fl);
                return;
            }

            bufpt += snprintf(buf + bufpt, max_space - bufpt, "%s\n\r", obj->short_description);

            extract_obj(obj);
        }
    }
    send_to_char(buf, ch);
    fclose(fl);
}

int Crash_write_rentcode(const struct char_data* ch, FILE* fl, const struct rent_info* rent)
{
    if (fwrite(rent, sizeof(struct rent_info), 1, fl) < 1) {
        perror("Writing rent code.");
        return 0;
    }
    return 1;
}

//============================================================================
// This function fixes the fact that we add containers to characters before we
// add items to them, so the item is being added to the character at 0 weight.
// This allows characters to get infinite dodge.
//============================================================================
void recalc_worn_weight(char_data* character)
{
    extern sh_int encumb_table[MAX_WEAR];
    extern sh_int leg_encumb_table[MAX_WEAR];

    character->specials.worn_weight = 0;
    character->points.encumb = 0;
    character->specials.encumb_weight = 0;
    character->specials2.leg_encumb = 0;

    for (int item_slot = 0; item_slot < MAX_WEAR; ++item_slot) {
        obj_data* item = character->equipment[item_slot];
        if (item) {
            int item_weight = item->get_weight();
            sh_int encumb_value = encumb_table[item_slot];
            sh_int leg_encumb_value = leg_encumb_table[item_slot];

            character->points.encumb += item->obj_flags.value[2] * encumb_value;
            character->specials2.leg_encumb += item->obj_flags.value[2] * leg_encumb_value;

            character->specials.encumb_weight += worn_encumb_weight(item_weight, item_slot);

            character->specials.worn_weight += item_weight;
        }
    }
}

// Puts <item>, just loaded from <owner>'s save, on <wearer> (the owner or a follower) in <slot>,
// quietly. A save that names a slot twice (damaged or hand-edited) cannot wear both: the second
// item goes into <owner>'s inventory, so the player keeps it, and the clash is logged.
static void equip_loaded_item(char_data* wearer, obj_data* item, int slot, char_data* owner)
{
    /* equip_char refuses a filled slot without placing the item, which would leave it held by
       nobody and never freed. */
    if (wearer->equipment[slot] != nullptr) {
        sprintf(buf, "SYSERR: %s's save puts object %d in wear slot %d of %s, which is already "
                     "filled; put in the inventory.",
            GET_NAME(owner), obj_index[item->item_number].virt, slot, GET_NAME(wearer));
        log(buf);
        obj_to_char(item, owner);
        return;
    }

    equip_char(wearer, item, slot, gear_change::quiet);
}

// Loads a character's rent/crash object file (or staged account stream), charges rent, restores
// worn/carried/nested items, and sets specials2.load_room.
// Returns the open FILE* positioned at the alias/follower sections (caller closes), or nullptr.
FILE* Crash_load(char_data* character)
{
    FILE* fl;
    struct obj_data* equip_array[20];
    struct obj_data* obj;
    struct obj_file_elem object;
    struct rent_info rent;
    int cost, orig_rent_code, equip_lost;
    int num_of_hours, tmp, equip_counter;
    struct obj_data dummy_sack;
    auto fail_closed = [&character]() -> FILE* {
        REMOVE_BIT(character->specials.affected_by, AFF_TWOHANDED);
        return nullptr;
    };

    clear_object(&dummy_sack);

    equip_lost = 0;

    /* zero out our equipment array */
    for (tmp = 0; tmp < (int)(sizeof(equip_array) / sizeof(equip_array[0])); tmp++)
        equip_array[tmp] = 0;

    /* ok. is their rent file intact? */
    fl = Crash_get_file_by_name(GET_NAME(character), "r+b");
    if (!fl)
        fl = open_account_backed_object_stream(character);

    if (!fl) {
        REMOVE_BIT(character->specials.affected_by, AFF_TWOHANDED);
        send_to_char("*** Your equipment was lost! Please contact an immortal. ***\n\r", character);
        sprintf(buf, "%s entering game with no equipment.", GET_NAME(character));
        GET_ALIAS(character) = 0;
        mudlog(buf, NRM, std::max(LEVEL_IMMORT, GET_INVIS_LEV(character)), TRUE);
        character->specials2.load_room = calc_load_room(character, RENT_UNDEF);
        return fl;
    }
    // Bug: fail_closed() returns nullptr without setting character->specials2.load_room;
    // load_character then passes an unconverted vnum (or 0/NOWHERE) to char_to_room.
    if (!read_crashsave_record(fl, &rent, sizeof(struct rent_info), 1, "reading crash rent data in Crash_load")) {
        std::fclose(fl);
        return fail_closed();
    }

    /* now we're finding out how long we need to charge them */
    if ((rent.rentcode == RENT_RENTED) || (rent.rentcode == RENT_TIMEDOUT) || (rent.rentcode == RENT_FORCED)) {
        num_of_hours = (time(0) - rent.time) / SECS_PER_REAL_HOUR;
        /* RENT FORMULA */
        cost = (rent.net_cost_per_hour * RENT_HALFTIME * num_of_hours / (RENT_HALFTIME + num_of_hours));

        /* extra charging for timeouts and link-renters */
        if ((rent.rentcode == RENT_TIMEDOUT) || (rent.rentcode == RENT_FORCED))
            cost *= FORCERENT_FACTOR;

        cost /= 100; /* TEMPORARY fix for high rent. should be looked into */

        /* can they pay for their rent? */
        if (cost > 0 && cost > GET_GOLD(character)) {
            equip_lost = 1;
            sprintf(buf, "%s entering game, rented equipment lost (no $).",
                GET_NAME(character));
            mudlog(buf, NRM, std::max(LEVEL_IMMORT, GET_INVIS_LEV(character)), TRUE);
        } else {
            equip_lost = 0;
            if (cost > 0) {
                GET_GOLD(character) = std::max(GET_GOLD(character) - cost, 0);
            }
        }
    }

    switch (orig_rent_code = rent.rentcode) {
    case RENT_RENTED:
        sprintf(buf, "%s un-renting and entering game.", GET_NAME(character));
        mudlog(buf, NRM, std::max(LEVEL_IMMORT, GET_INVIS_LEV(character)), TRUE);
        break;
    case RENT_CRASH:
        sprintf(buf, "%s retrieving crash-saved items and entering game.", GET_NAME(character));
        mudlog(buf, NRM, std::max(LEVEL_IMMORT, GET_INVIS_LEV(character)), TRUE);
        break;
    case RENT_CAMP:
        sprintf(buf, "%s un-camping and entering game.", GET_NAME(character));
        mudlog(buf, NRM, std::max(LEVEL_IMMORT, GET_INVIS_LEV(character)), TRUE);
        break;
    case RENT_FORCED:
    case RENT_TIMEDOUT:
        sprintf(buf, "%s retrieving force-saved items and entering game.", GET_NAME(character));
        mudlog(buf, NRM, std::max(LEVEL_IMMORT, GET_INVIS_LEV(character)), TRUE);
        break;
    case RENT_QUIT:
        sprintf(buf, "%s un-quit and entering game.", GET_NAME(character));
        mudlog(buf, NRM, std::max(LEVEL_IMMORT, GET_INVIS_LEV(character)), TRUE);
        break;
    default:
        sprintf(buf, "WARNING: %s entering game with undefined rent code.", GET_NAME(character));
        mudlog(buf, NRM, std::max(LEVEL_IMMORT, GET_INVIS_LEV(character)), TRUE);
        break;
    }

    equip_counter = 1;
    while (true) {
        obj_file_extra object_extra;
        if (!read_crashsave_object(fl, &object, &object_extra, "reading crash object data in Crash_load")) {
            std::fclose(fl);
            return fail_closed();
        }

        if (object.item_number_deprecated != DEPRECATED_ID_VALUE) {
            object.item_number = object.item_number_deprecated;
            object.item_number_deprecated = DEPRECATED_ID_VALUE;
        }

        if (object.item_number == SENTINEL_ITEM_ID_VALUE) /* the alias marker */
            break;

        if (!equip_lost) {
            if (object.item_number < 0)
                obj = &dummy_sack;
            else
                obj = Crash_obj2char(character, &object, object_extra, character);

            if (!obj) {
                sprintf(buf, "LOAD ERROR, equipment lost for %s.", GET_NAME(character));
                log(buf);
                obj = &dummy_sack;
            }

            // We have an object, set the "player touched this" variable to 1.
            obj->touched = 1;

            if (object.wear_pos < 0)
                object.wear_pos = MAX_WEAR;
            if (object.wear_pos < MAX_WEAR) {
                // Quietly: in_room holds the load room's vnum, not a real room. equip_char still
                // reads it as a room for a light and for a refusal message.
                if (obj != &dummy_sack)
                    equip_loaded_item(character, obj, object.wear_pos, character);
                equip_array[0] = obj;
            } else if ((object.wear_pos == MAX_WEAR) || !equip_array[0]) {
                if (obj != &dummy_sack)
                    obj_to_char(obj, character);
                equip_array[0] = obj;
            } else {
                // wear_pos > MAX_WEAR encodes container nesting depth from disk; bound-check
                // against equip_array and verify a parent exists so missing or out-of-range
                // containers fall back to inventory instead of smashing the stack or leaking.
                const int depth = object.wear_pos - MAX_WEAR;
                const bool depth_in_range = depth >= 1
                    && depth < (int)(sizeof(equip_array) / sizeof(equip_array[0]));

                if (!depth_in_range || !equip_array[depth - 1]) {
                    sprintf(buf, "LOAD ERROR: %s has an object at container depth %d (%s); "
                                 "loaded to inventory.",
                        GET_NAME(character), depth,
                        depth_in_range ? "its container is missing" : "out of range");
                    log(buf);
                    if (obj != &dummy_sack)
                        obj_to_char(obj, character);
                    if (depth_in_range)
                        equip_array[depth] = obj;
                } else {
                    if (obj != &dummy_sack)
                        obj_to_obj(obj, equip_array[depth - 1], TRUE);
                    equip_array[depth] = obj;
                }
            }
        }
    }
    while (dummy_sack.contains) {
        obj = dummy_sack.contains;
        obj_from_obj(obj);
        obj_to_char(obj, character);
    }
    if (equip_lost) {
        send_to_char("\n\rYou could not afford your rent.\n\r"
                     "Your possesions have been sold to pay your debt!\n\r",
            character);
        if (!(character->specials2.load_room))
            character->specials2.load_room = calc_load_room(character, RENT_UNDEF);
    }

    recalc_worn_weight(character);
    if (IS_TWOHANDED(character) && (!character->equipment[WIELD] || character->equipment[WEAR_SHIELD]))
        REMOVE_BIT(character->specials.affected_by, AFF_TWOHANDED);

    character->specials2.load_room = calc_load_room(character, rent.rentcode);

    return fl;
}

void Crash_tell_object_refresh(const struct char_data* ch, const char* name)
{
    snprintf(buf1, sizeof(buf1), "Your item, %s, has been updated.\n\r", name);
    send_to_char(buf1, ch);
}

void Crash_report_object_refreshes(const struct char_data* ch)
{
    auto it = g_refreshed_object_names.find(ch);
    if (it == g_refreshed_object_names.end())
        return;

    for (const std::string& name : it->second)
        Crash_tell_object_refresh(ch, name.c_str());
    g_refreshed_object_names.erase(it);
}

// load_character's casting and follower entry. Followers still held when <leader> dies come in
// beside it where it came back to life, and the leader is crash-saved again once all have joined.
// When <leader> is freed, the held followers leave the game and false is returned.
static bool cast_gear_and_bring_in_followers(char_data* leader,
    poison_before_gear leader_prior_poison, std::vector<held_follower>& followers)
{
    // A death_watch can be marked through the address of someone freed without dying, so the
    // leader's free is always checked before its death is trusted.
    freed_watch leader_watch(leader);
    death_watch leader_death(leader);
    // The held followers and their gear are in no room but are on the game's lists: the log tells
    // whether anything a cast set off freed one.
    freed_log freed_during_login;
    cast_quietly_worn_gear(leader, leader_prior_poison, &leader_death);

    for (size_t index = 0; index < followers.size(); index++) {
        if (leader_watch.freed()) {
            extract_held_followers(followers, index, freed_during_login);
            return false;
        }

        if (leader->in_room == NOWHERE) {
            sprintf(buf,
                "SYSERR: %s is in no room to bring their followers into; they are removed.",
                GET_NAME(leader));
            log(buf);
            extract_held_followers(followers, index, freed_during_login);
            return true;
        }

        held_follower& held = followers[index];
        forget_freed_gear(held, freed_during_login);
        if (freed_during_login.contains(held.follower)) {
            extract_held_gear(held);
            continue;
        }
        char_data* follower = bring_in_follower(leader, held);
        if (!leader_death.died()) {
            const freed_watch follower_watch(follower);
            cast_quietly_worn_gear(follower, held.prior_poison, &leader_death);
            if (follower_watch.freed()) {
                continue;
            }
        }

        if (leader_watch.freed()) {
            continue;
        }
        finish_follower(leader, held);
    }

    if (leader_watch.freed()) {
        return false;
    }
    // The death's own crash save was made before any follower joined, and listed none.
    if (leader_death.died()) {
        Crash_crashsave(leader);
    }
    return true;
}

// Links ch onto character_list, loads items/aliases/followers via Crash_load, places ch in
// specials2.load_room, and runs worn-gear spells and follower entry.
// Returns false if login gear effects freed ch.
bool load_character(struct char_data* ch)
{
    extern struct char_data* character_list;
    FILE* fp;

    g_refreshed_object_names.erase(ch);

    if (ch->in_room == NOWHERE)
        ch->in_room = ch->specials2.load_room;

    // For the blow of a poison its gear gives it (cast_quietly_worn_gear).
    const poison_before_gear prior_poison
        = IS_AFFECTED(ch, AFF_POISON) ? poison_before_gear::present : poison_before_gear::absent;
    fp = Crash_load(ch);

    ch->next = character_list;
    character_list = ch;

    // The whole file is read, and closed, before anything is cast: a death's crash save rewrites
    // it in place.
    std::vector<held_follower> followers;
    if (fp) {
        if (!(feof(fp))) {
            Crash_alias_load(ch, fp);
            read_followers(ch, fp, followers);
        }
        fclose(fp);
    }

    char_to_room(ch, ch->specials2.load_room);
    act("$n has entered the game.", TRUE, ch, 0, 0, TO_ROOM);

    return cast_gear_and_bring_in_followers(ch, prior_poison, followers);
}

// Resolves the real room index where ch enters the game based on immortal flags, freeze state,
// maze rent mappings, race start room, and stat sanity checks.
int calc_load_room(struct char_data* ch, int load_result)
{
    int load_room;
    int old_room;
    int i;

    extern const int mortal_maze_room[MAX_MAZE_RENT_MAPPINGS][2];
    extern int r_immort_start_room;
    extern int r_frozen_start_room;

    old_room = ch->specials2.load_room;
    load_room = real_room(old_room);

    /* if an immortal's load_room < 0, put them in the imm start room */
    if (GET_LEVEL(ch) >= LEVEL_IMMORT) {
        if (PLR_FLAGGED(ch, PLR_LOADROOM)) {
            if ((load_room = real_room(GET_LOADROOM(ch))) < 0)
                load_room = r_immort_start_room;
        } else
            load_room = r_immort_start_room;
        /* if they're INVSTART then we start them invis */
        if (PLR_FLAGGED(ch, PLR_INVSTART))
            GET_INVIS_LEV(ch) = GET_LEVEL(ch);
    } else {
        /* frozen people go to the frozen realroom */
        if (PLR_FLAGGED(ch, PLR_FROZEN))
            load_room = r_frozen_start_room;
        else {
            if (ch->in_room == NOWHERE)
                load_room = r_mortal_start_room[GET_RACE(ch)];
            else if ((load_room = real_room(ch->in_room)) < 0)
                load_room = r_mortal_start_room[GET_RACE(ch)];

            /* Look through maze mappings. If ch was in a maze room
             * before termination of game, he/she will unrent in the
             * mapped-to rooms. */
            for (i = 0; i < MAX_MAZE_RENT_MAPPINGS; i++)
                if (old_room / 100 == mortal_maze_room[i][0] / 100) { /* room/100 = zone */
                    load_room = real_room(mortal_maze_room[i][1]);
                    break;
                }
        }
    }

    if ((load_result == RENT_CRASH) && (ch->in_room >= EXTENSION_ROOM_HEAD))
        log("Error: objsave.cc tried to load in room > EXTENSION_ROOM_HEAD");
    if (GET_RACE(ch) == 0)
        load_room = r_immort_start_room;
    if (load_room < 0)
        load_room = r_mortal_start_room[GET_RACE(ch)];

    /* here checking for bugged characters */
    if (ch->tmpabilities.str < 1 || ch->abilities.str < 1 || ch->tmpabilities.dex < 1 || ch->abilities.dex < 1 || ch->tmpabilities.move < 1 || ch->points.spirit < 0 || ch->points.spirit > 100000 || ch->tmpabilities.move > 1000)
        load_room = real_room(r_bugged_start_room);

    /* Special exception for characters that aren't level 1 yet... */
    if (!GET_LEVEL(ch))
        load_room = r_mortal_start_room[GET_RACE(ch)];

    return load_room;
}

namespace {

// Whether a light item keeps its current lit state or saves extinguished.
enum class light_save_mode {
    preserve,
    clear_lit,
};

// Serializes one obj_data (and optional version/enchant obj_file_extra) to fl using
// stored_weight and light_mode; returns 1 on success, 0 on write error.
int write_obj_to_store(const obj_data* obj, int pos, int stored_weight,
    light_save_mode light_mode, FILE* fl)
{
    obj_file_elem object;

    // Assign this the deprecation value so we know that this is a new save.
    object.item_number_deprecated = DEPRECATED_ID_VALUE;

    if (obj->item_number >= 0) {
        object.item_number = obj_index[obj->item_number].virt;
    } else {
        object.item_number = obj->item_number;
    }

    object.value[0] = obj->obj_flags.value[0];
    object.value[1] = obj->obj_flags.value[1];
    object.value[2] = obj->obj_flags.value[2];
    if (light_mode == light_save_mode::clear_lit) {
        object.value[3] = 0;
    } else {
        object.value[3] = obj->obj_flags.value[3];
    }
    object.value[4] = obj->obj_flags.value[4];
    object.extra_flags = obj->obj_flags.extra_flags;
    object.weight = stored_weight;
    object.timer = obj->obj_flags.timer;
    object.bitvector = obj->obj_flags.bitvector;
    object.loaded_by = obj->loaded_by;
    for (int index = 0; index < MAX_OBJ_AFFECT; index++)
        object.affected[index] = obj->affected[index];
    object.wear_pos = pos;

    // Stash the player_id in extra_flags for scalps, since we have an array of shorts and player
    // ids can exceed that.  Scalp loading knows how to interpret this, and assigns the in-game object
    // an extra_flags of 0.
    if (object.item_number == generic_scalp) {
        object.extra_flags = obj->obj_flags.value[4];
    }

    obj_file_extra extra {};
    extra.version = obj->obj_flags.version;
    for (int index = 0; index < MAX_OBJ_ENCHANT; index++)
        extra.enchants[index] = obj->enchants[index];
    const bool enchanted = count_object_enchants(obj) > 0;
    if (enchanted)
        object.item_number_deprecated = ENCHANTED_ID_VALUE;
    else if (extra.version != 0)
        object.item_number_deprecated = VERSIONED_ID_VALUE;

    if (fwrite(&object, sizeof(obj_file_elem), 1, fl) < 1) {
        perror("Writing crash data Crash_obj2store");
        return 0;
    }
    if (enchanted && fwrite(&extra, sizeof(extra), 1, fl) < 1) {
        perror("Writing crash data Crash_obj2store");
        return 0;
    }
    if (!enchanted && extra.version != 0 && fwrite(&extra.version, sizeof(extra.version), 1, fl) < 1) {
        perror("Writing crash data Crash_obj2store");
        return 0;
    }

    return 1;
}

// Returns the total weight of unrentable items contained beneath <obj> without mutating anything.
int unrentable_contained_weight(const obj_data* obj)
{
    int weight = 0;
    for (const obj_data* child = obj->contains; child; child = child->next_content) {
        if (Crash_is_unrentable(child)) {
            weight += GET_OBJ_WEIGHT(child);
        } else {
            weight += unrentable_contained_weight(child);
        }
    }
    return weight;
}

bool save_rentable_objects(const obj_data* obj, int pos, FILE* fl);

// Serializes one rentable item and its rentable contents without mutating live object weights.
bool save_rentable_item(const obj_data* item, int pos, light_save_mode light_mode, FILE* fl)
{
    if (!item || Crash_is_unrentable(item)) {
        return true;
    }

    const int stored_weight = GET_OBJ_WEIGHT(item) - unrentable_contained_weight(item);
    if (!write_obj_to_store(item, pos, stored_weight, light_mode, fl)) {
        return false;
    }

    const int child_pos = std::max(pos, MAX_WEAR);
    return save_rentable_objects(item->contains, child_pos + 1, fl);
}

// Serializes <obj> and its siblings (skipping unrentables and their contents) without mutating
// live object weights.
bool save_rentable_objects(const obj_data* obj, int pos, FILE* fl)
{
    for (const obj_data* current = obj; current; current = current->next_content) {
        if (!save_rentable_item(current, pos, light_save_mode::preserve, fl)) {
            return false;
        }
    }
    return true;
}

// True when unequip_char will turn off <worn> on rent, matching its HOLD-slot and light guards.
bool should_clear_worn_light_on_rent(const char_data* wearer, const obj_data* worn, int slot)
{
    return wearer->in_room != NOWHERE
        && !(slot == HOLD && !CAN_WEAR(worn, ITEM_HOLD))
        && GET_ITEM_TYPE(worn) == ITEM_LIGHT
        && worn->obj_flags.value[2] != 0
        && worn->obj_flags.value[3] > 0;
}

// Removes a temporary rent file if present, logging any unexpected filesystem error.
void remove_temp_file(const std::filesystem::path& temp_path)
{
    std::error_code error;
    std::filesystem::remove(temp_path, error);
    if (error && error != std::errc::no_such_file_or_directory) {
        const std::string temp_path_string = temp_path.string();
        const std::string error_message = error.message();
        snprintf(buf1, sizeof(buf1), "SYSERR: unable to remove temp rent file '%s': %s",
            temp_path_string.c_str(), error_message.c_str());
        log(buf1);
    }
}

} // namespace

// Serializes one obj_data (and optional version/enchant obj_file_extra) to fl at wear/container
// position pos; returns 1 on success, 0 on write error.
int Crash_obj2store(const obj_data* obj, const char_data* ch,
    int pos, FILE* fl)
{
    return write_obj_to_store(obj, pos, obj->obj_flags.weight, light_save_mode::preserve, fl);
}

int Crash_save(const struct obj_data* obj, const struct char_data* ch, int pos, FILE* fp);
void Crash_restore_weight(const struct obj_data* obj);

// The mob saved as <follower>'s mount, which login brings back to follow it: its first follower
// when that is an NPC, otherwise the mount it rides as first rider. Null when neither.
static const char_data* recorded_mount(const char_data* follower)
{
    const follow_type* first_following = follower->followers;
    if (first_following && IS_NPC(first_following->follower)) {
        return first_following->follower;
    }

    if (IS_RIDING(follower) && follower->mount_data.mount->mount_data.rider == follower) {
        return follower->mount_data.mount;
    }
    return nullptr;
}

// The NPC mount <follower> rides when it is the one saved as its mount; null otherwise.
static char_data* recorded_ridden_mount(const char_data* follower)
{
    if (!IS_RIDING(follower)) {
        return nullptr;
    }
    char_data* mount = follower->mount_data.mount;
    if (recorded_mount(follower) != mount || !IS_NPC(mount)) {
        return nullptr;
    }
    return mount;
}

// Writes all in-room NPC followers (with mount vnum and rentable equipment), any ridden mount,
// and the -17 follower sentinel to fp.
void Crash_follower_save(const struct char_data* ch, FILE* fp)
{
    extern struct index_data* mob_index;
    struct follow_type *k, *next_fol;
    struct follower_file_elem fol_elem, dummy_fol;
    int x;
    struct obj_file_elem dummy_object;

    dummy_object.item_number = SENTINEL_ITEM_ID_VALUE;
    dummy_object.item_number_deprecated = DEPRECATED_ID_VALUE;
    for (k = ch->followers; k; k = next_fol) {
        next_fol = k->next;
        if (!IS_NPC(k->follower))
            continue;
        if (k->follower->in_room != ch->in_room)
            continue;
        fol_elem.fol_vnum = mob_index[k->follower->nr].virt;
        fol_elem.mount_vnum = 0;
        const char_data* saved_mount = recorded_mount(k->follower);
        if (saved_mount) {
            fol_elem.mount_vnum = mob_index[saved_mount->nr].virt;
        }
        fol_elem.wimpy = k->follower->specials2.wimp_level;
        fol_elem.exp = k->follower->points.exp;
        if (MOB_FLAGGED(k->follower, MOB_ORC_FRIEND))
            fol_elem.flag_config = FOL_ORC_FRIEND;
        else if (affected_by_spell(k->follower, SKILL_TAME))
            fol_elem.flag_config = FOL_TAMED;
        else if (MOB_FLAGGED(k->follower, MOB_PET))
            fol_elem.flag_config = FOL_GUARDIAN;
        else
            fol_elem.flag_config = FOL_MOUNT;
        fol_elem.spare1 = 0;
        fol_elem.spare2 = 0;
        if (fwrite(&fol_elem, sizeof(struct follower_file_elem), 1, fp) < 1) {
            perror("Writing crash data Crash_follower_save");
            return;
        }
        for (x = 0; x < MAX_WEAR; x++) {
            if (k->follower->equipment[x] && !Crash_is_unrentable(k->follower->equipment[x])) {
                if (!Crash_save(k->follower->equipment[x], k->follower, x, fp)) {
                    /* the caller owns fp and closes it; closing it here too was a double fclose */
                    return;
                }
                Crash_restore_weight(k->follower->equipment[x]); /* as for the player's own gear */
            }
        }
        if (fwrite(&dummy_object, sizeof(struct obj_file_elem), 1, fp) < 1) {
            perror("Writing dummy_object Crash_follower_save");
            return;
        }
    }
    if (IS_RIDING(ch)) {
        fol_elem.fol_vnum = mob_index[ch->mount_data.mount->nr].virt;
        fol_elem.mount_vnum = 0;
        fol_elem.wimpy = 0;
        fol_elem.exp = 0;
        fol_elem.spare1 = 0;
        fol_elem.spare2 = 0;
        fol_elem.flag_config = 0;
        if (fwrite(&fol_elem, sizeof(struct follower_file_elem), 1, fp) < 1) {
            perror("Writing crash data Crash_follower_save ch->mount");
            return;
        }
        if (fwrite(&dummy_object, sizeof(struct obj_file_elem), 1, fp) < 1) {
            perror("Writing crash data Crash_follower_save mount dummy_object");
            return;
        }
    }
    dummy_fol.fol_vnum = -17;
    if (fwrite(&dummy_fol, sizeof(struct follower_file_elem), 1, fp) < 1) {
        perror("Writing crash data Crash_follower_save");
        return;
    }
}

// Loads the followers saved in <fp> for <ch> into its room, following it, with their gear put on
// quietly: none of the gear's spells is cast.
void Crash_follower_load(struct char_data* ch, FILE* fp)
{
    std::vector<held_follower> followers;
    read_followers(ch, fp, followers);
    for (held_follower& held : followers) {
        bring_in_follower(ch, held);
        finish_follower(ch, held);
    }
}

// Appends the followers saved in <object_file> for <leader> to <out_followers>, in load order,
// holding each with its gear (held_follower). Stops at the end of the follower records, or where
// one cannot be read.
static void read_followers(char_data* leader, FILE* object_file,
    std::vector<held_follower>& out_followers)
{
    struct follower_file_elem follower_record;
    struct obj_file_elem object;

    do {
        // object_file stays open on every way out: the caller closes it.
        if (!read_crashsave_record(object_file, &follower_record, sizeof(struct follower_file_elem),
                1, "reading follower data in read_followers")) {
            return;
        }
        if (follower_record.fol_vnum == -17) {
            break;
        }
        const int prototype_number = real_mobile(follower_record.fol_vnum);
        if (prototype_number < 0) {
            sprintf(buf,
                "SYSERR: follower vnum %d of %s has no prototype; later followers are not loaded.",
                follower_record.fol_vnum, GET_NAME(leader));
            log(buf);
            break;
        }
        char_data* follower = read_mobile(prototype_number, REAL);
        if (!follower) {
            sprintf(buf,
                "SYSERR: follower vnum %d of %s could not be read; later followers are not loaded.",
                follower_record.fol_vnum, GET_NAME(leader));
            log(buf);
            break;
        }
        out_followers.push_back(held_follower { follower, { }, follower_record, false,
            poison_before_gear::absent });
        held_follower& held = out_followers.back();

        while (true) {
            obj_file_extra object_extra;
            if (!read_crashsave_object(object_file, &object, &object_extra,
                    "reading follower object data in read_followers")) {
                return;
            }

            if (object.item_number_deprecated != DEPRECATED_ID_VALUE) {
                object.item_number = object.item_number_deprecated;
                object.item_number_deprecated = DEPRECATED_ID_VALUE;
            }

            if (object.item_number == SENTINEL_ITEM_ID_VALUE)
                break;

            if (object.wear_pos >= MAX_WEAR || object.wear_pos < 0)
                continue;

            obj_data* item = Crash_obj2char(held.follower, &object, object_extra, leader);
            if (!item) {
                sprintf(buf, "LOAD ERROR, equipment lost for follower of %s.", GET_NAME(leader));
                log(buf);
                return;
            }
            held.gear.push_back(held_item { item, object.wear_pos });
        }
        held.record_complete = true;
    } while (1);
}

// Puts <held>'s follower into the room <leader> stands in, which must be a real one, and dresses
// it quietly in its held gear, as its leader's gear went on (Crash_load). Returns the follower.
static char_data* bring_in_follower(char_data* leader, held_follower& held)
{
    char_data* follower = held.follower;
    char_to_room(follower, leader->in_room);
    held.prior_poison = IS_AFFECTED(follower, AFF_POISON) ? poison_before_gear::present
                                                          : poison_before_gear::absent;
    for (const held_item& worn : held.gear) {
        equip_loaded_item(follower, worn.item, worn.slot, leader);
    }
    held.gear.clear();
    return follower;
}

// Makes <held>'s follower, now in <leader>'s room, the follower its record says: charmed, tamed,
// recruited or a guardian, made to follow <leader>, and given the mount it rode in on. One whose
// record was not read whole is left following nobody.
static void finish_follower(char_data* leader, const held_follower& held)
{
    if (!held.record_complete) {
        return;
    }

    char_data* follower = held.follower;
    struct affected_type charm_affect { };

    switch (held.record.flag_config) {
    case FOL_ORC_FRIEND:
        charm_affect.type = SKILL_RECRUIT;
        charm_affect.duration = -1;
        charm_affect.modifier = 0;
        charm_affect.location = APPLY_NONE;
        charm_affect.bitvector = AFF_CHARM;
        affect_to_char(follower, &charm_affect);
        SET_BIT(MOB_FLAGS(follower), MOB_PET);
        break;

    case FOL_TAMED: {
        charm_affect.type = SKILL_TAME;
        charm_affect.duration = -1;
        charm_affect.modifier = 0;
        charm_affect.location = APPLY_NONE;
        charm_affect.bitvector = AFF_CHARM;
        affect_to_char(follower, &charm_affect);
        SET_BIT(MOB_FLAGS(follower), MOB_PET);

        // If the mob tame is flagged as aggressive and the mob is tamed,
        // assume that the mob has been calmed and add that spell effect to it.
        if (MOB_FLAGGED(follower, MOB_AGGRESSIVE)) {
            affected_type calm_affect { };
            calm_affect.type = SKILL_CALM;
            calm_affect.duration = -1;
            calm_affect.modifier = 0;
            calm_affect.location = APPLY_NONE;
            calm_affect.bitvector = 0;
            affect_to_char(follower, &calm_affect);
        }

        if (GET_SPEC(leader) == PLRSPEC_PETS) {
            follower->abilities.str += 2;
            follower->tmpabilities.str += 2;
            follower->constabilities.str += 2;
            follower->points.ENE_regen += 40;
            follower->points.damage += 2;
        }

    } break;

    case FOL_GUARDIAN: {
        extern int scale_guardian(int, const char_data*, char_data*, bool);
        SET_BIT(follower->specials.affected_by, AFF_CHARM);
        SET_BIT(MOB_FLAGS(follower), MOB_PET);
        const int guardian_type = get_guardian_type(leader->player.race, follower);
        scale_guardian(guardian_type, leader, follower, true);
        reset_damage_meter(*follower);
    } break;

    case FOL_MOUNT: {
        // If the prototype mount is flagged as aggressive but the mob is a mount,
        // assume that the mob has been calmed and add that spell effect to it.
        if (MOB_FLAGGED(follower, MOB_AGGRESSIVE)) {
            affected_type calm_affect { };
            calm_affect.type = SKILL_CALM;
            calm_affect.duration = -1;
            calm_affect.modifier = 0;
            calm_affect.location = APPLY_NONE;
            calm_affect.bitvector = 0;
            affect_to_char(follower, &calm_affect);
        }
    } break;
    }
    REMOVE_BIT(MOB_FLAGS(follower), MOB_SPEC);
    follower->specials.store_prog_number = 0;
    REMOVE_BIT(MOB_FLAGS(follower), MOB_AGGRESSIVE);
    REMOVE_BIT(MOB_FLAGS(follower), MOB_STAY_ZONE);
    follower->specials2.pref = 0;
    add_follower(follower, leader, FOLLOW_MOVE);
    const int mount_number = real_mobile(held.record.mount_vnum);
    if (mount_number > 0) {
        char_data* mount = read_mobile(mount_number, REAL);
        if (!mount) {
            sprintf(buf, "SYSERR: mount vnum %d of %s could not be read.", held.record.mount_vnum,
                GET_NAME(leader));
            log(buf);
            return;
        }
        char_to_room(mount, leader->in_room);
        add_follower(mount, follower, FOLLOW_MOVE);
    }
}

// Drops from <held>'s gear every item <freed> says was freed while it was held.
static void forget_freed_gear(held_follower& held, const freed_log& freed)
{
    auto was_freed = [&freed](const held_item& unworn) -> bool {
        return freed.contains(unworn.item);
    };
    const auto first_freed = std::remove_if(held.gear.begin(), held.gear.end(), was_freed);
    held.gear.erase(first_freed, held.gear.end());
}

// Removes from the game the gear still held for <held>'s follower.
static void extract_held_gear(held_follower& held)
{
    for (const held_item& unworn : held.gear) {
        extract_obj(unworn.item);
    }
    held.gear.clear();
}

// Removes from the game the followers in <followers> from <first> on, which are still held, and
// their held gear, passing over whatever <freed> says is gone already. Each is in no room, so its
// gear is destroyed with it, as extract_char destroys the belongings of anyone in no room.
static void extract_held_followers(std::vector<held_follower>& followers, size_t first,
    const freed_log& freed)
{
    for (size_t index = first; index < followers.size(); index++) {
        held_follower& held = followers[index];
        forget_freed_gear(held, freed);
        extract_held_gear(held);
        if (!freed.contains(held.follower)) {
            extract_char(held.follower);
        }
    }
}

[[nodiscard]] static bool extract_followers(const struct char_data* ch);

// Removes <npc> from the game as a rent does, quietly taking off its gear before removing what it
// carries, its own NPC followers, and its recorded_ridden_mount.
static void extract_rented_npc(char_data* npc)
{
    char_data* ridden_mount = recorded_ridden_mount(npc);
    const freed_watch mount_watch(ridden_mount);
    if (extract_worn_gear(npc, gear_change::quiet)) {
        extract_carried_objects(npc);
        if (extract_followers(npc)) {
            extract_char(npc);
        }
    }

    if (ridden_mount != nullptr && !mount_watch.freed()) {
        extract_rented_npc(ridden_mount);
    }
}

// Removes <ch>'s NPC followers from the game as a rent does (extract_rented_npc).
// Returns false if <ch> was freed during removal; the caller must not touch it again.
[[nodiscard]] static bool extract_followers(const struct char_data* ch)
{
    freed_watch leader_watch(ch);
    const follow_type* following = ch->followers;
    while (following) {
        char_data* follower = following->follower;
        if (!IS_NPC(follower)) {
            following = following->next;
            continue;
        }

        // Every path takes <follower> out of the game, so the walk ends.
        extract_rented_npc(follower);

        if (leader_watch.freed()) {
            return false;
        }

        // Removing the follower can unlink or free follow records, so restart the walk.
        following = ch->followers;
    }
    return true;
}

// Reads board read pointers and null-terminated aliases (up to MAX_ALIAS + 1) from fp into ch;
// returns TRUE at terminator, FALSE on I/O error or non-positive command length.
int Crash_alias_load(struct char_data* ch, FILE* fp)
{
    struct alias_list *list = NULL, *list2;
    int tmp, count;

    GET_ALIAS(ch) = 0;
    count = 0;
    tmp = 0;
    if (!read_crashsave_record(fp, ch->specials.board_point, sizeof(sh_int), MAX_MAXBOARD, "reading board points in Crash_alias_load"))
        return FALSE;
    do {
        CREATE1(list2, alias_list);
        if (!read_crashsave_record(fp, &(list2->keyword), 20, 1, "reading alias keyword in Crash_alias_load")) {
            RELEASE(list2);
            return FALSE;
        }
        // The legacy field is 20 raw bytes, so a keyword that fills it arrives with
        // no terminator of its own; keep only the characters that can be stored.
        list2->keyword[MAX_ALIAS_KEYWORD_LENGTH] = '\0';
        if (!*(list2->keyword)) {
            RELEASE(list2);
            return TRUE;
        }
        if (!read_crashsave_record(fp, &tmp, sizeof(int), 1, "reading alias length in Crash_alias_load")) {
            RELEASE(list2);
            return FALSE;
        }
        if (tmp <= 0) {
            log("Alias_load error!");
            RELEASE(list2);
            return FALSE;
        }
        CREATE(list2->command, char, tmp + 1);
        if (!read_crashsave_record(fp, list2->command, tmp, 1, "reading alias command in Crash_alias_load")) {
            RELEASE(list2->command);
            RELEASE(list2);
            return FALSE;
        }
        list2->command[tmp] = '\0';
        if (count > MAX_ALIAS) { // We should have a create_alias function
            RELEASE(list2->command);
            RELEASE(list2); // to take care of this stuff
            continue;
        }
        if (GET_ALIAS(ch) == 0)
            list = GET_ALIAS(ch) = list2;
        else {
            list->next = list2;
            list = list->next;
        }
        count++;
    } while (1);
}

// Writes the object sentinel (-17), board read pointers, all character aliases, and the 20-byte
// zero alias terminator to fp; returns TRUE on success.
int Crash_alias_save(const struct char_data* ch, FILE* fp)
{
    static struct obj_data dummy_obj;
    struct alias_list* list;
    int tmp, tmp2;

    dummy_obj.item_number = -17;

    if (!Crash_obj2store(&dummy_obj, ch, -1, fp))
        return FALSE;

    fwrite(ch->specials.board_point, sizeof(sh_int), MAX_MAXBOARD, fp);

    if (ch->specials.alias) {

        for (list = ch->specials.alias; list; list = list->next) {
            if (fwrite(&(list->keyword), 20, 1, fp) < 1) {
                perror("Writing crash data Crash_alias_save 1");
                return FALSE;
            }
            tmp = strlen(list->command);

            if (tmp <= 0)
                continue;

            if (fwrite(&(tmp), sizeof(int), 1, fp) < 1) {
                perror("Writing crash data Crash_alias_save 2");
                return FALSE;
            }

            if (fwrite(list->command, tmp, 1, fp) < 1) {
                perror("Writing crash data Crash_alias_save 3");
                return FALSE;
            }
        }
    }

    tmp2 = 0;
    for (tmp = 0; tmp < 20; tmp++) {
        if (fwrite(&tmp2, 1, 1, fp) < 1) {
            perror("Writing crash data Crash_alias_save 4");
            return FALSE;
        }
    }
    return TRUE;
}

// Recursively writes obj, its contents (at max(pos, MAX_WEAR) + 1), and siblings to fp,
// subtracting each saved item's weight from parent containers (follow with Crash_restore_weight).
int Crash_save(const struct obj_data* obj, const struct char_data* ch, int pos, FILE* fp)
{
    struct obj_data* tmp;
    int result, tmpos;

    if (!obj)
        return TRUE;

    if (obj) {
        result = Crash_obj2store(obj, ch, pos, fp);
        if (!result) {
            printf("could not store.\n");
            return 0;
        }

        tmpos = (pos < MAX_WEAR) ? MAX_WEAR : pos;
        Crash_save(obj->contains, ch, tmpos + 1, fp);
        Crash_save(obj->next_content, ch, pos, fp);

        for (tmp = obj->in_obj; tmp; tmp = tmp->in_obj)
            GET_OBJ_WEIGHT(tmp) -= GET_OBJ_WEIGHT(obj);
    }

    return TRUE;
}

// Recursively restores container weights subtracted by Crash_save.
void Crash_restore_weight(const struct obj_data* obj)
{
    if (obj) {
        Crash_restore_weight(obj->contains);
        Crash_restore_weight(obj->next_content);
        if (obj->in_obj)
            GET_OBJ_WEIGHT(obj->in_obj) += GET_OBJ_WEIGHT(obj);
    }
}

void Crash_extract_objs(struct obj_data* obj)
{
    if (obj) {
        Crash_extract_objs(obj->contains);
        Crash_extract_objs(obj->next_content);
        extract_obj(obj);
    }
}

int Crash_is_unrentable(const struct obj_data* obj)
{
    if (!obj)
        return 0;

    if (IS_SET(obj->obj_flags.extra_flags, ITEM_NORENT) || (obj->obj_flags.cost_per_day < -1) || (obj->item_number <= -1) || (GET_ITEM_TYPE(obj) == ITEM_KEY))
        return 1;

    return 0;
}

void Crash_extract_norents(struct obj_data* obj)
{
    if (obj) {
        Crash_extract_norents(obj->contains);
        Crash_extract_norents(obj->next_content);
        if (Crash_is_unrentable(obj))
            extract_obj(obj);
    }
}

// Saves a player's carried items, worn gear, aliases, and followers with rent_code, refreshes
// the account-backed object copy when completely written, and clears PLR_CRASH. Returns whether both
// copies were written whole.
bool Crash_crashsave(struct char_data* ch, int rent_code)
{
    struct rent_info rent {};
    int j;
    FILE* fp;

    if (IS_NPC(ch))
        return false;

    if (!(fp = Crash_get_file_by_name(GET_NAME(ch), "wb"))) {
        log("Couldn't open save file.");
        return false;
    }
    rent.rentcode = rent_code;

    rent.time = time(0);
    if (!Crash_write_rentcode(ch, fp, &rent)) {
        log("crashsave: mark1");
        fclose(fp);
        return false;
    }
    if (!Crash_save(ch->carrying, ch, MAX_WEAR, fp)) {
        fclose(fp);
        log("crashsave: mark2");
        return false;
    }
    Crash_restore_weight(ch->carrying);

    for (j = 0; j < MAX_WEAR; j++)
        if (ch->equipment[j]) {
            if (!Crash_save(ch->equipment[j], ch, j, fp)) {
                fclose(fp);
                return false;
            }
            Crash_restore_weight(ch->equipment[j]);
        }
    const bool wrote_aliases = Crash_alias_save(ch, fp);
    Crash_follower_save(ch, fp);
    const bool written = !ferror(fp); /* fclose only reports the last flush */
    const bool closed = fclose(fp) == 0;
    /* Only a file written whole is copied to the account: a cut-off one could
     * still parse (refresh is tolerant of a missing follower section) and
     * would replace the account's good copy with a short one. */
    const bool refreshed = wrote_aliases && written && closed && refresh_account_backed_object_file(ch);
    if (refreshed)
        ch->specials.saved_object_file = true; /* see structs.h */
    REMOVE_BIT(PLR_FLAGS(ch), PLR_CRASH);
    return refreshed;
}

// Writes to path the object file of a player with <ch>'s aliases and no gear or followers. Returns
// false, perhaps leaving part of the file, when it cannot be written whole.
static bool write_object_file_without_belongings(char_data* ch, const std::string& path)
{
    FILE* file = fopen(path.c_str(), "wb");
    if (!file) {
        return false;
    }

    rent_info rent { };
    rent.rentcode = RENT_CRASH;
    rent.time = time(0);
    follower_file_elem no_more_followers { };
    no_more_followers.fol_vnum = -17;
    const bool written = Crash_write_rentcode(ch, file, &rent) && Crash_alias_save(ch, file)
        && fwrite(&no_more_followers, sizeof(no_more_followers), 1, file) == 1 && !ferror(file);
    const bool closed = fclose(file) == 0;
    return written && closed;
}

bool Crash_save_without_belongings(char_data* ch)
{
    char filename[MAX_INPUT_LENGTH];
    if (IS_NPC(ch) || !Crash_get_filename(GET_NAME(ch), filename)) {
        return false;
    }

    // The account's copy is written from the temporary file, so that a failure leaves both copies.
    const std::filesystem::path temp_path(std::string(filename) + ".tmp");
    std::string object_bytes;
    std::string error_message;
    if (!write_object_file_without_belongings(ch, temp_path.string())
        || !read_binary_file_contents(temp_path.string().c_str(), &object_bytes)
        || !account::write_linked_character_object_file(".", GET_NAME(ch), object_bytes, &error_message)) {
        const std::string reason = error_message.empty() ? "the object file could not be written"
                                                         : account::obfuscate_account_emails_in_error(error_message);
        vmudlog(BRF, "SYSERR: could not save %s without belongings: %s", GET_NAME(ch), reason.c_str());
        remove_temp_file(temp_path);
        return false;
    }

    std::error_code rename_error;
    std::filesystem::rename(temp_path, filename, rename_error);
    if (rename_error) {
        vmudlog(BRF, "SYSERR: could not replace the object file of %s: %s", GET_NAME(ch), rename_error.message().c_str());
        remove_temp_file(temp_path);
        return false;
    }

    REMOVE_BIT(PLR_FLAGS(ch), PLR_CRASH);
    return true;
}

// Quietly removes the unrentable items <wearer> wears and those inside its gear.
static void Crash_extract_worn_norents(struct char_data* wearer)
{
    for (int slot = 0; slot < MAX_WEAR; ++slot) {
        obj_data* worn = wearer->equipment[slot];
        if (!worn) {
            continue;
        }

        Crash_extract_norents(worn->contains);
        if (Crash_is_unrentable(worn)) {
            obj_data* removed = unequip_char(wearer, slot, gear_change::quiet);
            extract_obj(removed);
        }
    }
}

// Strips unrentables, writes a RENT_TIMEDOUT object save for an idle player, refreshes the
// account-backed copy, and extracts carried items.
void Crash_idlesave(struct char_data* ch)
{
    char buf[MAX_INPUT_LENGTH];
    struct rent_info rent {};
    int j;
    int cost;
    FILE* fp;

    if (IS_NPC(ch))
        return;

    if (!Crash_get_filename(GET_NAME(ch), buf))
        return;
    if (!(fp = fopen(buf, "w+b")))
        return;

    Crash_extract_norents(ch->carrying);
    Crash_extract_worn_norents(ch);

    cost = 0;

    rent.net_cost_per_hour = cost;

    rent.rentcode = RENT_TIMEDOUT;
    rent.time = time(0);
    rent.gold = GET_GOLD(ch);
    if (!Crash_write_rentcode(ch, fp, &rent)) {
        fclose(fp);
        return;
    }

    // Bug: calls Crash_save (which decrements parent container weights) without calling
    // Crash_restore_weight afterwards.
    if (!Crash_save(ch->carrying, ch, MAX_WEAR, fp)) {
        fclose(fp);
        return;
    }
    for (j = 0; j < MAX_WEAR; j++)
        if (ch->equipment[j]) {
            if (!Crash_save(ch->equipment[j], ch, j, fp)) {
                fclose(fp);
                return;
            }
    }
    Crash_alias_save(ch, fp);
    fclose(fp);
    refresh_account_backed_object_file(ch);

    Crash_extract_objs(ch->carrying);
}

// Writes <ch>'s rent object file to a sibling .tmp file without mutating live objects,
// atomically renames it into place, and refreshes the account-backed copy on success.
// Returns false on any I/O, close, or rename failure, leaving <filename> untouched.
[[nodiscard]] static bool write_rent_object_file(
    struct char_data* ch, const char* filename, int cost)
{
    const std::filesystem::path target_path(filename);
    const std::filesystem::path temp_path(std::string(filename) + ".tmp");
    const std::string temp_path_string = temp_path.string();

    FILE* fp = fopen(temp_path_string.c_str(), "w+b");
    if (!fp) {
        snprintf(buf1, sizeof(buf1), "SYSERR: unable to open temp rent file '%s' for %s: %s",
            temp_path_string.c_str(), GET_NAME(ch), strerror(errno));
        log(buf1);
        return false;
    }

    rent_info rent { };
    rent.net_cost_per_hour = cost;
    rent.rentcode = RENT_RENTED;
    rent.time = time(0);
    rent.gold = GET_GOLD(ch);
    if (!Crash_write_rentcode(ch, fp, &rent)) {
        snprintf(buf1, sizeof(buf1), "SYSERR: unable to write rent header to '%s' for %s.",
            temp_path_string.c_str(), GET_NAME(ch));
        log(buf1);
        fclose(fp);
        remove_temp_file(temp_path);
        return false;
    }

    if (!save_rentable_objects(ch->carrying, MAX_WEAR, fp)) {
        snprintf(buf1, sizeof(buf1), "SYSERR: unable to save carried items to '%s' for %s.",
            temp_path_string.c_str(), GET_NAME(ch));
        log(buf1);
        fclose(fp);
        remove_temp_file(temp_path);
        return false;
    }

    for (int slot = 0; slot < MAX_WEAR; ++slot) {
        const obj_data* worn = ch->equipment[slot];
        if (!worn || Crash_is_unrentable(worn)) {
            continue;
        }

        light_save_mode light_mode = light_save_mode::preserve;
        if (should_clear_worn_light_on_rent(ch, worn, slot)) {
            light_mode = light_save_mode::clear_lit;
        }

        if (!save_rentable_item(worn, slot, light_mode, fp)) {
            snprintf(buf1, sizeof(buf1),
                "SYSERR: unable to save worn item (slot %d) to '%s' for %s.", slot,
                temp_path_string.c_str(), GET_NAME(ch));
            log(buf1);
            fclose(fp);
            remove_temp_file(temp_path);
            return false;
        }
    }

    if (!Crash_alias_save(ch, fp)) {
        snprintf(buf1, sizeof(buf1), "SYSERR: unable to save aliases to '%s' for %s.",
            temp_path_string.c_str(), GET_NAME(ch));
        log(buf1);
        fclose(fp);
        remove_temp_file(temp_path);
        return false;
    }

    Crash_follower_save(ch, fp);
    if (ferror(fp)) {
        snprintf(buf1, sizeof(buf1), "SYSERR: error writing followers to '%s' for %s.",
            temp_path_string.c_str(), GET_NAME(ch));
        log(buf1);
        fclose(fp);
        remove_temp_file(temp_path);
        return false;
    }

    if (fclose(fp) != 0) {
        const int close_errno = errno;
        snprintf(buf1, sizeof(buf1), "SYSERR: unable to close temp rent file '%s' for %s: %s",
            temp_path_string.c_str(), GET_NAME(ch), strerror(close_errno));
        log(buf1);
        remove_temp_file(temp_path);
        return false;
    }

    std::error_code rename_error;
    std::filesystem::rename(temp_path, target_path, rename_error);
    if (rename_error) {
        const std::string rename_error_message = rename_error.message();
        snprintf(buf1, sizeof(buf1),
            "SYSERR: unable to rename rent file '%s' to '%s' for %s: %s",
            temp_path_string.c_str(), filename, GET_NAME(ch), rename_error_message.c_str());
        log(buf1);
        remove_temp_file(temp_path);
        return false;
    }

    refresh_account_backed_object_file(ch);
    return true;
}

// Saves <ch>'s rent file atomically without mutating live objects, then quietly destroys what it
// wears and carries and removes its NPC followers.
// Returns false if saving fails (leaving <ch>, its gear, unrentables, lights, and followers
// untouched in game) or if teardown frees <ch>; callers must not touch <ch> after false.
[[nodiscard]] bool Crash_rentsave(struct char_data* ch, int cost)
{
    char buf[MAX_INPUT_LENGTH];

    if (IS_NPC(ch)) {
        return true;
    }

    if (!Crash_get_filename(GET_NAME(ch), buf)) {
        snprintf(buf1, sizeof(buf1), "SYSERR: no rent file name for %s.", GET_NAME(ch));
        log(buf1);
        send_to_char("Sorry, your belongings could not be stored right now.\n\r", ch);
        return false;
    }

    if (!write_rent_object_file(ch, buf, cost)) {
        send_to_char("Sorry, your belongings could not be stored right now.\n\r", ch);
        return false;
    }

    if (!extract_worn_gear(ch, gear_change::quiet)) {
        return false;
    }

    if (!extract_followers(ch)) {
        return false;
    }

    Crash_extract_objs(ch->carrying);
    return true;
}

/* ************************************************************************
 * Routines used for the "Offer"                                           *
 ************************************************************************* */

int Crash_report_unrentables(struct char_data* ch, struct char_data* recep,
    const struct obj_data* obj)
{
    int has_norents = 0;

    if (obj) {
        if (Crash_is_unrentable(obj)) {
            has_norents = 1;
            /* A string, because a short description has no length limit. It is kept between calls
               so its buffer is reused, not reallocated for every unrentable item; the game is
               single-threaded, and act() is done with it before the recursion below. */
            static std::string refusal;
            refusal = "$n tells you, 'You cannot store ";
            refusal += OBJS(obj, ch);
            refusal += ".'";
            act(refusal.c_str(), FALSE, recep, 0, ch, TO_VICT);
        }
        has_norents += Crash_report_unrentables(ch, recep, obj->contains);
        has_norents += Crash_report_unrentables(ch, recep, obj->next_content);
    }

    return has_norents;
}

void Crash_report_rent(const struct char_data* ch, const struct char_data* recep,
    const struct obj_data* obj, long* cost, long* nitems, int factor)
{
    if (obj) {
        if (!Crash_is_unrentable(obj)) {
            (*nitems)++;
            *cost += MAX(0, (cost_per_day(obj) >> 1) * factor);
        }
        Crash_report_rent(ch, recep, obj->contains, cost, nitems, factor);
        Crash_report_rent(ch, recep, obj->next_content, cost, nitems, factor);
    }
}

// Checks unrentables and computes/displays a rent quote (mode == FALSE suppresses success output).
// Returns 0, or -1 if unrentables exist or nothing is carried (the affordability check is
// disabled because totalcost is zeroed).
int Crash_offer_rent(struct char_data* ch, struct char_data* receptionist,
    int factor, char mode)
{
    char buf[MAX_INPUT_LENGTH];
    int i;
    long totalcost = 0, numitems = 0, norent = 0, timeval;

    norent = Crash_report_unrentables(ch, receptionist, ch->carrying);
    for (i = 0; i < MAX_WEAR; i++)
        norent += Crash_report_unrentables(ch, receptionist, ch->equipment[i]);

    /* they've got norent objects */
    if (norent)
        return -1;

    i = 0;

    totalcost = ch->player.level * factor;

    Crash_report_rent(ch, receptionist, ch->carrying, &totalcost,
        &numitems, factor);

    for (i = 0; i < MAX_WEAR; i++)
        Crash_report_rent(ch, receptionist, ch->equipment[i], &totalcost,
            &numitems, factor);

    /* nothing worth renting with */
    if (!numitems) {
        act("$n tells you, 'But you are not carrying anything!  Just quit!'",
            FALSE, receptionist, 0, ch, TO_VICT);
        return -1;
    }

    /* RENT FORMULA */
    if (mode) {
        sprintf(buf, "$n tells you, 'It will cost you %s%s.'",
            money_message(totalcost * RENT_HALFTIME * 24 / (RENT_HALFTIME + 24)),
            (factor == RENT_FACTOR ? " for the first day" : ""));
        act(buf, FALSE, receptionist, 0, ch, TO_VICT);
    }
    // Rent is free for now. A cost of 0 lasts anyone a lifetime, even someone below zero gold.
    totalcost = 0;
    if (totalcost > 0 && GET_GOLD(ch) < RENT_HALFTIME * totalcost)
        timeval = RENT_HALFTIME * GET_GOLD(ch) / totalcost / (RENT_HALFTIME - GET_GOLD(ch) / totalcost);
    else
        timeval = 99999;

    if (!timeval) {
        act("$n tells you, 'You haven't enough money to rent.'",
            FALSE, receptionist, 0, ch, TO_VICT);
        return -1;
    }

    if (mode) {
        do {
            if (timeval >= 99999) {
                sprintf(buf, "$n tells you, 'You have enough gold "
                             "for a lifetime of rent.'");
                break;
            }
            if (timeval < 24) {
                sprintf(buf, "$n tells you, 'You have enough gold "
                             "for %ld hour%s of rent.'",
                    timeval,
                    (timeval == 1) ? "" : "s");
                break;
            }

            timeval /= 24;

            if (timeval < 31) {
                sprintf(buf, "$n tells you, 'You have enough gold "
                             "for %ld day%s of rent.'",
                    timeval,
                    (timeval == 1) ? "" : "s");
                break;
            }

            timeval /= 12;

            if (timeval < 12) {
                sprintf(buf, "$n tells you, 'You have enough gold "
                             "for at least %ld month%s of rent.'",
                    timeval, (timeval == 1) ? "" : "s");
                break;
            }
            sprintf(buf, "$n tells you, 'You have enough gold "
                         "for at least %ld year%s of rent.'",
                timeval, (timeval == 1) ? "" : "s");
        } while (0);

        act(buf, FALSE, receptionist, 0, ch, TO_VICT);
    }

    totalcost = 0;
    return totalcost;
}

int gen_receptionist(struct char_data* ch, int cmd, const char* arg, int mode)
{
    int cost = 0;
    static char newname[MAX_NAME_LENGTH + 1];
    char tmpname[MAX_NAME_LENGTH + 1];
    static long retirer = 0, namechanger = 0;
    struct char_data* recep = 0;
    struct char_data* tch;
    int save_room;
    char* action_tabel[9] = { "smile ", "twiddle ", "think ", "frown ", "glare ", "pout ", "sneeze ", "stare ", "yawn " };
    long rent_deadline;

    extern int valid_name(char*);
    extern int _parse_name(const char*, char*);
    extern int number(int, int);
    extern int r_retirement_home_room;

    if ((!ch->desc) || IS_NPC(ch))
        return (FALSE);

    for (tch = world[ch->in_room].people; (tch) && (!recep); tch = tch->next_in_room)
        if (IS_MOB(tch) && (mob_index[tch->nr].func == receptionist))
            recep = tch;
    if (!recep) {
        log("SYSERR: Fubar'd receptionist.");
        return FALSE;
    }

    if ((cmd != CMD_RENT) && (cmd != CMD_OFFER)) {
        if (!number(0, 30))
            do_action(recep, action_tabel[number(0, 8)], 0, 0, 0);
        return FALSE;
    }
    if (!AWAKE(recep)) {
        send_to_char("She is unable to talk to you...\n\r", ch);
        return TRUE;
    }
    if (!CAN_SEE(recep, ch)) {
        act("$n says, 'I don't deal with people I can't see!'", FALSE, recep, 0, 0, TO_ROOM);
        return TRUE;
    }
    if (IS_AGGR_TO(recep, ch)) {
        act("$n says, 'I won't deal with you, $N.  Get out!'", FALSE, recep, 0, ch, TO_ROOM);
        return TRUE;
    }
    if (IS_RIDING(ch)) {
        send_to_char("Sorry you cannot rent while riding.\r\n", ch);
        return TRUE;
    }
    if (GET_RACE(recep) == RACE_WOOD && GET_RACE(ch) != RACE_WOOD) {
        act("$n tells you, 'Only those with Elven blood may rent here.  Please go elsewhere.'",
            FALSE, recep, 0, ch, TO_VICT);
        return TRUE;
    }

    if (GET_RACE(recep) == RACE_DWARF && GET_RACE(ch) != RACE_DWARF) {
        act("$n tells you, 'Dwarves only here.  Try elsewhere.'",
            FALSE, recep, 0, ch, TO_VICT);
        return (TRUE);
    }

    if (GET_RACE(recep) == RACE_BEORNING && GET_RACE(ch) != RACE_BEORNING) {
        act("$n tells you, 'Beornings only here. Try elsewhere.'", FALSE, recep, 0, ch, TO_VICT);
        return (TRUE);
    }

    if (GET_RACE(recep) == RACE_OLOGHAI && GET_RACE(ch) != RACE_OLOGHAI) {
        act("$n tells you, 'Olog-Hais only here. Try elsewhere.'", FALSE, recep, 0, ch, TO_VICT);
        return (TRUE);
    }

    if (GET_RACE(recep) == RACE_HARADRIM && GET_RACE(ch) != RACE_HARADRIM) {
        act("$n tells you, 'Haradrims only here. Try elsewhere.'", FALSE, recep, 0, ch, TO_VICT);
        return (TRUE);
    }

    if ((ch) && (!RP_RACE_CHECK(recep, ch))) {
        act("$n tells you, 'You may not stay here.  Please try elsewhere.'",
            FALSE, recep, 0, ch, TO_VICT);
        return (TRUE);
    }

    if (affected_by_spell(ch, SPELL_ANGER)) {
        if ((GET_RACE(recep) == 11) || (GET_RACE(recep) == 13))
            act("$n tells you, 'Wait until the blood dries, snaga, or you'll join your kill tonight.'",
                FALSE, recep, 0, ch, TO_VICT);
        else
            act("$n tells you, 'You're too angry.  Come back when you've cooled down.'",
                FALSE, recep, 0, ch, TO_VICT);
        return 1;
    }

    if (cmd == CMD_RENT) {
        // A retiree waits in the retirement home while the rent saves; retire() waits for the save.
        bool retiring = false;
        if ((cost = Crash_offer_rent(ch, recep, 1, FALSE)) < 0)
            return TRUE;

        /* did they put 'retire' or 'namechange' after 'rent'? */
        while (*arg <= ' ' && *arg)
            ++arg;

        if (!strcmp(arg, "retire")) {
            if (!ch->desc)
                return TRUE;

            if (IS_SET(PLR_FLAGS(ch), PLR_RETIRED)) {
                act("$n tells you, 'But you're already retired.'",
                    FALSE, recep, 0, ch, TO_VICT);
                return TRUE;
            }

            if (ch->specials2.idnum != retirer) {
                act("$n tells you, 'So you'd like to retire, eh?'\r\n"
                    "$n tells you, 'Repeat the request to make it final.'",
                    FALSE, recep, 0, ch, TO_VICT);
                retirer = ch->specials2.idnum;
                return TRUE;
            } else {
                retiring = true;
                char_from_room(ch);
                char_to_room(ch, r_retirement_home_room);
                retirer = 0;
            }
        } else if (is_abbrev("namechange", arg)) {
            act("$n tells you, 'Sorry, we're having some internal technical "
                "difficulties.  Please try again later.'",
                FALSE, recep, 0, ch, TO_VICT);
            *newname = 0;
            *tmpname = 0;
            namechanger = 0;
            return TRUE;
            if (!ch->desc)
                return TRUE;

            if (IS_SET(PLR_FLAGS(ch), PLR_IS_NCHANGED)) {
                act("$n tells you, 'Sorry, you can only change your name once in a "
                    "lifetime.'",
                    FALSE, recep, 0, ch, TO_VICT);
                return TRUE;
            }

            /* eat off 'namechange' and any space/garbarge */
            while (*arg && isalpha(*arg))
                ++arg;
            while (*arg && *arg <= ' ')
                ++arg;

            if (!*arg) {
                act("$n tells you, 'You have to tell me what to change your name to.'",
                    FALSE, recep, 0, ch, TO_VICT);
                return TRUE;
            }

            if (find_player_in_table(arg, -1) != -1) {
                act("$n tells you, 'Sorry, that name's already in use.'",
                    FALSE, recep, 0, ch, TO_VICT);
                return TRUE;
            }

            if (_parse_name(arg, tmpname) || fill_word(tmpname) || !valid_name(tmpname)) {
                sprintf(buf, "$n tells you, 'Sorry, '%s' is an invalid name.'", arg);
                act(buf, FALSE, recep, 0, ch, TO_VICT);
                *newname = 0;
                *tmpname = 0;
                namechanger = 0;
                return TRUE;
            }
            *tmpname = ascii::to_upper(*tmpname);

            if (ch->specials2.idnum != namechanger) {
                strncpy(newname, tmpname, MAX_NAME_LENGTH);
                sprintf(buf, "$n tells you, 'You'd like to change your name to '%s', "
                             "is that correct?\r\n"
                             "$n tells you, 'Repeat the request to make it final.'",
                    newname);
                act(buf, FALSE, recep, 0, ch, TO_VICT);
                namechanger = ch->specials2.idnum;
                return TRUE;
            }
            /* they didn't type the same name the second time */
            else if (ch->specials2.idnum == namechanger && *newname && strcmp(newname, tmpname)) {
                strncpy(newname, tmpname, MAX_NAME_LENGTH);
                sprintf(buf, "$n tells you, 'So you'd rather be named '%s'?'\r\n"
                             "$n tells you, 'Repeat the request to make it final.'",
                    newname);
                act(buf, FALSE, recep, 0, ch, TO_VICT);
                return TRUE;
            }
            /* they typed 'rent namechange x' twice in a row */
            else {
                if (rename_char(ch, newname) < 0) {
                    act("$n tells you, 'Sorry, we're having some internal technical "
                        "difficulties.  Please try again later.'",
                        FALSE, recep, 0, ch, TO_VICT);
                    *newname = 0;
                    *tmpname = 0;
                    namechanger = 0;
                    return TRUE;
                }
                act("$n tells you, 'Your secret's safe with me.'",
                    FALSE, recep, 0, ch, TO_VICT);
                SET_BIT(PLR_FLAGS(ch), PLR_IS_NCHANGED);
                *newname = 0;
                *tmpname = 0;
                namechanger = 0;
            }
        }

        /* we don't charge for rent; yet */
        cost = 0;

        /* the normal rent process */
        if (cost) {
            rent_deadline = (GET_GOLD(ch) / (cost));
            if (rent_deadline < RENT_HALFTIME)
                rent_deadline = RENT_HALFTIME * rent_deadline / (RENT_HALFTIME - rent_deadline);
            else {
                rent_deadline = 99999;
                sprintf(buf, "You have enough money for a lifetime of rent.\n\r");
            }

            act(buf, FALSE, recep, 0, ch, TO_VICT);
        }

        if (mode == RENT_FACTOR) {
            if (!Crash_rentsave(ch, cost)) {
                // A failed save keeps the player in play: a retiree goes back to the inn, unretired.
                if (retiring) {
                    char_from_room(ch);
                    char_to_room(ch, recep->in_room);
                }
                return TRUE;
            }

            affected_type* aff = affected_by_spell(ch, SPELL_FAME_WAR);
            act("$n stores your belongings and helps you into your private chamber.",
                FALSE, recep, 0, ch, TO_VICT);
            if (aff) {
                remove_fame_war_bonuses(ch, aff);
                affect_remove(ch, aff);
            }

            sprintf(buf, "%s has rented (%d/day, %d tot.)", GET_NAME(ch),
                cost, GET_GOLD(ch));
        }

        if (retiring) {
            retire(ch);
        }

        // Bug: buf is not formatted before mudlog when mode != RENT_FACTOR.
        mudlog(buf, NRM, (sh_int)MAX(LEVEL_IMMORT, GET_INVIS_LEV(ch)), TRUE);
        act("$n helps $N into $S private chamber.", FALSE, recep, 0, ch, TO_NOTVICT);
        save_room = ch->in_room;
        extract_char(ch);
        // Pass the room vnum directly to save_char rather than writing it into ch->in_room
        // (which holds a world[] index and would cause MSDP to publish a bogus room).
        // Bug: indexes world[save_room].number without checking save_room != NOWHERE.
        save_char(ch, world[save_room].number, 0);
    } else { /* Offer */
        Crash_offer_rent(ch, recep, mode, TRUE);
        act("$N gives $n an offer.", FALSE, ch, 0, recep, TO_ROOM);
    }

    return TRUE;
}

SPECIAL(receptionist)
{
    if (callflag != SPECIAL_COMMAND)
        return FALSE;

    return gen_receptionist(ch, cmd, arg, RENT_FACTOR);
}

ACMD(do_rent)
{
    int save_room;

    send_to_char("Field-rent is disabled. You have to go to an inn now.\n\r", ch);
    return;

    if (ch->specials.fighting) {
        send_to_char("No way! You are fighting still!\n\r", ch);
        return;
    }

    if (affected_by_spell(ch, SPELL_ANGER)) {
        send_to_char("You're too angry.\n\r", ch);
        return;
    }

    if (IS_SHADOW(ch)) {
        send_to_char("You are too insubstantial to rent.\n\r", ch);
        return;
    }

    act("You set a camp right on the spot.\n\r"
        "Be aware - this feature will be removed later.",
        FALSE, ch, 0, 0, TO_CHAR);
    act("$n sets a small camp and rents in it.", FALSE, ch, 0, 0, TO_ROOM);

    if (!Crash_rentsave(ch, 0)) {
        return;
    }
    sprintf(buf, "%s has field-rented (%d total gold)", GET_NAME(ch),
        GET_GOLD(ch));

    mudlog(buf, NRM, (sh_int)MAX(LEVEL_IMMORT, GET_INVIS_LEV(ch)), TRUE);

    save_room = ch->in_room;
    extract_char(ch);
    /* Same vnum-into-an-index-field hazard as the receptionist rent path above. */
    save_char(ch, world[save_room].number, 0);
}

void Crash_save_all(void)
{
    struct descriptor_data* d;
    for (d = descriptor_list; d; d = d->next) {
        if (d->connected != CON_PLYNG)
            continue;
        if (d->character == nullptr) {
            // Defensive: a CON_PLYNG descriptor should always have a character. Skip and log a
            // broken one rather than aborting the whole point-in-time snapshot for everyone else.
            log("Crash_save_all: CON_PLYNG descriptor with no character; skipping its snapshot.");
            continue;
        }
        if (IS_NPC(d->character))
            continue;
        // Save every connected player each cadence (regardless of PLR_CRASH) silently (notify=0)
        // so PvP/group state recovers to a consistent snapshot; Crash_crashsave clears PLR_CRASH.
        Crash_crashsave(d->character);
        save_char(d->character, NOWHERE, 0);
    }
}

void Emergency_save(void)
{
    struct descriptor_data* d;
    for (d = descriptor_list; d; d = d->next) {
        // Bug: !IS_NPC(nullptr) evaluates true, so a null d->character enters the body and crashes.
        if ((d->connected == CON_PLYNG) && !IS_NPC(d->character)) {
            Crash_crashsave(d->character);
            save_char(d->character, r_mortal_start_room[GET_RACE(d->character)], 0);
        }
    }
}

int cost_per_day(const struct obj_data* obj)
{
    return (((obj->obj_flags.cost_per_day == -1) ? obj->obj_flags.cost / 100 : obj->obj_flags.cost_per_day) / ((obj->obj_flags.level <= 5) ? 8 : 4));
}

#define RENT_TIME 2592000 /* number of seconds one must remain retired */
long secs_to_unretire(const struct char_data* ch)
/* returns the time, in seconds, until one may unretire */
{
    if (!IS_SET(PLR_FLAGS(ch), PLR_RETIRED))
        return 0;

    return (ch->specials2.retiredon + RENT_TIME) - time(0);
}
