/****************************************************************************/
/*     File protos.h                                   Part of CircleMUD    */
/*     Usage: descriptions for protos.c, for creating mobiles               */
/*     About copyrights - no idea                                           */
/****************************************************************************/

#ifndef PROTOS_H
#define PROTOS_H

#include <stdio.h>

#include <string>

#include "db.h" /* For the reset_com structure */
#include "platdef.h" /* For sh_int, ush_int, byte, etc. */

inline constexpr int SHAPE_PROTOS = 1;
inline constexpr int SHAPE_OBJECTS = 2;
inline constexpr int SHAPE_ROOMS = 3;
inline constexpr int SHAPE_ZONES = 4;
inline constexpr int SHAPE_MUDLLES = 5;
inline constexpr int SHAPE_RECALC_ALL = 6;
inline constexpr int SHAPE_MASTER_MOBILE = 7;
inline constexpr int SHAPE_MASTER_OBJECT = 8;
inline constexpr int SHAPE_SCRIPTS = 9;

inline constexpr int SHAPE_NONE = 0;
inline constexpr int SHAPE_CREATE = 1;
inline constexpr int SHAPE_EDIT = 2;
inline constexpr int SHAPE_LOAD = 3;
inline constexpr int SHAPE_SAVE = 4;
inline constexpr int SHAPE_ADD = 5;
inline constexpr int SHAPE_STOP = 6;
inline constexpr int SHAPE_FREE = 7;
inline constexpr int SHAPE_DELETE = 8;
inline constexpr int SHAPE_SIMPLE_EDIT = 9;
inline constexpr int SHAPE_IMPLEMENT = 10;
inline constexpr int SHAPE_MODE = 11;
inline constexpr int SHAPE_RECALCULATE = 12;
inline constexpr int SHAPE_DONE = 13;
inline constexpr int SHAPE_CURRENT = 14;
inline constexpr int SHAPE_COPY_CONFIRM = 15; // shape copy waiting for its yes (shape_copy.cpp)
inline constexpr int SHAPE_RESET_CONFIRM = 16; // shape reset waiting for its yes

inline constexpr int SHAPE_PROTO_LOADED = 1;
inline constexpr int SHAPE_OBJECT_LOADED = 1;
inline constexpr int SHAPE_ROOM_LOADED = 1;
inline constexpr int SHAPE_ZONE_LOADED = 1;
inline constexpr int SHAPE_MUDLLE_LOADED = 1;
inline constexpr int SHAPE_SCRIPT_LOADED = 1;
inline constexpr int SHAPE_SIMPLE_ACTIVE = 2;
inline constexpr int SHAPE_DIGIT_ACTIVE = 4;
inline constexpr int SHAPE_DELETE_ACTIVE = 8;
inline constexpr int SHAPE_FILENAME = 16;
inline constexpr int SHAPE_SIMPLEMODE = 32;
inline constexpr int SHAPE_CHAIN = 64;
inline constexpr int SHAPE_CURRFLAG = 128;

#define SHAPE_PROTO(ch) ((struct shape_proto*)((ch)->temp))
#define SHAPE_OBJECT(ch) ((struct shape_object*)((ch)->temp))
#define SHAPE_ROOM(ch) ((struct shape_room*)((ch)->temp))
#define SHAPE_ZONE(ch) ((struct shape_zone*)((ch)->temp))
#define SHAPE_MUDLLE(ch) ((struct shape_mudlle*)((ch)->temp))
#define SHAPE_SCRIPT(ch) ((struct shape_script*)((ch)->temp))

inline constexpr char SHAPE_MOB_DIR[] = "world/mob/%s.mob";
inline constexpr char SHAPE_MOB_BACKDIR[] = "world/mob/oldmobs/%s.mob";

inline constexpr char SHAPE_OBJ_DIR[] = "world/obj/%s.obj";
inline constexpr char SHAPE_OBJ_BACKDIR[] = "world/obj/oldobjs/%s.obj";

inline constexpr char SHAPE_ROM_DIR[] = "world/wld/%s.wld";
inline constexpr char SHAPE_ROM_BACKDIR[] = "world/wld/oldroms/%s.wld";

inline constexpr char SHAPE_ZON_DIR[] = "world/zon/%s.zon";
inline constexpr char SHAPE_ZON_BACKDIR[] = "world/zon/oldzons/%s.zon";

inline constexpr char SHAPE_MDL_DIR[] = "world/mdl/%s.mdl";
inline constexpr char SHAPE_MDL_BACKDIR[] = "world/mdl/oldmdls/%s.mdl";

inline constexpr char SHAPE_SCRIPT_DIR[] = "world/scr/%s.scr";
inline constexpr char SHAPE_SCRIPT_BACKDIR[] = "world/scr/oldscrs/%s.scr";

/* Whether <file_format>, one of the SHAPE_*_DIR formats above, filled in with <name> fits a
 * field of <field_size> bytes such as an editor's f_from or f_old. */
inline bool shape_file_name_fits(const char* file_format, const char* name, size_t field_size)
{
    return snprintf(nullptr, 0, file_format, name) < static_cast<int>(field_size);
}

struct script_data; //  Declaration.  Definition follows below.

// Editor session state for shaping mobile prototypes (stored in ch->temp).
struct shape_proto {
    sh_int act; // Editor kind tag (SHAPE_PROTOS); must be the first field.
    char mode; // Mob file format marker (e.g. 'N' or 'M').
    struct char_data* proto; // Mobile prototype currently being edited.
    sh_int procedure; // Active editor sub-procedure (SHAPE_*).
    sh_int shift; // Bytes already consumed in the active input buffer.
    char editflag; // Active field/edit case selector.
    sh_int flags; // Session state flags (SHAPE_*).
    char f_from[80]; // Source .mob file path.
    char f_old[80]; // Backup .mob file path.
    char* tmpstr; // Scratch string buffer for multi-line edits.
    sh_int position; // Builder's saved position while shaping.
    int number; // Vnum of the mobile prototype being edited.
    int permission; // Non-zero if builder has write permission for the zone.
};

// Editor session state for shaping object prototypes (stored in ch->temp).
struct shape_object {
    sh_int act; // Editor kind tag (SHAPE_OBJECTS); must be the first field.
    struct obj_data* object; // Object prototype currently being edited.
    sh_int procedure; // Active editor sub-procedure (SHAPE_*).
    sh_int shift; // Bytes already consumed in the active input buffer.
    char editflag; // Active field/edit case selector.
    sh_int flags; // Session state flags (SHAPE_*).
    char f_from[80]; // Source .obj file path.
    char f_old[80]; // Backup .obj file path.
    int basenum; // Vnum of the object being edited (resolve with real_object()), or -1 if new.
    char* tmpstr; // Scratch string buffer for multi-line edits.
    sh_int position; // Builder's saved position while shaping.
    int number; // Vnum of the object prototype being edited.
    int permission; // Non-zero if builder has write permission for the zone.
};

// Editor session state for shaping rooms (stored in ch->temp).
struct shape_room {
    sh_int act; // Editor kind tag (SHAPE_ROOMS); must be the first field.
    struct room_data* room; // Room copy currently being edited.
    sh_int procedure; // Active editor sub-procedure (SHAPE_*).
    sh_int shift; // Bytes already consumed in the active input buffer.
    char editflag; // Active field/edit case selector.
    sh_int flags; // Session state flags (SHAPE_*).
    char f_from[80]; // Source .wld file path.
    char f_old[80]; // Backup .wld file path.
    sh_int exit_chosen; // Exit direction index currently selected for editing.
    char* tmpstr; // Scratch string buffer for multi-line edits.
    sh_int position; // Builder's saved position while shaping.
    sh_int permission; // Non-zero if builder has write permission for the zone.
};

// Doubly linked node holding one editable zone reset command in shape_zone.
struct zone_tree {
    struct reset_com comm; // Reset command data.
    int room; // Associated room vnum for filtering/display.
    int number; // 1-based command sequence number in the editor list.
    struct zone_tree* next; // Next command node.
    struct zone_tree* prev; // Previous command node.
    char* comment; // Trailing comment text (or "title | comment" for '=' section rows).
    sh_int permission; // Write permission flag for this command.
};

// Editor session state for shaping zones (stored in ch->temp).
struct shape_zone {
    sh_int act; // Editor kind tag (SHAPE_ZONES); must be the first field.
    struct zone_tree* root; // Head of the loaded zone command list.
    sh_int procedure; // Active editor sub-procedure (SHAPE_*).
    sh_int shift; // Bytes already consumed in the active input buffer.
    char editflag; // Active field/edit case selector.
    sh_int flags; // Session state flags (SHAPE_*).
    char f_from[80]; // Source .zon file path.
    char f_old[80]; // Backup .zon file path.
    struct zone_tree* curr; // Currently selected command node.
    char* zone_name; // Editable zone name.
    char* zone_descr; // Editable zone description.
    char* zone_map; // Editable zone map text.
    int zone_number; // Virtual zone number.
    int top; // Highest room vnum in this zone.
    int lifespan; // Reset interval in minutes.
    int reset_mode; // Zone reset mode (0..3).
    struct owner_list* root_owner; // Linked list of zone builder IDs (0-terminated).
    int x, y, level; // Map coordinates and suggested zone level.
    char symbol; // Map symbol character.
    struct reset_com mask; // Filter mask for masked command listing.
    int cur_room; // Room vnum filter for "in this room only" listing.
    int list_start; // /52 list range start command number (0 = from start).
    int list_end; // /52 list range end command number (0 = to end).
    sh_int position; // Builder's saved position while shaping.
    sh_int permission; // Non-zero if builder has write permission for the zone.
    char* tmpstr; // Scratch string buffer for multi-line edits.
};

struct info_script { //  The structure which each char/obj/zon will have if it has a script.
    int index; //  Index number in the script_table of this script
    script_data* next_command; //  Command next to be executed.
    int str_dynamic[3]; // 1 while the state owns str[x] (a copy it releases), 0 while str[x] is null
    char* str[3]; //  General text field for holding variable text information, eg a character's name
    char_data* ch[3]; //  Variables
    obj_data* ob[3]; //  Variables
    int ints[3]; //  Variables
    room_data* rm[3]; //  Variables
};

struct script_head { //  The header structure for a linked list of scripts - forms the index for scripts.
    int number; //  Real script number.
    char* name; //  Name of the script
    int virt_num; //  Number in the index.
    char* description; //  Description of what the script does.  ** Saved to script file **
    int* host; //  Whether the script is for char, obj or room _data - the structure calling the script
    struct script_data* script; //  The first command in the script
};

// Single command node in a doubly linked script program.
struct script_data {
    int room; // Room in which the command is executed (if needed).
    int number; // 1-based command sequence number in the script.
    struct script_data* next; // Next command in the script.
    struct script_data* prev; // Previous command in the script.
    int command_type; // Command opcode (see script.h).
    char* text; // Text payload (e.g. say/room message or comment).
    int param[6]; // Command parameters referencing script variables.
};

// Editor session state for shaping scripts (stored in ch->temp).
struct shape_script {
    sh_int act; // Editor kind tag (SHAPE_SCRIPTS); must be the first field.
    int index_pos; // Index in script_table, or -1 if not yet installed.
    struct script_data* script; // Currently selected command node.
    struct script_data* root; // First command node in the script.
    sh_int position; // Builder's saved position while shaping.
    sh_int procedure; // Active editor sub-procedure (SHAPE_*).
    sh_int permission; // Non-zero if builder has write permission for the zone.
    char f_from[80]; // Source .scr file path.
    char f_old[80]; // Backup .scr file path.
    sh_int flags; // Session state flags (SHAPE_*).
    int cur_room; // Room filter (if set).
    int list_start; // /52 list range start command number (0 = from start).
    int list_end; // /52 list range end command number (0 = to end).
    char editflag; // Active field/edit case selector.
    char* name; // Script name.
    char* description; // Script description.
    int number; // Script vnum (zone + offset).
    char* tmpstr; // Scratch string buffer for multi-line edits.
};

// Editor session state for shaping mudlle programs (stored in ch->temp).
struct shape_mudlle {
    sh_int act; // Editor kind tag (SHAPE_MUDLLES); must be the first field.
    char* txt; // Mudlle source text buffer.
    int prog_num; // Mudlle program virtual number.
    int real_num; // Real index in the mudlle program table.
    sh_int permission; // Non-zero if builder has write permission for the zone.
    char f_from[80]; // Source .mdl file path.
    char f_old[80]; // Backup .mdl file path.
};

// Dispatches an input line to the active mobile prototype shaping session on ch.
void shape_center_proto(struct char_data* ch, char* argument);
// Dispatches an input line to the active object prototype shaping session on ch.
void shape_center_obj(struct char_data* ch, char* argument);
// Dispatches an input line to the active room shaping session on ch.
void shape_center_room(struct char_data* ch, char* argument);
// Dispatches an input line to the active zone shaping session on ch.
void shape_center_zone(struct char_data* ch, char* argument);
// Dispatches an input line to the active mudlle shaping session on ch.
void shape_center_mudlle(struct char_data* ch, const char* argument);
// Dispatches an input line to the active script shaping session on ch.
void shape_center_script(struct char_data* ch, char* argument);
// Routes an input line from ch to the active shaping editor based on ch->temp's act tag.
void shape_center(struct char_data* ch, char* argument);

// Returns 1 if ch has builder write permission for zone zonnum, or 0 otherwise.
// When mode != 0, access to unowned ("unlocked") zones is restricted.
int get_permission(int zonnum, const struct char_data* ch, int mode = 0);

// Replaces '~' everywhere and '#' at line starts with safe characters (zone/mudlle text).
void clean_text(char*);
// Replaces '~' and '#' everywhere with safe characters (mob/obj/room/script records).
void clean_record_text(char*);
// Trims trailing spaces from site and returns false if it contains internal whitespace (ban.cpp).
bool ban_site_ok(char* site);
// Runs clean_record_text() and strips a leading '$' if present.
void clean_record_name(char*);
// Immortal command entry point for entering and controlling the online shaping editors.
ACMD(do_shape);

// /52 list range and output-budget helpers shared by the zone and script editors (shapemob.cpp).
// Prompts ch to enter a list range, displaying the current [start, end] range.
void shape_range_prompt(const struct char_data* ch, int start, int end);
// Parses "start [end]" from arg into *start/*end (blank keeps, "0" clears; invalid leaves intact).
void shape_range_set(const struct char_data* ch, const char* arg, int* start, int* end);
// Returns true if number lies within [start, end] (0 means unbounded on that end).
bool shape_range_includes(int start, int end, int number);
// Formats the /50 list range footer into out (caller must provide at least 80 bytes).
void shape_range_footer(int start, int end, char* out);
// Returns the initial wrap-overhead byte count for ch's queued output (seed for shape_list_fits).
int shape_list_begin(const struct char_data* ch);
// Returns true if line + footer fit in ch's remaining output space, updating *wrapped on success.
bool shape_list_fits(const struct char_data* ch, const char* line, const char* footer, int* wrapped);
// Sends footer to ch and marks descriptor overflow if cut is true.
void shape_list_finish(const struct char_data* ch, const char* footer, bool cut);

// Section rows, shared by the zone and script editors (shapemob.cpp).
// A section does nothing at reset/run time; its single text field stores "title | comment".
inline constexpr int SHAPE_LIST_WIDTH = 78; // List line width (under 79-column screen).
inline constexpr int SHAPE_SECTION_TITLE_MAX = 66; // Max title length fitting rows up to #999.
inline constexpr int SHAPE_SECTION_TITLE = 0; // Part selector for section title.
inline constexpr int SHAPE_SECTION_COMMENT = 1; // Part selector for section comment.
// Extracts and trims the title portion (before the first '|') of section text (null-safe).
std::string shape_section_title(const char* text);
// Extracts and trims the comment portion (after the first '|') of section text (null-safe).
std::string shape_section_comment(const char* text);
// Centers title in a row of '=' of length width (at least two '=' per side; trims if too long).
std::string shape_section_banner(const char* title, int width);
// Updates title or comment in *text (reallocating *text); returns a static truncation note or null.
const char* shape_section_set(char** text, int part, const char* typed);
// Formats the builder prompt for editing part (title or comment) into out (outsz bytes).
void shape_section_prompt(char* out, size_t outsz, const char* text, int part);
// Formats a section banner and optional wrapped comment into out (outsz bytes), truncating to fit.
void shape_section_show(char* out, size_t outsz, const char* label, const char* text, int lead, int comment_indent);

// shape copy / shape reset (shape_copy.cpp; design: docs/superpowers/specs/2026-12-15-shape-copy-reset-design.md).
// One past an object version's number, on or off: 3 -> 4, -3 -> 4, 0 -> 1 (field 22's bump, shapeobj.cpp).
int bumped_object_version(int current);
// Whether ch may write vnum's record of kind act (SHAPE_OBJECTS/PROTOS/ROOMS/SCRIPTS): the masters
// of objects and mobiles always; otherwise get_permission() on the vnum's zone, which warns ch.
int shape_target_permission(const struct char_data* ch, int act, int vnum);
// Whether vnum has a record: in its zone's world file for objects, mobiles and rooms; in the
// running game (script_table) for scripts, as the script editor loads them from there.
bool shape_record_exists(int act, int vnum);
// Whether the world file of kind act for vnum's zone exists (shaping never creates one).
bool shape_record_file_exists(int act, int vnum);
// "obj", "mob", "room" or "script": the word copy and reset messages and logs name a kind by.
const char* shape_copy_kind_word(int act);
// `shape copy <type> <from> <to>` and `shape reset <type> <number>`; argument is the text after
// the copy/reset word. Each refuses a bad request or asks the builder to confirm.
void shape_copy_command(struct char_data* ch, char* argument);
void shape_reset_command(struct char_data* ch, char* argument);
// Start a checked copy or reset: load, retarget, and wait for the builder's yes.
void shape_copy_start(struct char_data* ch, int act, int from, int to);
void shape_reset_start(struct char_data* ch, int act, int vnum);
// Whether ch's session is a copy or reset waiting for its yes; shape_center hands the next line
// to shape_copy_answer, which writes on "yes", cancels on anything else, and frees either way.
// The script editor's blank script numbered `number` in ch's script session (shapescript.cpp):
// no name, not in the game (index_pos -1), one empty command.
void new_script(struct char_data* ch, int number);
bool shape_copy_pending(const struct char_data* ch);
void shape_copy_answer(struct char_data* ch, char* argument);

#endif /* PROTOS_H */
