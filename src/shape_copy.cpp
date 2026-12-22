/* shape copy and shape reset: write one record's data onto another number, or put a
 * record back to the blank record the editors start a fresh number with.  Each command
 * changes exactly one record, through the editors' own load, save and implement.
 * Design: docs/superpowers/specs/2026-12-15-shape-copy-reset-design.md */

#include "comm.h"
#include "db.h"
#include "game_boot_options.h"
#include "interpre.h"
#include "object_skins.h"
#include "protos.h"
#include "script.h"
#include "structs.h"
#include "utils.h"

#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/stat.h>

using rots::boot_options::OptionId;
using rots::boot_options::TextOptionId;

extern int mobile_master_idnum;
extern int object_master_idnum;
extern int object_master2_idnum;
extern struct obj_data* obj_proto;

int find_obj(FILE* f, int n);
int find_mob(FILE* f, int n);

namespace {

/* The builder hears nothing while it lives: the loaders' running notes ("loading object
 * #1350") are not for a copy, whose own checks have already run, and get_permission's
 * "Limited permission only" is not either, as copy and reset have no limited mode. */
class shape_copy_quiet {
public:
    explicit shape_copy_quiet(char_data* ch)
        : m_ch(ch)
        , m_desc(ch->desc)
    {
        ch->desc = nullptr;
    }
    ~shape_copy_quiet() { m_ch->desc = m_desc; }
    shape_copy_quiet(const shape_copy_quiet&) = delete;
    shape_copy_quiet& operator=(const shape_copy_quiet&) = delete;

private:
    char_data* m_ch;
    descriptor_data* m_desc;
};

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

namespace {

/* Whether vnum's record is in its zone's world file. */
bool shape_record_in_file(int act, int vnum)
{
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

} // namespace

/* A script saved in its file but not in the game until the next reboot, which the editor
 * can't load: copy and reset write over it in the file. */
bool shape_script_waiting(int act, int vnum)
{
    return act == SHAPE_SCRIPTS && find_script_by_number(vnum) == -1 && shape_record_in_file(act, vnum);
}

const char* const shape_waiting_name = "saved, but not in the game yet";

bool shape_record_exists(int act, int vnum)
{
    if (act == SHAPE_SCRIPTS)
        return find_script_by_number(vnum) != -1;
    return shape_record_in_file(act, vnum);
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
    if (!shape_record_exists(act, must_exist) && !(source < 0 && shape_script_waiting(act, target))) {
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
    bool permitted;
    {
        shape_copy_quiet quiet(ch);
        permitted = shape_target_permission(ch, act, target);
    }
    if (!permitted) {
        send_to_char("You're not authorized to do this.\n\r", ch);
        return false;
    }
    return true;
}

} // namespace

namespace {

/* Copy and reset run only on a port that turned them on (the test/builder port); false, with the
 * builder told, everywhere else. */
bool shape_copy_turned_on(char_data* ch)
{
    if (game_boot_options.running(OptionId::SHAPE_COPY))
        return true;
    send_to_char("Copy and reset are off on this port (gameoptions shape_copy).\n\r", ch);
    return false;
}

} // namespace

void shape_copy_command(char_data* ch, char* argument)
{
    static const char usage[] = "Usage: shape copy <obj|mob|room|script> <from> <to>\n\r";
    if (!shape_copy_turned_on(ch))
        return;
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
    if (!shape_copy_turned_on(ch))
        return;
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

void send_has_skins(const struct char_data* ch, int vnum, int rnum, const char* what);
std::string skin_vnum_list(int base_rnum, size_t used);
int load_object(struct char_data* ch, const char* arg);
int load_proto(struct char_data* ch, const char* arg);
int load_room(struct char_data* ch, const char* arg);
int load_script(struct char_data* ch, const char* arg);
int replace_object(struct char_data* ch, char* arg);
int replace_proto(struct char_data* ch, char* arg);
int replace_room(const struct char_data* ch, const char* arg);
int replace_script(struct char_data* ch, char* arg);
bool implement_object(const struct char_data* ch);
bool implement_proto(const struct char_data* ch, bool report_vendor, bool report_walker);
bool proto_save_reports_options(const struct char_data* ch);
bool implement_room(const struct char_data* ch);
bool implement_script(struct char_data* ch);
void free_object(struct char_data* ch);
void free_proto(struct char_data* ch);
void free_room(struct char_data* ch);
void free_script(struct char_data* ch);
void new_obj(const struct char_data* ch);
void new_mob(const struct char_data* ch);
int new_room(const struct char_data* ch, int number);
int shape_standup(struct char_data* ch, int pos);

namespace {

/* What a waiting copy or reset remembers until the builder answers. */
struct shape_copy_state {
    int from; // the copy's source number; -1 for a reset
    int target; // the number the record is written to
    bool existed; // the target had a record before
};

/* An editor session followed by its copy state.  The session is the first member, so
 * SHAPE_OBJECT(ch) and the rest read it as usual, and the editors' own free releases the whole
 * block through ch->temp. */
template <class Session>
struct shape_copy_session {
    Session session;
    shape_copy_state state;
};

/* Opens kind act's session in ch->temp, set up as `shape <type>` sets it up. */
void shape_copy_open(char_data* ch, int act)
{
    if (act == SHAPE_OBJECTS) {
        shape_copy_session<shape_object>* block = nullptr;
        CREATE1(block, shape_copy_session<shape_object>);
        ch->temp = block;
        SHAPE_OBJECT(ch)->act = SHAPE_OBJECTS;
        CREATE(SHAPE_OBJECT(ch)->tmpstr, char, 1);
        SHAPE_OBJECT(ch)->procedure = SHAPE_EDIT;
        SHAPE_OBJECT(ch)->position = ch->specials.position;
        SHAPE_OBJECT(ch)->number = -1;
    } else if (act == SHAPE_PROTOS) {
        shape_copy_session<shape_proto>* block = nullptr;
        CREATE1(block, shape_copy_session<shape_proto>);
        ch->temp = block;
        SHAPE_PROTO(ch)->act = SHAPE_PROTOS;
        CREATE(SHAPE_PROTO(ch)->tmpstr, char, 1);
        SHAPE_PROTO(ch)->procedure = SHAPE_EDIT;
        SHAPE_PROTO(ch)->position = ch->specials.position;
        SHAPE_PROTO(ch)->number = -1;
        SET_BIT(SHAPE_PROTO(ch)->flags, SHAPE_SIMPLEMODE);
    } else if (act == SHAPE_ROOMS) {
        shape_copy_session<shape_room>* block = nullptr;
        CREATE1(block, shape_copy_session<shape_room>);
        ch->temp = block;
        SHAPE_ROOM(ch)->act = SHAPE_ROOMS;
        CREATE(SHAPE_ROOM(ch)->tmpstr, char, 1);
        SHAPE_ROOM(ch)->procedure = SHAPE_EDIT;
        SHAPE_ROOM(ch)->position = ch->specials.position;
    } else {
        shape_copy_session<shape_script>* block = nullptr;
        CREATE1(block, shape_copy_session<shape_script>);
        ch->temp = block;
        SHAPE_SCRIPT(ch)->act = SHAPE_SCRIPTS;
        SHAPE_SCRIPT(ch)->procedure = SHAPE_EDIT;
        SHAPE_SCRIPT(ch)->position = ch->specials.position;
    }
}

int shape_copy_act(const char_data* ch) { return ch->temp ? *static_cast<const sh_int*>(ch->temp) : 0; }

shape_copy_state& shape_copy_state_of(char_data* ch)
{
    switch (shape_copy_act(ch)) {
    case SHAPE_OBJECTS:
        return static_cast<shape_copy_session<shape_object>*>(ch->temp)->state;
    case SHAPE_PROTOS:
        return static_cast<shape_copy_session<shape_proto>*>(ch->temp)->state;
    case SHAPE_ROOMS:
        return static_cast<shape_copy_session<shape_room>*>(ch->temp)->state;
    default:
        return static_cast<shape_copy_session<shape_script>*>(ch->temp)->state;
    }
}

sh_int* shape_copy_procedure(char_data* ch)
{
    switch (shape_copy_act(ch)) {
    case SHAPE_OBJECTS:
        return &SHAPE_OBJECT(ch)->procedure;
    case SHAPE_PROTOS:
        return &SHAPE_PROTO(ch)->procedure;
    case SHAPE_ROOMS:
        return &SHAPE_ROOM(ch)->procedure;
    case SHAPE_SCRIPTS:
        return &SHAPE_SCRIPT(ch)->procedure;
    default:
        return nullptr;
    }
}

/* Frees ch's session with its editor's own free, and the empty tmpstr shape_copy_open gave it. */
void shape_copy_free(char_data* ch)
{
    switch (shape_copy_act(ch)) {
    case SHAPE_OBJECTS:
        RELEASE(SHAPE_OBJECT(ch)->tmpstr);
        free_object(ch);
        break;
    case SHAPE_PROTOS:
        RELEASE(SHAPE_PROTO(ch)->tmpstr);
        free_proto(ch);
        break;
    case SHAPE_ROOMS:
        RELEASE(SHAPE_ROOM(ch)->tmpstr);
        free_room(ch);
        break;
    case SHAPE_SCRIPTS:
        free_script(ch);
        break;
    }
}

/* Loads record vnum into ch's open session with its editor's loader; < 0 on failure. */
int shape_copy_load(char_data* ch, int act, int vnum)
{
    char line[32];
    snprintf(line, sizeof(line), "load %d", vnum);
    shape_copy_quiet quiet(ch);
    switch (act) {
    case SHAPE_OBJECTS:
        return load_object(ch, line);
    case SHAPE_PROTOS:
        return load_proto(ch, line);
    case SHAPE_ROOMS:
        return load_room(ch, line);
    default:
        return load_script(ch, line);
    }
}

/* The name a prompt shows for the record loaded in ch's session. */
std::string shape_copy_name(char_data* ch, int act)
{
    const char* name = nullptr;
    if (act == SHAPE_OBJECTS)
        name = SHAPE_OBJECT(ch)->object ? SHAPE_OBJECT(ch)->object->short_description : nullptr;
    else if (act == SHAPE_PROTOS)
        name = SHAPE_PROTO(ch)->proto ? SHAPE_PROTO(ch)->proto->player.short_descr : nullptr;
    else if (act == SHAPE_ROOMS)
        name = SHAPE_ROOM(ch)->room ? SHAPE_ROOM(ch)->room->name : nullptr;
    else
        name = SHAPE_SCRIPT(ch)->name;
    return name && *name ? name : "no name";
}

/* Reads record vnum's prompt name and, for an object, its version, without keeping it. */
bool shape_copy_peek(char_data* ch, int act, int vnum, std::string* name, int* version)
{
    shape_copy_open(ch, act);
    const bool loaded = shape_copy_load(ch, act, vnum) >= 0;
    if (loaded) {
        *name = shape_copy_name(ch, act);
        if (act == SHAPE_OBJECTS)
            *version = SHAPE_OBJECT(ch)->object->obj_flags.version;
    }
    shape_copy_free(ch);
    return loaded;
}

/* Points ch's loaded session at record `to`: its file, its backup, its zone's rights, and the
 * number the save writes and the in-game update finds. */
void shape_copy_retarget(char_data* ch, int act, int to)
{
    char zone[16];
    snprintf(zone, sizeof(zone), "%d", to / 100);
    char* f_from;
    char* f_old;
    const char* dir;
    const char* backdir;
    shape_copy_quiet quiet(ch); /* the rights were checked, with their warning, before */
    const int permission = shape_target_permission(ch, act, to);
    if (act == SHAPE_OBJECTS) {
        f_from = SHAPE_OBJECT(ch)->f_from;
        f_old = SHAPE_OBJECT(ch)->f_old;
        dir = SHAPE_OBJ_DIR;
        backdir = SHAPE_OBJ_BACKDIR;
        SHAPE_OBJECT(ch)->permission = permission;
        SHAPE_OBJECT(ch)->number = SHAPE_OBJECT(ch)->basenum = to;
    } else if (act == SHAPE_PROTOS) {
        f_from = SHAPE_PROTO(ch)->f_from;
        f_old = SHAPE_PROTO(ch)->f_old;
        dir = SHAPE_MOB_DIR;
        backdir = SHAPE_MOB_BACKDIR;
        SHAPE_PROTO(ch)->permission = permission;
        SHAPE_PROTO(ch)->number = to;
        SHAPE_PROTO(ch)->proto->nr = real_mobile(to);
    } else if (act == SHAPE_ROOMS) {
        f_from = SHAPE_ROOM(ch)->f_from;
        f_old = SHAPE_ROOM(ch)->f_old;
        dir = SHAPE_ROM_DIR;
        backdir = SHAPE_ROM_BACKDIR;
        SHAPE_ROOM(ch)->permission = permission;
        SHAPE_ROOM(ch)->room->number = to;
    } else {
        f_from = SHAPE_SCRIPT(ch)->f_from;
        f_old = SHAPE_SCRIPT(ch)->f_old;
        dir = SHAPE_SCRIPT_DIR;
        backdir = SHAPE_SCRIPT_BACKDIR;
        SHAPE_SCRIPT(ch)->permission = permission;
        SHAPE_SCRIPT(ch)->number = to;
        SHAPE_SCRIPT(ch)->index_pos = find_script_by_number(to);
    }
    snprintf(f_from, 80, dir, zone);
    snprintf(f_old, 80, backdir, zone);
}

/* Whether record vnum is in the running game, so the in-game update has something to change. */
bool shape_copy_in_game(char_data* ch, int act, int vnum)
{
    if (act == SHAPE_OBJECTS)
        return real_object(vnum) >= 0;
    if (act == SHAPE_PROTOS)
        return real_mobile(vnum) >= 0;
    if (act == SHAPE_ROOMS)
        return real_room(vnum) >= 0;
    return SHAPE_SCRIPT(ch)->index_pos != -1;
}

/* Live's lib directory comes from the game option live_lib, as the builder port sees it
 * (on the server: /rots/live-default3791/lib).  Empty: live's versions are not checked. */
enum class live_lookup { unset,
    unreadable,
    absent,
    found };

/* What a version check needs from one object record. */
struct live_object {
    int type = 0;
    int version = 0;
    int skin_base = 0;
};

/* The place in `text`, from `at` on, of the next '#' that starts a line, or npos.  Older
 * files end their lines with "\n\r", so a line may start after either. */
size_t next_record(const std::string& text, size_t at)
{
    while ((at = text.find('#', at)) != std::string::npos) {
        if (at == 0 || text[at - 1] == '\n' || text[at - 1] == '\r')
            return at;
        at++;
    }
    return at;
}

/* Reads a whole record as load_object does: four texts, each up to a line ending in '~',
 * eleven numbers, then the level line (none in an older record).  False if it does not fit. */
bool parse_live_object(const std::string& record, live_object* object)
{
    size_t at = 0;
    for (int texts = 0; texts < 4;) {
        const size_t line_end = record.find('\n', at);
        if (line_end == std::string::npos)
            return false;
        size_t last = line_end;
        while (last > at && isspace(static_cast<unsigned char>(record[last - 1])))
            last--;
        if (last > at && record[last - 1] == '~')
            texts++;
        at = line_end + 1;
    }
    const char* here = record.c_str() + at;
    for (int number = 0; number < 11; number++) {
        char* end;
        const long value = strtol(here, &end, 10);
        if (end == here)
            return false;
        if (number == 0)
            object->type = static_cast<int>(value);
        here = end;
    }
    while (isspace(static_cast<unsigned char>(*here)))
        here++;
    int level_nums[7];
    parse_object_level_line(std::string(here, strcspn(here, "\n")).c_str(), level_nums);
    object->version = level_nums[4];
    object->skin_base = level_nums[5];
    return true;
}

/* Reads object vnum's record from live's files.  They can be caught half written by an
 * upload, so this never goes through fread_string, which ends the game at a short file: a
 * file that stops before the record after vnum's (the end marker, for the last) is unreadable. */
live_lookup read_live_object(const std::string& objects_dir, int vnum, live_object* object)
{
    const std::string file_name = objects_dir + "/" + std::to_string(vnum / 100) + ".obj";
    FILE* file = fopen(file_name.c_str(), "r");
    if (!file)
        return errno == ENOENT ? live_lookup::absent /* a zone live does not have yet */
                               : live_lookup::unreadable;
    std::string text;
    char block[4096];
    size_t got;
    while ((got = fread(block, 1, sizeof(block), file)) > 0)
        text.append(block, got);
    const bool failed = ferror(file) != 0;
    fclose(file);
    if (failed)
        return live_lookup::unreadable;

    /* A zone file's records are its own numbers, rising, then #99999. A text line starting with
     * '#' that breaks that makes the file unreadable; vnum is absent only when the whole file
     * reads that way to #99999, the file's last record line.  A stray line that happens to fall
     * in order between two records still passes. */
    int last = -1;
    bool passed = false;
    for (size_t at = next_record(text, 0); at != std::string::npos; at = next_record(text, at + 1)) {
        const int number = atoi(text.c_str() + at + 1);
        if (number == 99999) /* a text line "#99999 ..." has the real records after it */
            return next_record(text, at + 1) == std::string::npos ? live_lookup::absent : live_lookup::unreadable;
        if (number / 100 != vnum / 100 || number <= last)
            return live_lookup::unreadable;
        last = number;
        if (number > vnum)
            passed = true;
        if (passed || number < vnum)
            continue;
        const size_t after = next_record(text, at + 1);
        const size_t start = text.find('\n', at);
        if (after == std::string::npos || start == std::string::npos || start > after)
            return live_lookup::unreadable;
        return parse_live_object(text.substr(start + 1, after - start - 1), object) ? live_lookup::found
                                                                                    : live_lookup::unreadable;
    }
    return live_lookup::unreadable;
}

/* The version players on live hold of object vnum: its own, or for a skin its base's, which
 * boot gives it (the number on a skin's own line is only a fallback). */
live_lookup live_object_version(int vnum, int* version)
{
    const std::string& dir = game_boot_options.running(TextOptionId::LIVE_LIB);
    if (dir.empty())
        return live_lookup::unset;
    const std::string objects = dir + "/world/obj";
    struct stat info;
    if (stat(objects.c_str(), &info) != 0 || !S_ISDIR(info.st_mode))
        return live_lookup::unreadable;
    live_object object;
    const live_lookup lookup = read_live_object(objects, vnum, &object);
    if (lookup != live_lookup::found)
        return lookup;
    *version = object.version;
    if (object.skin_base == 0)
        return live_lookup::found;
    live_object base;
    const live_lookup base_lookup = read_live_object(objects, object.skin_base, &base);
    if (base_lookup == live_lookup::unreadable)
        return live_lookup::unreadable;
    if (base_lookup == live_lookup::found
        && check_skin_base_record(vnum, object.skin_base, base.type, base.skin_base) == skin_base_rule::ok)
        *version = base.version;
    return live_lookup::found;
}

std::string shape_version_words(int version)
{
    return std::to_string(version < 0 ? -version : version) + (version < 0 ? " (off)" : "");
}

/* The version a copy or reset writes to object vnum, and the prompt line saying why.
 * `existed`/`current`: the target's record on this port, if any.  A bump is needed only
 * when this port's number is not already past live's: players hold live's numbers. */
int shape_copy_version(int vnum, bool existed, int current, std::string* note)
{
    char line[MAX_STRING_LENGTH];
    int live = 0;
    const live_lookup lookup = live_object_version(vnum, &live);
    int version;
    if (lookup == live_lookup::unset || lookup == live_lookup::unreadable) {
        version = existed ? bumped_object_version(current) : 0;
        char outcome[32];
        snprintf(outcome, sizeof(outcome), existed ? "bumped to %d" : "version %d", version);
        snprintf(line, sizeof(line), "%s; %s.\n\r",
            lookup == live_lookup::unset ? "Live was not checked (gameoptions live_lib is empty)"
                                         : "Live's files could not be read",
            outcome);
    } else if (lookup == live_lookup::absent) {
        version = 0;
        snprintf(line, sizeof(line), "Not on live yet; no bump needed, version 0.\n\r");
    } else {
        /* Live needs one past its own number, never more, however often this port bumped. */
        version = bumped_object_version(live);
        if (existed && current == version)
            snprintf(line, sizeof(line), "Live has version %s, this has %d; no bump needed.\n\r",
                shape_version_words(live).c_str(), current);
        else if (existed && (current < 0 ? -current : current) >= version)
            snprintf(line, sizeof(line), "Live has version %s, this has %s; set to %d.\n\r",
                shape_version_words(live).c_str(), shape_version_words(current).c_str(), version);
        else
            snprintf(line, sizeof(line), "Live has version %s; bumped to %d.\n\r", shape_version_words(live).c_str(),
                version);
    }
    *note = line;
    return version;
}

/* The version object vnum gets as a skin of base_vnum, which a save takes from the base
 * whatever the record says, and the prompt lines saying so. */
std::string shape_copy_join(const std::string& first, const std::string& second);

int shape_copy_skin_version(int vnum, int base_vnum, std::string* note)
{
    const int version = obj_proto[real_object(base_vnum)].obj_flags.version;
    char line[MAX_STRING_LENGTH];
    snprintf(line, sizeof(line), "A skin of %d: its version is always %d's, now %s.\n\r", base_vnum, base_vnum,
        shape_version_words(version).c_str());
    *note = line;

    /* Live players' copies refresh only to a version above 0 that differs from the one they
     * hold (refresh_object_to_prototype_version); copy can't bump a skin, only say what to bump. */
    int live = 0;
    if (live_object_version(vnum, &live) != live_lookup::found)
        return version;
    const int held = live < 0 ? -live : live; /* an off version still counts its number */
    if (version <= 0) {
        /* One /22 b gives one past its number, which may be the very number live's copies hold;
         * then it takes a second to get past it. */
        char first[MAX_STRING_LENGTH];
        if (bumped_object_version(version) == held) {
            snprintf(first, sizeof(first), "Live's copies of %d hold version %d, so %d needs version %d:", vnum, held,
                base_vnum, held + 1);
            *note += shape_copy_join(first, "bump it twice (/22 b, /22 b) so they refresh.");
            return version;
        }
        if (version == 0)
            snprintf(first, sizeof(first), "%d has no version;", base_vnum);
        else
            snprintf(first, sizeof(first), "%d has version %s;", base_vnum, shape_version_words(version).c_str());
        *note += shape_copy_join(first, "bump it (/22 b) so live copies refresh.");
        return version;
    } else if (version == held)
        snprintf(line, sizeof(line), "Live has version %s too; bump %d (/22 b) so live copies refresh.\n\r",
            shape_version_words(live).c_str(), base_vnum);
    else
        return version;
    *note += line;
    return version;
}

const char* shape_copy_long_word(int act)
{
    if (act == SHAPE_OBJECTS)
        return "object";
    return shape_copy_kind_word(act);
}

/* What happens to things already in the game, for kinds players keep no saved copies of;
 * a record only in the file reaches the game at the next reboot. */
const char* shape_copy_short_warning(char_data* ch, int act, int vnum)
{
    if (!shape_copy_in_game(ch, act, vnum))
        return "It appears in game after the next reboot.\n\r";
    if (act == SHAPE_PROTOS)
        return "Mobs already in the world keep the old version until they load again.\n\r";
    if (act == SHAPE_ROOMS)
        return "The room in the game changes at once.\n\r";
    return "Mobs and objects running it use the new version from their next run.\n\r";
}

/* The prompt line naming object vnum's skins, which take its new stats; "" when it has none. */
std::string shape_copy_skins_line(int vnum)
{
    const int rnum = real_object(vnum);
    if (skin_rnums_of(rnum).empty())
        return "";
    const std::string head = "Its skins change with it, players' copies too: ";
    return head + skin_vnum_list(rnum, head.size()) + "\n\r";
}

/* `first second`, or the two on lines of their own when together they pass 78 columns. */
std::string shape_copy_join(const std::string& first, const std::string& second)
{
    if (first.size() + 1 + second.size() <= 78)
        return first + " " + second + "\n\r";
    return first + "\n\r" + second + "\n\r";
}

void shape_copy_prompt(char_data* ch, int act, int from, const std::string& from_name, int to,
    const std::string& to_name, bool existed, const std::string& version_note)
{
    const char* word = shape_copy_long_word(act);
    char first[MAX_STRING_LENGTH], second[MAX_STRING_LENGTH];
    snprintf(first, sizeof(first), "Copy %s %d (%s)", word, from, from_name.c_str());
    std::string text;
    if (existed) {
        snprintf(second, sizeof(second), "over %s %d (%s)?", word, to, to_name.c_str());
        text = shape_copy_join(first, second);
        if (act == SHAPE_OBJECTS)
            text += "WARNING: every copy players own on live - worn, carried, rented or in a\n\r"
                    "vault - becomes the copied record at its owner's next login, once these\n\r"
                    "files are copied there. This cannot be undone in game.\n\r"
                + shape_copy_skins_line(to);
        else
            text += shape_copy_short_warning(ch, act, to);
    } else {
        snprintf(second, sizeof(second), "to new %s %d?", word, to);
        text = shape_copy_join(first, second);
        text += "It appears in game after the next reboot.\n\r";
    }
    text += version_note;
    text += "Type 'yes' to confirm:\n\r";
    send_to_char(text.c_str(), ch);
}

const char* shape_copy_blank_word(int act)
{
    if (act == SHAPE_OBJECTS)
        return "gizmo";
    if (act == SHAPE_PROTOS)
        return "golem";
    return shape_copy_kind_word(act);
}

void shape_reset_prompt(char_data* ch, int act, int vnum, const std::string& name, const std::string& version_note)
{
    char first[MAX_STRING_LENGTH], second[MAX_STRING_LENGTH];
    snprintf(first, sizeof(first), "Reset %s %d (%s)", shape_copy_long_word(act), vnum, name.c_str());
    snprintf(second, sizeof(second), "to a blank %s?", shape_copy_blank_word(act));
    std::string text = shape_copy_join(first, second);
    if (act == SHAPE_OBJECTS)
        text += "WARNING: every copy players own on live - worn, carried, rented or in a\n\r"
                "vault - becomes this blank record at its owner's next login, once these\n\r"
                "files are copied there. This cannot be undone in game.\n\r"
            + shape_copy_skins_line(vnum);
    else
        text += shape_copy_short_warning(ch, act, vnum);
    text += version_note;
    text += "Type 'yes' to confirm:\n\r";
    send_to_char(text.c_str(), ch);
}

/* Builds kind act's blank record numbered vnum in ch's open session, as each editor builds one
 * for a number it does not find. */
void shape_reset_blank(char_data* ch, int act, int vnum)
{
    if (act == SHAPE_OBJECTS) {
        new_obj(ch);
        SET_BIT(SHAPE_OBJECT(ch)->flags, SHAPE_OBJECT_LOADED | SHAPE_FILENAME);
    } else if (act == SHAPE_PROTOS) {
        new_mob(ch);
        SET_BIT(SHAPE_PROTO(ch)->flags, SHAPE_PROTO_LOADED | SHAPE_FILENAME);
    } else if (act == SHAPE_ROOMS) {
        new_room(ch, vnum);
        SET_BIT(SHAPE_ROOM(ch)->flags, SHAPE_ROOM_LOADED | SHAPE_FILENAME);
    } else {
        new_script(ch, vnum);
        /* implement_script keeps the game's name and description when the editor's are null,
         * so the blank sends empty ones. */
        SHAPE_SCRIPT(ch)->name = str_dup("");
        SHAPE_SCRIPT(ch)->description = str_dup("");
        SET_BIT(SHAPE_SCRIPT(ch)->flags, SHAPE_SCRIPT_LOADED | SHAPE_FILENAME);
    }
}

/* Puts ch in shaping position, waiting for the answer, and keeps the position it had. */
void shape_copy_wait(char_data* ch)
{
    const int position = shape_standup(ch, POSITION_SHAPING);
    switch (shape_copy_act(ch)) {
    case SHAPE_OBJECTS:
        SHAPE_OBJECT(ch)->position = position;
        break;
    case SHAPE_PROTOS:
        SHAPE_PROTO(ch)->position = position;
        break;
    case SHAPE_ROOMS:
        SHAPE_ROOM(ch)->position = position;
        break;
    default:
        SHAPE_SCRIPT(ch)->position = position;
    }
}

/* Ends a waiting copy or reset: the builder stops shaping (back to the position kept by
 * shape_copy_wait, with the room told) and the session is freed. */
void shape_copy_finish(char_data* ch)
{
    sh_int* kept = nullptr;
    switch (shape_copy_act(ch)) {
    case SHAPE_OBJECTS:
        kept = &SHAPE_OBJECT(ch)->position;
        break;
    case SHAPE_PROTOS:
        kept = &SHAPE_PROTO(ch)->position;
        break;
    case SHAPE_ROOMS:
        kept = &SHAPE_ROOM(ch)->position;
        break;
    default:
        kept = &SHAPE_SCRIPT(ch)->position;
    }
    shape_standup(ch, *kept);
    shape_copy_free(ch);
}

/* Refuses, as the editor does, the copy loaded in ch's session when it would make object `to`
 * a base its skins can't have: they would all load as plain objects at the next reboot. */
bool shape_copy_breaks_skins(const char_data* ch, int to)
{
    const obj_flag_data& flags = SHAPE_OBJECT(ch)->object->obj_flags;
    const char* what = nullptr;
    if (flags.skin_base != 0)
        what = "a skin";
    else if (flags.type_flag == ITEM_KEY)
        what = "a key";
    else if (flags.type_flag == ITEM_NOTE)
        what = "a note";
    const int rnum = real_object(to);
    if (what && !skin_rnums_of(rnum).empty()) {
        send_has_skins(ch, to, rnum, what);
        return true;
    }
    /* a skin of `to` that is not in the game yet, so not among its skins above */
    if (flags.skin_base == to) {
        send_to_char("An object can't be its own base.\n\r", ch);
        return true;
    }
    return false;
}

} // namespace

bool shape_copy_pending(const char_data* ch)
{
    sh_int* procedure = shape_copy_procedure(const_cast<char_data*>(ch));
    return procedure && (*procedure == SHAPE_COPY_CONFIRM || *procedure == SHAPE_RESET_CONFIRM);
}

void shape_copy_start(char_data* ch, int act, int from, int to)
{
    const bool loadable = shape_record_exists(act, to);
    /* a script saved but not in the game, which the editor can't load */
    const bool waiting = !loadable && shape_script_waiting(act, to);
    const bool existed = loadable || waiting;
    std::string to_name = waiting ? shape_waiting_name : "";
    int to_version = 0;
    if (loadable && !shape_copy_peek(ch, act, to, &to_name, &to_version)) {
        send_to_char("Could not read the target record.\n\r", ch);
        return;
    }
    shape_copy_open(ch, act);
    if (shape_copy_load(ch, act, from) < 0) {
        shape_copy_free(ch);
        send_to_char("Could not read the source record.\n\r", ch);
        return;
    }
    if (act == SHAPE_OBJECTS && shape_copy_breaks_skins(ch, to)) {
        shape_copy_free(ch);
        return;
    }
    const std::string from_name = shape_copy_name(ch, act);
    shape_copy_retarget(ch, act, to);
    std::string version_note;
    if (act == SHAPE_OBJECTS) {
        obj_flag_data& flags = SHAPE_OBJECT(ch)->object->obj_flags;
        const bool skin = flags.skin_base != 0 && skin_base_problem(to, flags.skin_base).empty();
        flags.version = skin ? shape_copy_skin_version(to, flags.skin_base, &version_note)
                             : shape_copy_version(to, existed, to_version, &version_note);
    }
    shape_copy_state_of(ch) = shape_copy_state { from, to, existed };
    *shape_copy_procedure(ch) = SHAPE_COPY_CONFIRM;
    shape_copy_prompt(ch, act, from, from_name, to, to_name, existed, version_note);
    shape_copy_wait(ch);
}

void shape_copy_answer(char_data* ch, char* argument)
{
    const int act = shape_copy_act(ch);
    const bool copy = *shape_copy_procedure(ch) == SHAPE_COPY_CONFIRM;
    const int from = shape_copy_state_of(ch).from;
    const int target = shape_copy_state_of(ch).target;
    char answer[MAX_INPUT_LENGTH];
    answer[0] = '\0';
    sscanf(argument, " %s", answer);
    char rest[MAX_INPUT_LENGTH];
    const bool yes = !str_cmp(answer, "yes") && sscanf(argument, " %*s %s", rest) != 1;
    if (!yes) {
        send_to_char(copy ? "Copy cancelled.\n\r" : "Reset cancelled.\n\r", ch);
        shape_copy_finish(ch);
        return;
    }
    /* As /done: implement does not repeat the problems the save reports. */
    const bool save_reports = act == SHAPE_PROTOS && proto_save_reports_options(ch);
    char nothing[] = "";
    int saved;
    switch (act) {
    case SHAPE_OBJECTS:
        saved = replace_object(ch, nothing);
        break;
    case SHAPE_PROTOS:
        saved = replace_proto(ch, nothing);
        break;
    case SHAPE_ROOMS:
        saved = replace_room(ch, nothing);
        break;
    default:
        saved = replace_script(ch, nothing);
    }
    if (saved < 0) {
        send_to_char(copy ? "Not copied.\n\r" : "Not reset.\n\r", ch);
        shape_copy_finish(ch);
        return;
    }
    /* The game takes the record now if it has the number and the editor's implement
     * accepts it; otherwise the file waits for the next reboot. */
    bool in_game = shape_copy_in_game(ch, act, target);
    if (in_game) {
        switch (act) {
        case SHAPE_OBJECTS:
            in_game = implement_object(ch);
            break;
        case SHAPE_PROTOS:
            in_game = implement_proto(ch, !save_reports, false);
            break;
        case SHAPE_ROOMS:
            in_game = implement_room(ch);
            break;
        default:
            in_game = implement_script(ch);
        }
    }
    char line[MAX_STRING_LENGTH];
    if (copy)
        snprintf(line, sizeof(line), "(GC) shape copy: %s %d -> %d by %s", shape_copy_kind_word(act), from, target,
            GET_NAME(ch));
    else
        snprintf(line, sizeof(line), "(GC) shape reset: %s %d by %s", shape_copy_kind_word(act), target, GET_NAME(ch));
    mudlog(line, BRF, MAX(LEVEL_GOD, GET_INVIS_LEV(ch)), TRUE);
    if (copy)
        snprintf(line, sizeof(line), "Copied %s %d to %d.%s\n\r", shape_copy_kind_word(act), from, target,
            in_game ? "" : " It appears in game after the next reboot.");
    else
        snprintf(line, sizeof(line), "Reset %s %d.%s\n\r", shape_copy_kind_word(act), target,
            in_game ? "" : " It appears in game after the next reboot.");
    send_to_char(line, ch);
    shape_copy_finish(ch);
}

void shape_reset_start(char_data* ch, int act, int vnum)
{
    std::string name = shape_waiting_name;
    int version = 0;
    if (!shape_script_waiting(act, vnum) && !shape_copy_peek(ch, act, vnum, &name, &version)) {
        send_to_char("Could not read the record.\n\r", ch);
        return;
    }
    shape_copy_open(ch, act);
    shape_reset_blank(ch, act, vnum);
    shape_copy_retarget(ch, act, vnum);
    std::string version_note;
    if (act == SHAPE_OBJECTS)
        SHAPE_OBJECT(ch)->object->obj_flags.version = shape_copy_version(vnum, true, version, &version_note);
    shape_copy_state_of(ch) = shape_copy_state { -1, vnum, true };
    *shape_copy_procedure(ch) = SHAPE_RESET_CONFIRM;
    shape_reset_prompt(ch, act, vnum, name, version_note);
    shape_copy_wait(ch);
}
