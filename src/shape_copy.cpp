/* shape copy and shape reset: write one record's data onto another number, or put a
 * record back to the blank record the editors start a fresh number with.  Each command
 * changes exactly one record, through the editors' own load, save and implement.
 * Design: docs/superpowers/specs/2026-12-15-shape-copy-reset-design.md */

#include "db.h"
#include "protos.h"
#include "script.h"
#include "structs.h"
#include "utils.h"

#include <cstdio>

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
