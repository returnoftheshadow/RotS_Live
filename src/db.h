/* ************************************************************************
 *   File: db.h                                          Part of CircleMUD *
 *  Usage: header file for database handling                               *
 *                                                                         *
 *  All rights reserved.  See license.doc for complete information.        *
 *                                                                         *
 *  Copyright (C) 1993 by the Trustees of the Johns Hopkins University     *
 *  CircleMUD is based on DikuMUD, Copyright (C) 1990, 1991.               *
 ************************************************************************ */

#ifndef DB_H
#define DB_H

#include <cstddef>
#include <stdio.h> /* For the FILE structure */
#include <string>
#include <vector>

#include "interpre.h" /* For the SPECIAL macro */
#include "platdef.h" /* For sh_int, ush_int, byte, etc. */
#include "structs.h" /* For MAX_NAME_LENGTH and MAX_STRING_LENGTH */

/* arbitrary constants used by index_boot() (must be unique) */
inline constexpr int DB_BOOT_WLD = 0;
inline constexpr int DB_BOOT_MOB = 1;
inline constexpr int DB_BOOT_OBJ = 2;
inline constexpr int DB_BOOT_ZON = 3;
inline constexpr int DB_BOOT_SHP = 4;
inline constexpr int DB_BOOT_MDL = 6;
inline constexpr int DB_BOOT_SCR = 7;

/* names of various files and directories */
inline constexpr char INDEX_FILE[] = "index"; /* index of world files		*/
inline constexpr char MINDEX_FILE[] = "index.min"; /* ... and for mini-mud-mode	*/
inline constexpr char NEWINDEX_FILE[] = "index.new";
inline constexpr char WLD_PREFIX[] = "world/wld"; /* room definitions		*/
inline constexpr char MOB_PREFIX[] = "world/mob"; /* monster prototypes		*/
inline constexpr char OBJ_PREFIX[] = "world/obj"; /* object prototypes		*/
inline constexpr char ZON_PREFIX[] = "world/zon"; /* zon defs & command tables	*/
inline constexpr char SHP_PREFIX[] = "world/shp"; /* shop definitions		*/
inline constexpr char MDL_PREFIX[] = "world/mdl"; /* mudlle(asima) programs     	*/
inline constexpr char SCR_PREFIX[] = "world/scr"; /* scripts */

inline constexpr char CREDITS_FILE[] = "text/credits"; /* for the 'credits' command	*/
inline constexpr char NEWS_FILE[] = "text/news"; /* for the 'news' command	*/
inline constexpr char MOTD_FILE[] = "text/motd"; /* messages of the day / mortal	*/
inline constexpr char IMOTD_FILE[] = "text/imotd"; /* messages of the day / immort	*/
inline constexpr char IDEA_FILE[] = "text/ideas"; /* for the 'idea'-command	*/
inline constexpr char TYPO_FILE[] = "text/typos"; /*         'typo'		*/
inline constexpr char BUG_FILE[] = "text/bugs"; /*         'bug'		*/
inline constexpr char HELP_KWRD_FILE[] = "text/help_tbl"; /* for HELP <keywrd>	       */
inline constexpr char HELP_PAGE_FILE[] = "text/help"; /* for HELP <CR>		*/
inline constexpr char INFO_FILE[] = "text/info"; /* for INFO			*/
inline constexpr char WIZLIST_FILE[] = "text/wizlist"; /* for WIZLIST			*/
inline constexpr char IMMLIST_FILE[] = "text/immlist"; /* for IMMLIST			*/
inline constexpr char BACKGROUND_FILE[] = "text/backgr"; /* for the background story	*/
inline constexpr char POLICIES_FILE[] = "text/policies"; /* player policies/rules	*/
inline constexpr char HANDBOOK_FILE[] = "text/handbook"; /* handbook for new immorts	*/
inline constexpr char SPELL_FILE[] = "text/spel_tbl"; /* for MAN SPELL		*/
inline constexpr char POWER_FILE[] = "text/pray_tbl"; /* for MAN POWER		*/
inline constexpr char ASIMA_FILE[] = "text/mudl_tbl"; /* for MAN ASIMA		*/
inline constexpr char SKILLS_FILE[] = "text/skil_tbl"; /* for MAN SKILL		*/
inline constexpr char SHAPE_FILE[] = "text/shap_tbl"; /* for MAN SHAPE		*/
inline constexpr char MSDP_FILE[] = "text/msdp_tbl"; /* for MAN MSDP */

// The largest text file file_to_string_alloc() loads; a larger one is refused with a SYSERR.
constexpr std::size_t text_file_byte_limit = 128 * 1024;

inline constexpr char LASTDEATH_FILE[] = "../log/lastdeath"; /* the last words of the dead mud */

inline constexpr char PLAYER_FILE[] = "misc/players"; /* the player database		*/
inline constexpr char MESS_FILE[] = "misc/messages"; /* damage message		*/
inline constexpr char SOCMESS_FILE[] = "misc/socials"; /* messgs for social acts	*/
inline constexpr char MAIL_FILE[] = "misc/plrmail"; /* for the mudmail system	*/
inline constexpr char BAN_FILE[] = "misc/badsites"; /* for the siteban system	*/
inline constexpr char XNAME_FILE[] = "misc/xnames"; /* invalid name substrings	*/
inline constexpr char MUDLLE_FILE[] = "misc/mudlle"; /* mudlle programs              */
inline constexpr char MUDLLE_OLDFILE[] = "misc/mudlle.old"; /* backup from shaping        */
inline constexpr char PKILL_FILE[] = "misc/pklist"; /*the list of player killings   */
inline constexpr char CRIME_FILE[] = "misc/crimelist"; /*the list of player crimes	*/

// Exploit/trophy history record types (stored in exploit_record::type).
inline constexpr int EXPLOIT_PK = 1; // PK trophy credited to killers
inline constexpr int EXPLOIT_DEATH = 2; // PvP death record credited to victim
inline constexpr int EXPLOIT_LEVEL = 3; // level gain milestone
inline constexpr int EXPLOIT_BIRTH = 4; // character creation
inline constexpr int EXPLOIT_STAT = 5; // stat milestone
inline constexpr int EXPLOIT_MOBDEATH = 6; // death to an NPC
inline constexpr int EXPLOIT_RETIRED = 8; // character retirement
inline constexpr int EXPLOIT_ACHIEVEMENT = 9; // achievement (Pale Vampire, unretire, namechange)
inline constexpr int EXPLOIT_NOTE = 10; // immortal note entry
inline constexpr int EXPLOIT_POISON = 11; // death by poison
inline constexpr int EXPLOIT_REGEN_DEATH = 12; // death from negative regeneration

// Legacy text player-file format version written by write_player_text.
inline constexpr int SAVE_VERSION = 1;

// Players who load in these rooms [x][...] will be moved to [...][y]
inline constexpr int MAX_MAZE_RENT_MAPPINGS = 6;

static const int mortal_maze_room[MAX_MAZE_RENT_MAPPINGS][2] = {
    { 23500, 10700 }, { 23600, 10700 }, { 23700, 10700 },
    { 23100, 6330 }, { 23200, 6330 }, { 23300, 6330 }
};

// Public procedures implemented in db.cpp.
// Loads all world, player, help, social, script, shop, and config tables at server startup.
void boot_db(void);
// Copies live PC state from ch into st (strips affects temporarily, skips permanent affects,
// updates played time).
void char_to_store(struct char_data*, struct char_file_u*);
// Populates live ch fields, skills, and non-permanent affects from st (allocates as needed).
void store_to_char(const struct char_file_u*, struct char_data*);
// Serializes ch to scratch_path in legacy text format; returns false and unlinks scratch_path on
// I/O error. Requires ch and ch->desc to be non-null.
bool write_player_text(struct char_data* ch, int load_room, const char* scratch_path);
// Loads player name into char_element via load_player and converts old colormasks; returns >= 0
// on success or -1 on error (lowercases name in place).
int load_char(char*, struct char_file_u*);
// Parses legacy player text into char_element via load_player_from_text and converts old
// colormasks; returns >= 0 on success or -1 on error (lowercases name in place).
int load_char_from_text(char*, const char*, struct char_file_u*);
// Saves a live PC (account JSON if linked, else legacy text file) and updates player_table.
// load_room == NOWHERE uses ch->in_room's vnum; notify_char != 0 sends a save message.
void save_char(struct char_data*, int, int);
// Appends a new lowercased name entry to player_table and returns its index.
int create_entry(const char*);
// Returns the case-insensitive player_table index for name, creating one if absent, or -1 if empty.
int ensure_player_index_entry(const char*);
// Ensures a player_table entry for stored_character and updates its metadata from the store.
void update_player_index_entry_from_store(struct char_file_u*);
// Same as above, also recording character_path in ch_file; returns false (setting error_message)
// on an empty character name or a path that does not fit in ch_file.
bool update_player_index_entry_from_store(
    struct char_file_u*, const char*, std::string* error_message = nullptr);
// Initializes a newly created PC with default stats, hometown, height/weight, idnum, and flags.
void init_char(struct char_data*);
// Zeroes ch without freeing prior allocations, allocates profs, and allocates skills/knowledge
// unless mode == MOB_ISNPC.
void clear_char(struct char_data*, int);
// Resets obj to default-constructed obj_data (item_number = -1, in_room = NOWHERE, timer = -1).
void clear_object(struct obj_data*);
// Clears transient runtime links/combat pointers on ch and clamps hit/mana/move to at least 1.
void reset_char(struct char_data*);
// Frees ch and its owned buffers/affects after notifying caches, watchers, and text editors.
void free_char(struct char_data*);
// Stops note editors on obj, notifies watchers, logs unmanaged text, and deletes obj if enabled.
void free_obj(struct obj_data*);
// Binary-searches world[] for room vnum; returns real room index or -1 if absent.
int real_room(int);
// Returns sector_type when valid; otherwise logs a SYSERR for room_number and clamps to the
// nearest valid sector (SECT_INSIDE or last sector).
int checked_sector_type(int sector_type, int room_number);
// Searches mobile_program_zone for mudlle program vnum; returns its index or 0 if not found.
int real_program(int);
// Reads a '~'-terminated string from fl into a newly allocated buffer (caller frees with RELEASE);
// exits the process on EOF or buffer overflow.
char* fread_string(FILE*, const char*);
// Binary-searches obj_index for object vnum; returns real index or -1 if absent.
int real_object(int);
// Binary-searches mob_index for mobile vnum; returns real index or -1 if absent.
int real_mobile(int);
// Sends matching mobile prototypes for searchname to ch and returns the match count.
int vnum_mobile(const char*, const struct char_data*);
// Sends matching object prototypes for searchname to ch and returns the match count.
int vnum_object(const char*, const struct char_data*);
// Records crime (with wit_type) against criminal/victim for every mortal PC in victim's room.
void record_crime(const struct char_data*, const struct char_data*, int, int);
// Appends a deduplicated crime entry by player IDs to crime_record and CRIME_FILE.
void add_crime(int, int, int, int, int);
// Removes crimes witnessed by good-race PC ch (all if criminal == -1, else that criminal ID),
// rewrites CRIME_FILE, and reloads.
void forget_crimes(const struct char_data*, int);
// Prepends exploit records of type recordtype to matching histories (no-op for NPCs/immorts):
// - EXPLOIT_PK credits each fighting player (or fighting pet/orc-friend's master) with a trophy.
// - EXPLOIT_DEATH gives victim one killer entry per such player.
// - Other types add one record to victim using iIntParam and/or chParam (truncated to field size).
// Requires non-null victim, and non-null chParam for EXPLOIT_STAT, EXPLOIT_MOBDEATH,
// EXPLOIT_ACHIEVEMENT, and EXPLOIT_NOTE (ignored for other record types).
void add_exploit_record(int recordtype, struct char_data* victim, int iIntParam, const char* chParam);
// Persists one finished exploit record into recipient's history.
using ExploitRecordWriterFn = void (*)(struct char_data& recipient, const struct exploit_record& record);
// Test-only: routes records from add_exploit_record() to writer instead of write_exploits();
// nullptr restores write_exploits().
void set_exploit_record_writer_for_testing(ExploitRecordWriterFn writer);
// Unlinks legacy exploits/<bucket>/<name>.exploits (ignoring errors) and returns 1.
int delete_exploits_file(const char*);
// Looks up ch in player_table and archives/clears it via move_char_deleted.
void delete_character_file(const struct char_data*);
// Moves player_table[index].ch_file to players/ZZZ/<name> via system() and clears name and idnum.
void move_char_deleted(int);
// System deletion (boot-time idle sweep, immortal 'delete'). Unlinks account-linked characters
// through the account layer; returns false if deletion was refused, leaving the character intact.
bool delete_player_character_by_index(int);
// Writes the legacy bucket directory ("/A-E/".."/ZZZ/") for orig_name into filename; returns 1,
// or 0 if orig_name is empty.
int get_char_directory(const char*, char*);
// Lowercases name in place, finds it in player_table, and loads its account JSON or legacy text
// file into char_element; returns 1 on success or -1 on error.
int load_player(char*, struct char_file_u*);
// Lowercases name in place, verifies player_table membership, and parses legacy key-value text
// into char_element; returns 1 on success or -1 on error.
int load_player_from_text(char*, const char*, struct char_file_u*);

// Implemented in consts.cc

/* Returns an array of size MAX_WEAR that contains item encumbrance multipliers.
 */
sh_int* get_encumb_table();

/* Returns an array of size MAX_WEAR that contains item leg encumbrance
 * multipliers. */
sh_int* get_leg_encumb_table();

// Lookup mode passed to read_object() and read_mobile().
inline constexpr int REAL = 0; // index directly into obj_proto/mob_proto
inline constexpr int VIRT = 1; // virtual number resolved via real_object()/real_mobile()

// Instantiates a new obj_data from prototype nr (REAL index or VIRT vnum) onto object_list;
// returns nullptr for a negative nr or unknown VIRT vnum (a REAL nr > top_of_objt is unchecked).
struct obj_data* read_object(int, int);
// Instantiates a new char_data from prototype nr (REAL index or VIRT vnum) onto character_list;
// returns nullptr if invalid.
struct char_data* read_mobile(int, int);

// One witnessed player crime entry (stored in crime_record[] and CRIME_FILE).
// On disk criminal/victim/witness hold player idnums; in memory they hold player_table indices.
// Bug (latent; add_crime has no live callers): criminal, victim, and witness are sh_int, so
// add_crime truncates idnums above 32767 on disk.
struct crime_record_type {
    int crime_time; // Unix timestamp when the crime was recorded
    sh_int criminal; // criminal idnum (on disk) or player_table index (in memory; -1 if absent)
    sh_int victim; // victim idnum (on disk) or player_table index (in memory; -1 if absent)
    int crime; // crime type code
    sh_int witness; // witness idnum (on disk) or player_table index (in memory; -1 if absent)
    sh_int witness_type; // witness classification code
};

// One zone reset instruction parsed from a .zon file; arg1..arg7 meanings depend on command.
struct reset_com {
    char command; // opcode: 'M' mob, 'O' obj, 'G' give, 'P' put, 'E' equip, 'D' door, etc.
    int if_flag; // if non-zero, execute only when the preceding command succeeded
    int arg1;
    int arg2;
    int arg3;
    int arg4;
    int arg5;
    int arg6;
    int arg7;
    int existing; // live mobs loaded by this command (decremented on extract/tame; capped by arg6)
    // Set by renum_zone_one when an arg failed to resolve yet the command stayed enabled:
    // 0 if valid, else 1 + the failing zone_ref_kind (logged by reset_zone when hit).
    char bad_arg;
    // Common commands:
    //   'M': load a mobile
    //   'O': load an object
    //   'G': give object to mobile
    //   'P': put object into object
    //   'E': equip object on mobile
    //   'D': set door state
};

// Element in mob_index and obj_index prototype tables.
struct index_data {
    int virt; // virtual number of this mob/obj prototype
    int number; // count of live instances of this mob/obj
    SPECIAL(*func); // special procedure assigned to this mob/obj
};

// In-memory player index entry built at boot (player_table[]).
struct player_index_element {
    // Character name, lowercased at creation (first letter capitalized after a rename;
    // heap-allocated, empty when deleted).
    char* name;
    sh_int level; // last saved character level
    sh_int race; // last saved character race
    int idnum; // unique character ID (0 when deleted)
    time_t log_time; // last save/logon Unix timestamp
    long flags; // last saved PLR_* bitmask
    int warpoints; // cached warpoints total
    int rank; // cached current pkill rank (PKILL_UNRANKED if none)
    int totalrank; // cached lifetime pkill rank (PKILL_UNRANKED if none)
    // Storage path to the character file (legacy versioned path or account .character.json path).
    // Sized to 160 bytes in memory so long account email paths fit without failing boot.
    char ch_file[160];
};

// One keyword entry inside a help chapter's sorted index.
struct help_index_element {
    char* keyword; // heap-allocated lowercased help keyword
    long pos; // byte offset in the chapter FILE* where the entry begins
};

// Metadata and open index for one help chapter (help_content[]).
struct help_index_summary {
    char* keyword; // chapter selector keyword
    char* descr; // human-readable chapter description
    char* filename; // path to the chapter text file
    FILE* file; // open FILE* for reading entries (reopened on reload)
    int top_of_helpt; // highest valid index in index[] (entry count - 1; -1 when empty)
    char imm_only; // non-zero if restricted to immortals
    struct help_index_element* index; // array of top_of_helpt + 1 keyword offsets
};

/* exploits */
struct exploit_record {
    // One of the EXPLOIT_* record types.
    int type;
    // asctime() text of when the record was made.
    char chtime[30];
    // Idnum of the victim (PK trophy) or killer (death record). Records read from a legacy file or
    // snapshot, or written by older servers, hold only its low 16 bits.
    long lVictimID;
    // Victim's name (PK trophy), killer's name (death record), or the type's text payload.
    char chVictimName[30];
    int iVictimLevel; /* at time of kill */
    int iKillerLevel; /* at time of kill */
    // Level reached (level), level at the time (stat), -1 (mob death: the killer is an NPC, whose
    // GET_IDNUM is -1), 1 on the first entry of a death; otherwise 0.
    int iIntParam;
};
// Renames a live character and moves its files (account-native or legacy).
// Requires non-null newname (normalized in place). Returns 1 on success, or -1 if refused
// (error_message says why). Refusals before the namechange record change nothing; a failed
// account-storage commit leaves that record (and a fresh save) under the old name.
int rename_char(struct char_data* ch, char* newname, std::string* error_message = nullptr);

// Loads a character's exploit history into *records (newest first):
// - Linked characters read account JSON and remove any leftover legacy exploits/ file.
// - Unlinked characters (or linked without JSON yet) read the legacy file; missing yields empty.
// - A legacy file whose size is not a whole multiple of records is logged, removed, and treated
//   as empty.
// - Returns false (with error_message set) on null records or any lookup/read/decode/remove error.
bool load_exploit_records_for_character(const std::string& root_directory, const std::string& character_name, std::vector<exploit_record>* records, std::string* error_message = nullptr);
// Prepends record to character_name's exploit history (account JSON if linked, else atomic rewrite
// of the legacy binary file); returns false and sets error_message on error.
bool write_exploit_record_for_character(const std::string& root_directory, const std::string& character_name, const exploit_record& record, std::string* error_message = nullptr);
// Loads a character's binary .obj bytes into *bytes (account JSON first, then legacy plrobjs/,
// or empty bytes if absent), backfilling unrecorded v1 enchants; returns false on error.
bool load_object_save_bytes_for_character(const std::string& root_directory, const std::string& character_name, std::string* bytes, std::string* error_message = nullptr);
namespace objects_json {
struct ObjectSaveData;
}
// Records the enchant weapon casts in a save from before enchants were recorded; see db.cpp.
int record_old_object_enchants(objects_json::ObjectSaveData* data);

// Definition of one social command loaded from SOCMESS_FILE.
struct social_messg {
    int hide; // non-zero if invisible actors stay hidden when performing the social
    int min_victim_position; // minimum position required of the victim
    int min_actor_position; // minimum position required of the actor
    char* command; // command word triggering this social
    char* char_no_arg; // message to actor when no target argument is given
    char* others_no_arg; // message to room when no target argument is given
    char* char_found; // message to actor when target is found (if null, target args ignored)
    char* others_found; // message to third-party onlookers when target is found
    char* vict_found; // message to target when target is found
    char* not_found; // message to actor when target argument matches nobody
    char* char_auto; // message to actor when targeting self
    char* others_auto; // message to room when actor targets self
};

// Site-ban enforcement levels stored in ban_list_element::type (ordered: code compares
// >= BAN_NEW and values index ban_types[]; do not renumber).
inline constexpr int BAN_NOT = 0; // site is not banned
inline constexpr int BAN_NEW = 1; // block new character creation from site
inline constexpr int BAN_SELECT = 2; // allow only PLR_SITEOK characters from site
inline constexpr int BAN_ALL = 3; // block all connections from site

// Maximum length (excluding NUL) of a banned host/site pattern.
inline constexpr int BANNED_SITE_LENGTH = 50;
// Linked-list node for a banned host/site entry loaded from BAN_FILE.
struct ban_list_element {
    char name[MAX_NAME_LENGTH + 1]; // immortal who added the ban
    char site[BANNED_SITE_LENGTH + 1]; // banned hostname or IP pattern
    int type; // BAN_* enforcement level
    long date; // Unix timestamp when the ban was created
    struct ban_list_element* next; // next entry in the ban list
};

// Builds the account index and the account-native half of the player table at boot. Declared here
// rather than kept file-local so its boot-failure behaviour can be tested.
void build_account_native_player_index(void);

// Vnum of the mob currently running one_mobile_activity (or -1) and its starting room vnum.
// Logged when world[] receives a negative room index so error reports identify the mob and room.
extern int running_mob_vnum;
extern int running_mob_room_vnum;
// Formats one backtrace_symbols() line as "function(args)+0x1f" into out (empty if unnamed);
// modifies line in place.
void negative_room_caller_name(char* line, char* out, size_t out_size);
// RAII guard that sets running_mob_vnum and running_mob_room_vnum for a scope and restores them.
struct running_mob_guard {
    int saved_vnum; // previous running_mob_vnum restored on destruction
    int saved_room_vnum; // previous running_mob_room_vnum restored on destruction
    // Installs vnum and room_vnum as the active mob context, saving prior values.
    running_mob_guard(int vnum, int room_vnum)
        : saved_vnum(running_mob_vnum)
        , saved_room_vnum(running_mob_room_vnum)
    {
        running_mob_vnum = vnum;
        running_mob_room_vnum = room_vnum;
    }
    // Restores the saved mob and room vnums.
    ~running_mob_guard()
    {
        running_mob_vnum = saved_vnum;
        running_mob_room_vnum = saved_room_vnum;
    }
};

extern char buf[MAX_STRING_LENGTH];
extern char buf1[MAX_STRING_LENGTH];
extern char buf2[MAX_STRING_LENGTH];
extern char arg[MAX_STRING_LENGTH];

#endif /* DB_H */
