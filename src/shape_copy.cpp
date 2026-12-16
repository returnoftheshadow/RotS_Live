/* shape copy and shape reset: write one record's data onto another number, or put a
 * record back to the blank record the editors start a fresh number with.  Each command
 * changes exactly one record, through the editors' own load, save and implement.
 * Design: docs/superpowers/specs/2026-12-15-shape-copy-reset-design.md */

#include "comm.h"
#include "db.h"
#include "interpre.h"
#include "protos.h"
#include "script.h"
#include "structs.h"
#include "utils.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

extern int mobile_master_idnum;
extern int object_master_idnum;
extern int object_master2_idnum;

int find_obj(FILE* f, int n);
int find_mob(FILE* f, int n);

namespace {

/* Writes the world file path of kind act for vnum's zone; false for any other kind. */
bool shape_record_path(int act, int vnum, char* path, size_t size)
{
    char zone[16];
    snprintf(zone, sizeof(zone), "%d", vnum / 100);
    const char* format = nullptr;
    if (act == SHAPE_OBJECTS)
        format = SHAPE_OBJ_DIR;
    else if (act == SHAPE_PROTOS)
        format = SHAPE_MOB_DIR;
    else if (act == SHAPE_ROOMS)
        format = SHAPE_ROM_DIR;
    else if (act == SHAPE_SCRIPTS)
        format = SHAPE_SCRIPT_DIR;
    if (!format)
        return false;
    snprintf(path, size, format, zone);
    return true;
}

} // namespace

int shape_target_permission(const struct char_data* ch, int act, int vnum)
{
    if (act == SHAPE_OBJECTS && (GET_IDNUM(ch) == object_master_idnum || GET_IDNUM(ch) == object_master2_idnum))
        return 1;
    if (act == SHAPE_PROTOS && GET_IDNUM(ch) == mobile_master_idnum)
        return 1;
    return get_permission(vnum / 100, ch);
}

bool shape_record_file_exists(int act, int vnum)
{
    char path[80];
    if (!shape_record_path(act, vnum, path, sizeof(path)))
        return false;
    FILE* file = fopen(path, "r");
    if (!file)
        return false;
    fclose(file);
    return true;
}

bool shape_record_exists(int act, int vnum)
{
    if (act == SHAPE_SCRIPTS)
        return find_script_by_number(vnum) != -1;
    char path[80];
    if (!shape_record_path(act, vnum, path, sizeof(path)))
        return false;
    FILE* file = fopen(path, "r");
    if (!file)
        return false;
    /* The loaders' own scans: the first record numbered vnum or above, or -1 at the end. */
    const int found = act == SHAPE_OBJECTS ? find_obj(file, vnum) : find_mob(file, vnum);
    fclose(file);
    return found == vnum;
}

namespace {

/* The kind a typed type word names, by the prefixes `shape <type>` accepts; 0 for anything
 * else, zones and programs included. */
int shape_copy_kind(const char* word)
{
    const size_t length = strlen(word);
    if (length == 0)
        return 0;
    if (!strncmp("mobile", word, length))
        return SHAPE_PROTOS;
    if (!strncmp("object", word, length))
        return SHAPE_OBJECTS;
    if (!strncmp("room", word, length))
        return SHAPE_ROOMS;
    if (!strncmp("script", word, length))
        return SHAPE_SCRIPTS;
    return 0;
}

} // namespace

const char* shape_copy_kind_word(int act)
{
    if (act == SHAPE_OBJECTS)
        return "obj";
    if (act == SHAPE_PROTOS)
        return "mob";
    if (act == SHAPE_ROOMS)
        return "room";
    return "script";
}

namespace {

/* The checks copy and reset share, in the spec's order; true when the request may go on.
 * `source` is -1 for reset. */
bool shape_copy_allowed(char_data* ch, int act, int source, int target)
{
    char line[MAX_STRING_LENGTH];
    if (GET_LEVEL(ch) < LEVEL_GOD && act != SHAPE_ROOMS) {
        send_to_char("You are permitted to shape rooms only.\n\r", ch);
        return false;
    }
    if (source == target) {
        send_to_char("Source and target are the same.\n\r", ch);
        return false;
    }
    const int must_exist = source >= 0 ? source : target;
    if (!shape_record_exists(act, must_exist)) {
        snprintf(line, sizeof(line), source >= 0 ? "There is no %s %d.\n\r" : "There is no %s %d to reset.\n\r",
            shape_copy_kind_word(act), must_exist);
        send_to_char(line, ch);
        return false;
    }
    if (!shape_record_file_exists(act, target)) {
        snprintf(line, sizeof(line), "There is no file for %s %d.\n\r", shape_copy_kind_word(act), target);
        send_to_char(line, ch);
        return false;
    }
    if (!shape_target_permission(ch, act, target)) {
        send_to_char("You're not authorized to do this.\n\r", ch);
        return false;
    }
    return true;
}

} // namespace

void shape_copy_command(char_data* ch, char* argument)
{
    static const char usage[] = "Usage: shape copy <obj|mob|room|script> <from> <to>\n\r";
    char type[MAX_INPUT_LENGTH], from[MAX_INPUT_LENGTH], to[MAX_INPUT_LENGTH], extra[MAX_INPUT_LENGTH];
    if (ch->temp) {
        send_to_char("You are already shaping something. Free it first.\n\r", ch);
        return;
    }
    if (sscanf(argument, "%s %s %s %s", type, from, to, extra) != 3 || !is_number(from) || !is_number(to)) {
        send_to_char(usage, ch);
        return;
    }
    const int act = shape_copy_kind(type);
    if (!act) {
        send_to_char("Copy and reset work on obj, mob, room or script.\n\r", ch);
        return;
    }
    const int source = atoi(from);
    const int target = atoi(to);
    if (shape_copy_allowed(ch, act, source, target))
        shape_copy_start(ch, act, source, target);
}

void shape_reset_command(char_data* ch, char* argument)
{
    static const char usage[] = "Usage: shape reset <obj|mob|room|script> <number>\n\r";
    char type[MAX_INPUT_LENGTH], number[MAX_INPUT_LENGTH], extra[MAX_INPUT_LENGTH];
    if (ch->temp) {
        send_to_char("You are already shaping something. Free it first.\n\r", ch);
        return;
    }
    if (sscanf(argument, "%s %s %s", type, number, extra) != 2 || !is_number(number)) {
        send_to_char(usage, ch);
        return;
    }
    const int act = shape_copy_kind(type);
    if (!act) {
        send_to_char("Copy and reset work on obj, mob, room or script.\n\r", ch);
        return;
    }
    const int target = atoi(number);
    if (shape_copy_allowed(ch, act, -1, target))
        shape_reset_start(ch, act, target);
}

/* Filled in by the copy and reset tasks. */
void shape_copy_start(char_data*, int, int, int) { }
void shape_reset_start(char_data*, int, int) { }
