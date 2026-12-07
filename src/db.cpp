/* db.cc */

#include "platdef.h"
#include <ctype.h>
#include <cxxabi.h>
#include <dirent.h>
#include <execinfo.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "ascii.h"
#include "color.h"
#include "comm.h"
#include "db.h"
#include "game_time_text.h"
#include "handler.h"
#include "interpre.h"
#include "limits.h"
#include "mail.h"
#include "msdp_mode.h"
#include "mudlle.h"
#include "note_writing.h"
#include "pkill.h"
#include "protos.h"
#include "script.h"
#include "spells.h"
#include "structs.h"
#include "utils.h"
#include "zone.h"

#include "account_cache.h"
#include "account_index.h"
#include "account_errors.h"
#include "account_management.h"
#include "account_ppc.h"
#include "big_brother.h"
#include "char_utils.h"
#include "character_json.h"
#include "damage_meters.h"
#include "exploits_json.h"
#include "mob_options.h"
#include "object_skins.h"
#include "object_text.h"
#include "mob_walker.h"
#include "msdp_autoexits_bit.h"
#include "game_boot_options.h"
#include "mob_progs/banker.h"
#include "mob_progs/mage_prog.h"
#include "mob_progs/ranger_prog.h"
#include "mob_progs/shopkeeper.h"
#include "player_file_finalize.h"
#include "roster_cache.h"
#include "skill_timer.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

/**************************************************************************
 *  declarations of most of the 'global' variables                         *
 ************************************************************************ */

/* The global buffering system */
char buf[MAX_STRING_LENGTH];
char buf1[MAX_STRING_LENGTH];
char buf2[MAX_STRING_LENGTH];
char arg[MAX_STRING_LENGTH];

room_data* room_data::BASE_WORLD = 0;
int room_data::BASE_LENGTH = 0;
int room_data::TOTAL_LENGTH = 0;
room_data_extension* room_data::BASE_EXTENSION = 0;

struct room_data world; // = 0;  new room_data; /* class of rooms      	*/
int top_of_world = 0; /* ref to the top element of world	*/

struct char_data* character_list = 0; /* global linked list of chars	*/
struct index_data* mob_index; /* index table for mobile file	*/
struct char_data* mob_proto; /* prototypes for mobs		*/
int top_of_mobt = 0; /* top of mobile index table	*/

struct obj_data* object_list = 0; /* the global linked list of objs	*/
struct index_data* obj_index; /* index table for object file	*/
struct obj_data* obj_proto; /* prototypes for objs		*/
int top_of_objt = 0; /* top of object index table	*/

struct message_list fight_messages[MAX_MESSAGES]; /* fighting messages	*/

struct script_head* script_table = 0;
int top_of_script_table = 0;

extern char* mobile_program_base[];
char** mobile_program;
int* mobile_program_zone;
int num_of_programs;

struct player_index_element* player_table = 0; /* index to player file	*/
FILE* player_fl = 0; /* file desc of player file	*/
int top_of_p_table = 0; /* ref to top of table		*/
int top_of_p_file = 0; /* ref of size of p file	*/
long top_idnum = 0; /* highest idnum in use		*/

struct crime_record_type* crime_record = 0;
FILE* crime_file = 0;
int num_of_crimes = 0;

int no_mail = 0; /* mail disabled?		*/
int mini_mud = 0; /* mini-mud mode?		*/
int new_mud = 0;
int no_rent_check = 0; /* skip rent check on boot?	*/
long boot_time = 0; /* time of mud boot		*/
int restrict = 0; /* level of game restriction	*/
int boot_mode = 0; /* local var, to let know that reboot goes on */
extern int r_mortal_start_room[]; /* rnum of mortal start room	*/
extern int r_mortal_idle_room[]; /* rnum of mortal idle room	*/
int r_immort_start_room; /* rnum of immort start room	*/
int r_frozen_start_room; /* rnum of frozen start room	*/
int r_retirement_home_room; /* rnum of retirement home      */
char* credits = 0; /* game credits			*/
char* news = 0; /* mud news			*/
char* motd = 0; /* message of the day - mortals */
char* imotd = 0; /* message of the day - immorts */
char* help = 0; /* help screen			*/
char* info = 0; /* info page			*/
char* wizlist = 0; /* list of higher gods		*/
char* immlist = 0; /* list of peon gods		*/
char* background = 0; /* background story		*/
char* handbook = 0; /* handbook for new immortals	*/
char* policies = 0; /* policies page		*/
char* lastdeath = 0; /* policies page		*/
char* spell_tbl = 0; /* spells help			*/
char* power_tbl = 0; /* powers help			*/
char* skill_tbl = 0; /* skills help			*/
char* asima_tbl = 0; /* ASIMA help			*/
char* shape_tbl = 0; /* shape help			*/
char* msdp_tbl = 0; /* msdp help */

FILE* help_fl = 0; /* file for help text		*/
struct help_index_element* help_index = 0; /* the help table		*/
int top_of_helpt; /* top of help index table	*/

long beginning_of_time = 650336715;
struct time_info_data time_info; /* the infomation about the time   */
struct weather_data weather_info; /* the infomation about the weather */

struct char_data* waiting_list = 0; /*list of those with delayed commands*/
struct char_data* fast_update_list = 0; /* list for fast updating */
struct char_data* death_waiting_list = 0; /* list of those flagged to die... */

char world_map[WORLD_AREA + 1];
char small_map[2 * SMALL_WORLD_RADIUS + 3]
              [4 * SMALL_WORLD_RADIUS + 7]; // Ingolemo small_map addition

long judppwd; // password for JUDP IP registration
int judpavailable; // 1 if JUDP is available, 0 otherwise

/* local functions */
void setup_dir(FILE* fl, int room, int dir);
void index_boot(int mode);
void load_rooms(FILE* fl);
void load_mobiles(FILE* mob_f);
void load_objects(FILE* obj_f);
void load_mudlle(FILE* fp);
void load_scripts(FILE* fl);
void check_script_table(void);
bool report_script_negative_room(void);
void draw_map();
void initialiaze_small_map();
void reset_small_map();
void boot_the_shops(FILE* shop_f, const char* filename);
void assign_mobiles(void);
void assign_objects(void);
void assign_rooms(void);
void assign_the_shopkeepers(void);
void build_player_index(void);
void boot_mudlle();
void boot_crimes();
int file_to_string_alloc(const char* name, char** buf);
void check_start_rooms(void);
void renum_world(void);
void reset_time(void);
void clear_char(struct char_data* ch, int mode);
void init_boards(void);
void initialize_buffers();
// void        add_follower(struct char_data *ch, struct char_data *leader);
char* fread_line(FILE* fp);
void move_char_deleted(int index);

/* external functions */
extern struct descriptor_data* descriptor_list;
void load_messages(void);
void weather_and_time(int mode);
void assign_command_pointers(void);
// void	assign_spell_pointers(void);
void boot_social_messages(void);
void update_obj_file(void); /* In objsave.c */
void sort_commands(void);
void load_banned(void);
// void	Read_Invalid_List(void);
struct help_index_element* build_help_index(FILE* fl, int* num,
    struct help_index_element** listpt);
void decrypt_line(unsigned char* line, int len);

extern struct skill_data skills[MAX_SKILLS];
extern byte language_number;
extern byte language_skills[];

extern struct help_index_summary help_content[];
extern int help_summary_length;

extern long race_affect[];
extern struct char_data* combat_list;

extern universal_list* affected_list;
extern universal_list* affected_list_pool;

#define SAVEBUFLEN 3400

unsigned char pwdcrypt[MAX_PWD_LENGTH];

/*************************************************************************
 *  routines for booting the system                                       *
 *********************************************************************** */

/* thith is necessary for the autowiz system */
void reboot_wizlists(void)
{
    file_to_string_alloc(WIZLIST_FILE, &wizlist);
    file_to_string_alloc(IMMLIST_FILE, &immlist);
}

ACMD(do_reload)
{
    int i, tmp;

    one_argument(argument, arg);

    if (!str_cmp(arg, "all") || *arg == '*') {
        file_to_string_alloc(NEWS_FILE, &news);
        file_to_string_alloc(CREDITS_FILE, &credits);
        file_to_string_alloc(MOTD_FILE, &motd);
        file_to_string_alloc(IMOTD_FILE, &imotd);
        file_to_string_alloc(HELP_PAGE_FILE, &help);
        file_to_string_alloc(INFO_FILE, &info);
        file_to_string_alloc(WIZLIST_FILE, &wizlist);
        file_to_string_alloc(IMMLIST_FILE, &immlist);
        file_to_string_alloc(POLICIES_FILE, &policies);
        file_to_string_alloc(HANDBOOK_FILE, &handbook);
        file_to_string_alloc(BACKGROUND_FILE, &background);
        file_to_string_alloc(SPELL_FILE, &spell_tbl);
        file_to_string_alloc(POWER_FILE, &power_tbl);
        file_to_string_alloc(SKILLS_FILE, &skill_tbl);
        file_to_string_alloc(ASIMA_FILE, &asima_tbl);
        file_to_string_alloc(SHAPE_FILE, &shape_tbl);
        file_to_string_alloc(MSDP_FILE, &msdp_tbl);
    } else if (!str_cmp(arg, "wizlist"))
        file_to_string_alloc(WIZLIST_FILE, &wizlist);
    else if (!str_cmp(arg, "immlist"))
        file_to_string_alloc(IMMLIST_FILE, &immlist);
    else if (!str_cmp(arg, "news"))
        file_to_string_alloc(NEWS_FILE, &news);
    else if (!str_cmp(arg, "credits"))
        file_to_string_alloc(CREDITS_FILE, &credits);
    else if (!str_cmp(arg, "motd"))
        file_to_string_alloc(MOTD_FILE, &motd);
    else if (!str_cmp(arg, "imotd"))
        file_to_string_alloc(IMOTD_FILE, &imotd);
    else if (!str_cmp(arg, "help"))
        file_to_string_alloc(HELP_PAGE_FILE, &help);
    else if (!str_cmp(arg, "info"))
        file_to_string_alloc(INFO_FILE, &info);
    else if (!str_cmp(arg, "policy"))
        file_to_string_alloc(POLICIES_FILE, &policies);
    else if (!str_cmp(arg, "handbook"))
        file_to_string_alloc(HANDBOOK_FILE, &handbook);
    else if (!str_cmp(arg, "background"))
        file_to_string_alloc(BACKGROUND_FILE, &background);
    else if (!str_cmp(arg, "spel_tbl"))
        file_to_string_alloc(SPELL_FILE, &spell_tbl);
    else if (!str_cmp(arg, "pray_tbl"))
        file_to_string_alloc(POWER_FILE, &power_tbl);
    else if (!str_cmp(arg, "skil_tbl"))
        file_to_string_alloc(SKILLS_FILE, &skill_tbl);
    else if (!str_cmp(arg, "mudl_tbl"))
        file_to_string_alloc(ASIMA_FILE, &asima_tbl);
    else if (!str_cmp(arg, "shap_tbl"))
        file_to_string_alloc(SHAPE_FILE, &shape_tbl);
    else if (!str_cmp(arg, "msdp_tbl"))
        file_to_string_alloc(MSDP_FILE, &msdp_tbl);
    else if (!str_cmp(arg, "xhelp")) {
        for (tmp = 0; tmp < help_summary_length; tmp++) {
            if (help_content[tmp].file)
                fclose(help_content[tmp].file);

            if (!(help_content[tmp].file = fopen(help_content[tmp].filename, "r")))
                return;
            else {
                for (i = 0; i < help_content[tmp].top_of_helpt; i++)
                    RELEASE(help_content[tmp].index[i].keyword);
                RELEASE(help_content[tmp].index);
                build_help_index(help_content[tmp].file,
                    &(help_content[tmp].top_of_helpt),
                    &(help_content[tmp].index));
            }
        }
    } else {
        send_to_char("Unknown reload option.\n\r", ch);
        return;
    }

    send_to_char("Okay.\n\r", ch);
}

/* body of the booting system */
char* mudlle_converter(const char*);
void boot_db(void)
{
    int i, tmp;
    extern int no_specials;
    FILE* f;

    log("Boot db -- BEGIN.");
    boot_mode = 1;

    // Enable the account-resolution cache for the live server (it stays OFF in the test binary, which
    // never calls boot_db). read_account_file / find_linked_character_owner_account now memoize their
    // O(N) directory scans, with a full flush on every account.json write (write_account_file). See
    // account_cache.h. This is the adopted Phase-1 optimization; JSON serialize/deserialize stay on v1.
    account_cache::set_enabled(true);
    roster_cache::set_enabled(true);
    // The game chdir()s into lib/ before this runs, so every account path in the server is composed
    // against ".". The index records that root and refuses to answer a resolver called with any
    // other one (it would hand back paths from this tree) -- see account_index.h.
    account_index::set_root_directory(".");
    account_index::set_enabled(true);
    log("Account-resolution cache: enabled.");

    // A name-keyed table with the same name twice cannot write a character that holds values in
    // both slots -- the file would carry a duplicate key and no reader would take it back. That is a
    // static defect in the tables, so it is reported once here rather than rediscovered by every
    // save. Not fatal: it only bites the characters holding both, and save_char refuses exactly
    // those with a reason.
    for (const character_json::NamedKeyCollision& collision : character_json::named_key_collisions()) {
        std::string slots;
        for (int index : collision.indices) {
            if (!slots.empty())
                slots += ", ";
            slots += std::to_string(index);
        }
        sprintf(buf, "Table check: %s slots %s all produce the key '%s'. A character with values in more than one of them cannot be saved.",
            collision.table.c_str(), slots.c_str(), collision.key.c_str());
        log(buf);
        mudlog(buf, BRF, LEVEL_IMMORT, TRUE);
    }

    log("Resetting the game time:");
    reset_time();
    log("Allocating the primary memory.");
    initialize_buffers();

    log("Reading news, credits, help, bground, info & motds.");
    file_to_string_alloc(NEWS_FILE, &news);
    file_to_string_alloc(CREDITS_FILE, &credits);
    file_to_string_alloc(MOTD_FILE, &motd);
    file_to_string_alloc(IMOTD_FILE, &imotd);
    file_to_string_alloc(HELP_PAGE_FILE, &help);
    file_to_string_alloc(INFO_FILE, &info);
    file_to_string_alloc(WIZLIST_FILE, &wizlist);
    file_to_string_alloc(IMMLIST_FILE, &immlist);
    file_to_string_alloc(POLICIES_FILE, &policies);
    file_to_string_alloc(HANDBOOK_FILE, &handbook);
    file_to_string_alloc(BACKGROUND_FILE, &background);
    file_to_string_alloc(LASTDEATH_FILE, &lastdeath);
    file_to_string_alloc(MSDP_FILE, &msdp_tbl);

    log("Opening help files.");
    for (tmp = 0; tmp < help_summary_length; tmp++) {
        //       log(help_content[tmp].filename);
        if (!(help_content[tmp].file = fopen(help_content[tmp].filename, "r")))
            log("   Could not open help file.");
        else {
            build_help_index(help_content[tmp].file,
                &(help_content[tmp].top_of_helpt),
                &(help_content[tmp].index));
            sprintf(buf, "Chapter %s, %d entries.", help_content[tmp].keyword,
                help_content[tmp].top_of_helpt);
            log(buf);
        }
    }
    log("Loading script table.");
    index_boot(DB_BOOT_SCR);

    log("Loading zone table.");
    index_boot(DB_BOOT_ZON);

    log("Drawing map");
    draw_map();

    /* Ingolemo small map addition */
    log("Drawing small map");
    initialiaze_small_map();

    log("Loading mudlle programs.");
    index_boot(DB_BOOT_MDL);
    log("Converting mudlle programs.");
    boot_mudlle();

    log("Loading rooms.");
    index_boot(DB_BOOT_WLD);

    log("Renumbering rooms.");
    renum_world();

    log("Checking start rooms.");
    check_start_rooms();

    log("Loading mobs and generating index.");
    index_boot(DB_BOOT_MOB);

    log("Loading objs and generating index.");
    index_boot(DB_BOOT_OBJ);

    log("Applying object skins.");
    apply_object_skins();

    log("Renumbering zone table.");
    renum_zone_table();

    log("Checking scripts for vnums that do not exist.");
    check_script_table();

    log("Generating player index.");
    build_player_index();

    log("Loading pkill list.");
    boot_pkills();

    log("Loading crime list.");
    boot_crimes();

    log("Loading fight messages.");
    load_messages();

    log("Loading social messages.");
    boot_social_messages();

    if (!no_specials) {
        log("Loading shops.");
        index_boot(DB_BOOT_SHP);
    }

    log("   Commands.");
    assign_command_pointers();

    log("Sorting command list.");
    sort_commands();

    log("Booting mail system.");
    if (!scan_file()) {
        log("    Mail boot failed -- Mail system disabled");
        no_mail = 1;
    }

    log("Loading boards and mail.");
    init_boards();

    log("Reading banned site and invalid-name list.");
    load_banned();

    if (!no_rent_check) {
        log("Deleting timed-out crash and rent files:");
        update_obj_file();
        log("Done.");
    }

    for (i = 0; i <= top_of_zone_table; i++) {
        vmudlog(NRM, "Resetting %s (rooms %d-%d).", zone_table[i].name,
            i ? (zone_table[i - 1].top + 1) : 0, zone_table[i].top);
        reset_zone(i);
    }

    log("Assigning function pointers:");

    if (!no_specials) {
        log("   Shopkeepers.");
        assign_the_shopkeepers();
        log("   Mobiles.");
        assign_mobiles();
        log("   Objects.");
        assign_objects();
        log("   Rooms.");
        assign_rooms();
    }

    log("Reading game boot options.");
    boot_options_load();

    log("Checking barter vendors.");
    vendor_config_boot();

    log("Checking bankers.");
    banker_config_boot();

    log("Checking ranger mobs.");
    ranger_config_boot();

    log("Checking mage mobs.");
    mage_config_boot();

    walker_config_boot();

    boot_time = time(0);

    log("Recounting zone powers.");
    recalc_zone_power();

    log("Obtaining JUDP password.");
    if (!(f = fopen("../judp/password", "rb"))) {
        log("Could not open /judp/password, disabling JUDP.");
        judpavailable = 0;
    } else {
        fscanf(f, "%ld", &judppwd);
        judpavailable = 1;
        if (ferror(f)) {
            log("Could not read /judp/password, disabling JUDP.");
            judpavailable = 0;
        }
        fclose(f);
    }

    log("Boot db -- DONE.");
    boot_mode = 0;

    // Initialize the Big Brother system after we have our weather data and
    // our map.
    game_rules::big_brother::create(weather_info, &world);
    game_timer::skill_timer::create(weather_info, &world);
}

/* reset the time in the game from file */
void reset_time(void)
{

    void initialize_weather();

    time_info = mud_time_passed(time(0), beginning_of_time);
    initialize_weather();
    game_time_text::refresh();
}

void inc_p_table(void)
{
    struct player_index_element* tmpel;

    CREATE(tmpel, struct player_index_element, top_of_p_table + 2);
    if (!tmpel) {
        perror("inc_p_table");
        exit(1);
    }
    memcpy(tmpel, player_table,
        (top_of_p_table + 1) * sizeof(player_index_element));

    RELEASE(player_table);
    player_table = tmpel;
    top_of_p_table++;
}

namespace {

int find_player_table_index_by_name(const char* name)
{
    if (name == nullptr || *name == '\0')
        return -1;

    for (int index = 0; index <= top_of_p_table; ++index) {
        if (player_table[index].name && ascii::equals_ignoring_case(player_table[index].name, name)) {
            return index;
        }
    }

    return -1;
}

[[noreturn]] void fail_duplicate_player_index_entry(const char* name, const char* source_a, const char* source_b)
{
    sprintf(buf, "Duplicate character '%s' found in both %s and %s while building player_table.",
        name ? name : "(null)", source_a ? source_a : "unknown source", source_b ? source_b : "unknown source");
    log(buf);
    exit(1);
}

bool read_text_file_contents(const std::string& path, std::string* contents)
{
    if (contents == nullptr)
        return false;

    FILE* file = std::fopen(path.c_str(), "rb");
    if (file == nullptr)
        return false;

    std::string text;
    char buffer[1024];
    while (true) {
        const size_t bytes_read = std::fread(buffer, sizeof(char), sizeof(buffer), file);
        if (bytes_read > 0)
            text.append(buffer, bytes_read);

        if (bytes_read < sizeof(buffer)) {
            if (std::ferror(file)) {
                std::fclose(file);
                return false;
            }
            break;
        }
    }

    std::fclose(file);
    *contents = std::move(text);
    return true;
}

bool has_suffix(const std::string& value, const std::string& suffix)
{
    return value.size() >= suffix.size() && value.compare(value.size() - suffix.size(), suffix.size(), suffix) == 0;
}

bool is_versioned_legacy_player_entry_name(const char* entry_name, const char* normalized_name)
{
    if (entry_name == nullptr || normalized_name == nullptr)
        return false;

    const size_t normalized_length = strlen(normalized_name);
    if (strncmp(entry_name, normalized_name, normalized_length) != 0 || entry_name[normalized_length] != '.')
        return false;

    const char* suffix = entry_name + normalized_length + 1;
    for (int field_index = 0; field_index < 5; ++field_index) {
        if (*suffix == '\0')
            return false;

        while (*suffix != '\0' && *suffix != '.') {
            if (!std::isdigit(static_cast<unsigned char>(*suffix)))
                return false;
            ++suffix;
        }

        if (field_index < 4) {
            if (*suffix != '.')
                return false;
            ++suffix;
        }
    }

    return *suffix == '\0';
}

bool directory_has_versioned_legacy_player_entry(const char* directory_path, const char* normalized_name)
{
    DIR* directory = opendir(directory_path);
    if (directory == nullptr)
        return false;

    bool found = false;
    while (dirent* entry = readdir(directory)) {
        if (entry->d_name[0] == '.')
            continue;
        if (is_versioned_legacy_player_entry_name(entry->d_name, normalized_name)) {
            found = true;
            break;
        }
    }

    closedir(directory);
    return found;
}

void populate_player_index_entry_from_store(const char_file_u& stored_character, const std::string& character_path)
{
    if (find_player_table_index_by_name(stored_character.name) >= 0)
        fail_duplicate_player_index_entry(stored_character.name, "legacy player index", character_path.c_str());

    char_file_u indexed_character = stored_character;
    std::string error_message;
    if (!update_player_index_entry_from_store(&indexed_character, character_path.c_str(), &error_message)) {
        sprintf(buf, "Failed to add account-native character %s to the player index: %s",
            stored_character.name, error_message.c_str());
        log(buf);
        exit(1);
    }

    top_idnum = MAX(top_idnum, indexed_character.specials2.idnum);
}

namespace {

    // Characters the boot walk could not read. Each one already logs its own line, but a line per
    // character buried in the syslog is not a report: a character missing from player_table cannot
    // be selected, and the player is simply told it does not exist. The count is mudlogged beside
    // the quarantine count so it is seen rather than found later.
    std::size_t g_unreadable_character_files_at_boot = 0;
    // Buckets that would not open during the walk. Each one hides an unknown number of accounts.
    std::size_t g_unreadable_buckets_at_boot = 0;
    // Records the walk could not read or parse AT ALL -- the only class MAX_QUARANTINED_RECORDS_AT_BOOT
    // is a detector for. Its rationale is ours: a serialization or normalize_email change breaks every
    // record at once, so six of them means we shipped something. Everything else quarantine files --
    // a record sitting where its own email does not resolve, a legacy flat record with no usable
    // address, a bucket that would not open -- is an operator's doing, and a system administrator who
    // copied an account directory in place did not intend to stop the server. Counting those against
    // the limit locked every player out over litter: one copied directory files TWO entries, so three
    // of them passed the limit. They stay quarantined, counted and listed; they just do not refuse the
    // boot.
    std::size_t g_unparseable_account_records_at_boot = 0;

    void visit_account_record_for_boot_index(const account::AccountRecordOnDisk& record)
    {
        if (!record.parsed) {
            if (record.unreadable_bucket)
                ++g_unreadable_buckets_at_boot;
            else
                ++g_unparseable_account_records_at_boot;
            // The single most likely failure -- a corrupt account.json -- must leave per-record
            // evidence in the log, not just the aggregate count; this mirrors the message the
            // exit(1) it replaced used to print.
            sprintf(buf, "Failed to read account-native index source '%s': %s",
                record.record_path.c_str(), record.failure_reason.c_str());
            log(buf);
            const std::string filed_under = account::account_index_quarantine_key(record);
            account_index::quarantine(filed_under, record.record_path, record.failure_reason);
            // A quarantined record locks its owner out of the game, so it belongs in the list an
            // immortal can ask about after boot, not only in `account index`.
            account_errors::record(account_errors::Source::Boot, filed_under, std::string(), record.failure_reason);
            return;
        }

        if (record.directory_layout) {
            // The record must be AT the path its own email says it is at. Every other path in the
            // server -- save_char, character reads, the roster -- is composed from
            // normalize_email(account.normalized_email) and a bucket computed from it, so a record
            // filed anywhere else is one the running game cannot find: its saves would land in a
            // second directory beside it and its characters would read as absent. Comparing the
            // whole canonical path rather than just the directory name is what also catches a record
            // sitting in the wrong BUCKET, whose name matches perfectly.
            //
            // An earlier version of this compared normalize_email() on both sides, which ACCEPTED a
            // directory that differs only in case. That is worse than quarantining it: the walk then
            // reaches the character loop below, whose read resolves through the normalized directory
            // and gets ENOENT, which inspect_account_character_file_from_record reports as "does not
            // exist" -- so every character on the account is dropped from the player index with no
            // log line and no counter. Refusing the record is the loud failure; accepting it is the
            // silent one.
            const std::string declared_email = account::normalize_email(record.account.normalized_email);
            const std::string canonical_record_path = "./accounts/"
                + account::account_bucket_for_name(declared_email) + "/" + declared_email + "/account.json";
            if (record.record_path != canonical_record_path) {
                sprintf(buf, "Account-native index source '%s' is not at the path its email '%s' resolves to ('%s').",
                    record.record_path.c_str(), record.account.normalized_email.c_str(), canonical_record_path.c_str());
                log(buf);

                const std::string filed_under = account::account_index_quarantine_key(record);
                account_index::quarantine(filed_under, record.record_path, buf);

                // Reserve the address the record DECLARES as well as the one it is filed under.
                // They are different in exactly this case, and the declared one is what its owner
                // types at the login prompt -- leave it unreserved and it reads as free, so
                // registration writes a fresh empty account at the player's real address while
                // their record sits inert under the other name.
                if (!declared_email.empty() && declared_email != filed_under)
                    account_index::quarantine(declared_email, record.record_path, buf);
                // One record, however many addresses it reserves: record it once, under the address
                // it is filed under. buf already names the address it declares.
                account_errors::record(account_errors::Source::Boot, filed_under, std::string(), buf);
                return;
            }
        } else {
            // A legacy flat record that discloses no usable email cannot be reached by
            // find_path_by_email/find_email_by_account_name once the index is authoritative (Task
            // 5), so silently indexing nothing for it would make the record vanish -- neither
            // indexed, quarantined, nor counted. Quarantine it instead, keyed by its own path since
            // it has revealed no email to key it by.
            if (account::normalize_email(record.account.normalized_email).empty()) {
                sprintf(buf, "Legacy flat account record '%s' has no usable email address.",
                    record.record_path.c_str());
                log(buf);
                const std::string filed_under = account::account_index_quarantine_key(record);
                account_index::quarantine(filed_under, record.record_path, buf);
                account_errors::record(account_errors::Source::Boot, filed_under, std::string(), buf);
                return;
            }
        }

        account_index::upsert(record.account, record.record_path, !record.directory_layout);

        // Legacy flat records have no per-account directory, so their characters are not
        // account-native -- nothing further to index for this record (see task addendum).
        if (!record.directory_layout)
            return;

        // record.record_path is ".../<email>/account.json"; its parent directory is the account
        // directory that owns every character file linked to this record.
        static const std::string account_json_suffix = "/account.json";
        const std::string account_directory = record.record_path.substr(
            0, record.record_path.size() - account_json_suffix.size());

        for (const std::string& character_name : record.account.characters) {
            // The record we just parsed IS the account, so its directory is already known. Both
            // reads below therefore take the *_from_record forms, which resolve nothing: the
            // name-taking forms would call read_account_file -> find_account_file_path_by_account_name
            // and account_character_directory -> resolve_account_storage_key, both of which consult
            // the very index this walk is still building. That made correctness depend on the upsert
            // above happening before this loop; it no longer does, and nothing here touches the
            // index at all.
            //
            // The name mirrors character_json_file_name (account_management.cpp:85), which is
            // slug + ".character.json" where the slug is normalize_account_name. That helper is
            // private to the account_management translation unit and is not visible here, so the
            // two pieces are composed directly. If either ever changes, this line changes with it.
            const std::string character_path = account_directory + "/"
                + account::normalize_account_name(character_name) + ".character.json";

            char_file_u stored_character {};
            std::string error_message;
            if (!account::read_account_character_file_from_record(".", record.account, character_name, &stored_character, &error_message)) {
                const std::string read_error = error_message;
                bool account_character_exists = false;
                std::string inspect_error;
                // A per-character asset failure is NOT the account's failure. The account.json we
                // are walking parsed perfectly well; one of the character files it points at did
                // not. Quarantining here would erase the account's keys and reserve its email, which
                // locks the player out of every OTHER character they own and refuses their address
                // for account creation -- over a file that has nothing to do with the record's own
                // integrity. And it is reachable: one unknown skill/slot/flag NAME rejects an entire
                // character file in this codebase, so a single legacy character would take its
                // owner's whole account down with it.
                //
                // So this is treated exactly as the !account_character_exists case just below
                // already is: log it and go on to the next character. Only a failure of account.json
                // ITSELF quarantines the account. The log line is the only evidence that this
                // character did not make it into player_table, so it stays.
                if (!account::inspect_account_character_file_from_record(".", record.account, character_name, &account_character_exists, &inspect_error)) {
                    sprintf(buf, "Failed to inspect account-native character file '%s': %s (account '%s' stays usable; this character is not in the player index)",
                        character_path.c_str(), inspect_error.c_str(), record.record_path.c_str());
                    log(buf);
                    // The line above carries the path and the caveat; this carries the two names, so
                    // the character can be asked about by name once boot has scrolled past.
                    account_errors::record(account_errors::Source::Boot, record.account.account_name,
                        character_name, inspect_error);
                    ++g_unreadable_character_files_at_boot;
                    continue;
                }

                if (!account_character_exists)
                    continue;

                sprintf(buf, "Failed to read account-native character file '%s': %s (account '%s' stays usable; this character is not in the player index)",
                    character_path.c_str(), read_error.c_str(), record.record_path.c_str());
                log(buf);
                account_errors::record(account_errors::Source::Boot, record.account.account_name,
                    character_name, read_error);
                ++g_unreadable_character_files_at_boot;
                continue;
            }

            populate_player_index_entry_from_store(stored_character, character_path);
        }
    }

} // namespace


int load_player_from_account_json_path(const char* name, const char* player_path, struct char_file_u* char_element)
{
    if (player_path == nullptr || *player_path == '\0') {
        sprintf(buf, "Couldn't find account-native character file path for %s\n", name);
        log(buf);
        return -1;
    }

    std::string json_text;
    if (!read_text_file_contents(player_path, &json_text)) {
        sprintf(buf, "Couldn't read account-native character file for %s from %s\n", name, player_path);
        log(buf);
        return -1;
    }

    character_json::CharacterData character_data;
    std::string error_message;
    if (!character_json::deserialize_character_from_json(json_text, &character_data, &error_message)
        || !character_json::apply_character_data_to_store(character_data, char_element, &error_message)) {
        sprintf(buf, "Couldn't parse account-native character file for %s from %s: %s\n",
            name, player_path, error_message.c_str());
        log(buf);
        return -1;
    }

    const int player_index = find_player_table_index_by_name(name);
    if (player_index < 0) {
        sprintf(buf, "load_player: account-native player %s not in player_table", name);
        log(buf);
        return -1;
    }

    char_element->player_index = player_index;
    return 1;
}

} // namespace

void build_account_native_player_index(void)
{
    // Per run, not per process: this is no longer only ever called once from boot_db.
    g_unreadable_character_files_at_boot = 0;
    g_unreadable_buckets_at_boot = 0;
    g_unparseable_account_records_at_boot = 0;

    std::string error_message;
    if (!account::for_each_account_record_on_disk(".", visit_account_record_for_boot_index, &error_message)) {
        // "No accounts directory yet" is a legitimate first boot: the index is correctly empty and
        // stays authoritative. Any OTHER failure (EACCES after a hand deploy, EMFILE/ENFILE) means
        // the index is empty because the directory could not be read, not because there is nothing
        // in it -- and an empty authoritative index answers every login with "No account exists for
        // that email address.", the exact string interpre.cpp matches to offer the player a NEW
        // account. Every player on the box would be told their account is gone and invited to
        // register over it. Fall back to the directory scan, which reports the real error instead.
        if (access("./accounts", F_OK) != 0 && errno == ENOENT)
            return;

        sprintf(buf, "Account index: %s. The index is NOT authoritative; account lookups fall back to scanning.",
            error_message.c_str());
        log(buf);
        mudlog(buf, BRF, LEVEL_IMMORT, TRUE);
        account_index::clear();
        account_index::set_enabled(false);
        return;
    }

    if (g_unreadable_buckets_at_boot > 0) {
        // One unreadable bucket is a fifth of the address space gone: the index is missing an unknown
        // number of accounts, and each such bucket counts as a SINGLE quarantined record, so five of
        // them (the whole letter range) does not even reach MAX_QUARANTINED_RECORDS_AT_BOOT. An
        // authoritative index that is missing accounts answers "No account exists for that email
        // address." for every one of them -- the string interpre.cpp matches to offer a new account.
        // Fall back to scanning, which refuses with the real error instead, exactly as the
        // whole-directory failure above does.
        sprintf(buf, "Account index: %lu account bucket(s) could not be read. The index is NOT authoritative; account lookups fall back to scanning.",
            static_cast<unsigned long>(g_unreadable_buckets_at_boot));
        log(buf);
        mudlog(buf, BRF, LEVEL_IMMORT, TRUE);
        // Disabled for LOOKUPS, but deliberately NOT cleared. The quarantine entries record which
        // buckets could not be read, and that is exactly what the creation guard and the per-address
        // reservation consult to refuse the addresses inside them while letting every other address
        // through. Clearing here threw that away at the only moment it mattered, which turned one
        // bucket with a bad mode into a server-wide refusal of all account creation. The whole-tree
        // failure above still clears, because nothing was read there at all.
        account_index::set_enabled(false);
        return;
    }

    const std::size_t quarantined = account_index::quarantined_count();
    if (quarantined > 0) {
        sprintf(buf, "Account index: %lu record(s) quarantined; use the account index wizard command to list them.",
            static_cast<unsigned long>(quarantined));
        log(buf);
        mudlog(buf, BRF, LEVEL_IMMORT, TRUE);
    }

    if (g_unreadable_character_files_at_boot > 0) {
        // Not fatal and deliberately not counted against MAX_QUARANTINED_RECORDS_AT_BOOT: a bad
        // character file is not the account's failure, and refusing the boot over one would lock
        // its owner out of every other character they own. But it must not be silent -- each of
        // these is a character that cannot be selected, and the player is told only that it does
        // not exist.
        sprintf(buf, "Account index: %lu account-native character file(s) could not be read and are NOT in the player index; see the per-character lines above.",
            static_cast<unsigned long>(g_unreadable_character_files_at_boot));
        log(buf);
        mudlog(buf, BRF, LEVEL_IMMORT, TRUE);
    }

    if (g_unparseable_account_records_at_boot > account_index::MAX_QUARANTINED_RECORDS_AT_BOOT) {
        sprintf(buf, "Account index: %lu unreadable account records exceeds the limit of %lu. Refusing to boot.",
            static_cast<unsigned long>(g_unparseable_account_records_at_boot),
            static_cast<unsigned long>(account_index::MAX_QUARANTINED_RECORDS_AT_BOOT));
        log(buf);
        exit(1);
    }

    // size() counts quarantined records too -- they are indexed, and hold their address -- so name
    // them here rather than letting the total read as "accounts that resolve".
    sprintf(buf, "Account index: %lu record(s) indexed, %lu of them quarantined.",
        static_cast<unsigned long>(account_index::size()),
        static_cast<unsigned long>(account_index::quarantined_count()));
    log(buf);
}

//  Reads a field from the player filename format (using FAT as index)

int read_filename_field(int pos, char* field, const char* fname)
{
    int field_pos;

    memset(field, 0, 99);
    field_pos = 0;
    while ((pos < 79) && /* (fname[pos] != 0) && */ (fname[pos] != '.')) {
        field[field_pos] = fname[pos];
        field_pos++;
        pos++;
    }
    field[MAX(79, field_pos)] = '\n';
    return pos;
}

/* New index build for the new player files */
void build_directory(const char* TheDir)
{
    DIR* dp;
    struct dirent* dentry;
    char* tmpch;
    int i;

    CREATE(tmpch, char, 100);
    dp = opendir(TheDir);
    if (dp)
        dentry = readdir(dp);
    else
        dentry = 0;

    while (dentry) {
        if (dentry->d_name[0] == '.' || !strncmp(dentry->d_name, "CVS", 3)) {
            dentry = readdir(dp);
            continue;
        }

        i = read_filename_field(0, tmpch, dentry->d_name);
        tmpch[i] = 0;
        if (!is_versioned_legacy_player_entry_name(dentry->d_name, tmpch)
            && directory_has_versioned_legacy_player_entry(TheDir, tmpch)) {
            dentry = readdir(dp);
            continue;
        }
        if (find_player_table_index_by_name(tmpch) >= 0)
            fail_duplicate_player_index_entry(tmpch, "legacy player index", dentry->d_name);
        create_entry(tmpch);

        i = read_filename_field(i + 1, tmpch, dentry->d_name);
        player_table[top_of_p_table].level = atoi(tmpch);

        i = read_filename_field(i + 1, tmpch, dentry->d_name);
        player_table[top_of_p_table].race = atoi(tmpch);

        i = read_filename_field(i + 1, tmpch, dentry->d_name);
        player_table[top_of_p_table].idnum = atoi(tmpch);

        i = read_filename_field(i + 1, tmpch, dentry->d_name);
        player_table[top_of_p_table].log_time = atoi(tmpch);

        i = read_filename_field(i + 1, tmpch, dentry->d_name);
        player_table[top_of_p_table].flags = atoi(tmpch);

        sprintf(player_table[top_of_p_table].ch_file, "%s%s", TheDir,
            dentry->d_name);

        top_idnum = MAX(top_idnum, player_table[top_of_p_table].idnum);

        dentry = readdir(dp);
    } // while (dentry)
    closedir(dp);
    RELEASE(tmpch);
}

// Copies a character's stored file into players/ZZZ/<name>, the archive the legacy delete path has
// always written. Used for account-native characters, whose real file is removed by the account
// layer (which cannot leave it behind for us to move), so the copy has to happen first.
static bool archive_character_file_copy(const char* source_path, const char* name)
{
    if (source_path == nullptr || *source_path == '\0')
        return false;

    FILE* source = fopen(source_path, "rb");
    if (source == nullptr)
        return false;

    char archive_path[128];
    std::snprintf(archive_path, sizeof(archive_path), "players/ZZZ/%s", name);
    FILE* archive = fopen(archive_path, "wb");
    if (archive == nullptr) {
        fclose(source);
        return false;
    }

    char chunk[4096];
    size_t bytes_read;
    bool copied = true;
    while ((bytes_read = fread(chunk, 1, sizeof(chunk), source)) > 0) {
        if (fwrite(chunk, 1, bytes_read, archive) != bytes_read) {
            copied = false;
            break;
        }
    }
    if (ferror(source))
        copied = false;

    fclose(source);
    if (fclose(archive) != 0)
        copied = false;

    if (!copied)
        remove(archive_path);

    return copied;
}

// Removes the character at player_table[index] from the game, for system deletions: the boot-time
// sweep of idle low-level characters and the immortal 'delete' command.
//
// Account-linked characters have to be unlinked through the account layer. account.json keeps its
// own list of linked characters, so moving the character file aside on its own leaves the account
// pointing at a file that is no longer there: the character still shows in the roster (rendered as
// "[ ?? ???]" because its file cannot be read) and can never be selected again, because selection
// falls through to a migration that has no legacy file left to migrate. Only the player-initiated
// self-delete used to unlink properly; these two paths did not.
//
// Returns false when nothing was deleted. That happens when the character lives in account storage
// but its owning account could not be resolved or updated, or when the players/ZZZ archive could
// not be written. Skipping is the safe outcome - the character stays intact and gets looked at
// again on the next boot - so callers should not treat it as a hard error.
bool delete_player_character_by_index(int index)
{
    if (index < 0 || index > top_of_p_table)
        return false;
    if (player_table[index].name == nullptr || player_table[index].name[0] == '\0')
        return false;

    char character_name[MAX_NAME_LENGTH + 1];
    std::snprintf(character_name, sizeof(character_name), "%s", player_table[index].name);

    const bool account_native_entry = has_suffix(player_table[index].ch_file, ".character.json");

    // A name the account layer refuses cannot be linked to an account at all (linking validates the
    // same way), so there is nothing to unlink and the legacy path stays correct for it. Two-letter
    // legacy names ARE linkable (no length minimum for existing characters); names starting with
    // '#' are not.
    if (!account::is_valid_character_name(character_name)) {
        if (account_native_entry) {
            sprintf(buf, "delete_player_character_by_index: refusing to delete %s: stored in account storage under a name the account layer rejects",
                character_name);
            log(buf);
            return false;
        }

        Crash_delete_file(character_name);
        delete_exploits_file(character_name);
        move_char_deleted(index);
        return true;
    }

    std::string owner_account_name;
    std::string account_error;
    if (!account::find_linked_character_owner_account(".", character_name, &owner_account_name, &account_error)) {
        sprintf(buf, "delete_player_character_by_index: refusing to delete %s: %s", character_name,
            account_error.empty() ? "linked ownership could not be resolved" : account_error.c_str());
        log(buf);
        return false;
    }

    if (owner_account_name.empty()) {
        if (account_native_entry) {
            sprintf(buf, "delete_player_character_by_index: refusing to delete %s: stored in account storage but no account claims it",
                character_name);
            log(buf);
            return false;
        }

        // Legacy, unlinked character: unchanged behaviour.
        Crash_delete_file(character_name);
        delete_exploits_file(character_name);
        move_char_deleted(index);
        return true;
    }

    if (!archive_character_file_copy(player_table[index].ch_file, character_name)) {
        sprintf(buf, "delete_player_character_by_index: could not archive %s to players/ZZZ; not deleting",
            character_name);
        log(buf);
        return false;
    }

    std::string delete_error;
    if (!account::admin_delete_linked_character(
            ".", owner_account_name, character_name, time(0), nullptr, &delete_error)) {
        char archive_path[128];
        std::snprintf(archive_path, sizeof(archive_path), "players/ZZZ/%s", character_name);
        remove(archive_path);
        sprintf(buf, "delete_player_character_by_index: could not unlink %s from account %s: %s",
            character_name, owner_account_name.c_str(), delete_error.c_str());
        log(buf);
        return false;
    }

    player_table[index].flags |= PLR_DELETED;
    player_table[index].ch_file[0] = '\0';
    player_table[index].name[0] = '\0';
    player_table[index].idnum = 0;
    return true;
}

/* Frees the player index and the name create_entry gave each entry, leaving it empty. */
static void release_player_table()
{
    if (player_table) {
        for (int index = 0; index <= top_of_p_table; ++index) {
            RELEASE(player_table[index].name);
        }
        RELEASE(player_table);
    }
    top_of_p_table = -1;
}

void build_player_index(void)
{
    int nr, tt;

    /* The walks below index every player file from scratch, so the current index is freed. */
    release_player_table();
    top_of_p_file = -1;
    top_idnum = 1;

    build_directory("players/A-E/");
    build_directory("players/F-J/");
    build_directory("players/K-O/");
    build_directory("players/P-T/");
    build_directory("players/U-Z/");
    build_account_native_player_index();

    top_of_p_file = top_of_p_table;

    tt = time(0);

    for (nr = 0; nr <= top_of_p_table; nr++) {
        if (player_table[nr].level < 20 && (!IS_SET(player_table[nr].flags, PLR_DELETED)) && (!IS_SET(player_table[nr].flags, PLR_RETIRED)) && ((tt - player_table[nr].log_time) > SECS_PER_REAL_DAY * player_table[nr].level * 7) && (number(0, 100) < 51)) {
            char auto_deleted_name[MAX_NAME_LENGTH + 1];
            std::snprintf(auto_deleted_name, sizeof(auto_deleted_name), "%s", player_table[nr].name);
            if (delete_player_character_by_index(nr)) {
                sprintf(buf, "Mud auto-deleted char %s.", auto_deleted_name);
                log(buf);
            }
        }
        if (strlen(player_table[nr].name) > 12)
            vmudlog(BRF, "%s, len=%d", player_table[nr].name,
                strlen(player_table[nr].name));
    }
}

/* function to count how many hash-mark delimited records exist in a file */
int count_hash_records(FILE* fl)
{
    char buf[120];
    int count = 0;

    int tmp;

    while (fgets(buf, 120, fl)) {

        for (tmp = 0; (buf[tmp] != 0) && (buf[tmp] <= ' '); tmp++)
            ;
        if (buf[tmp] == '#')

            count++;
    }
    return (count - 1);
}

void index_boot(int mode)
{
    const char *index_filename, *prefix = NULL;
    FILE *index, *db_file;
    int rec_count = 0;

    switch (mode) {
    case DB_BOOT_WLD:
        prefix = WLD_PREFIX;
        break;
    case DB_BOOT_MOB:
        prefix = MOB_PREFIX;
        break;
    case DB_BOOT_OBJ:
        prefix = OBJ_PREFIX;
        break;
    case DB_BOOT_ZON:
        prefix = ZON_PREFIX;
        break;
    case DB_BOOT_SHP:
        prefix = SHP_PREFIX;
        break;
    case DB_BOOT_MDL:
        prefix = MDL_PREFIX;
        break;
    case DB_BOOT_SCR:
        prefix = SCR_PREFIX;
        break;
    default:
        log("SYSERR: Unknown subcommand to index_boot!");
        exit(1);
        break;
    }

    if (mini_mud)
        index_filename = MINDEX_FILE;
    else {
        if (new_mud)
            index_filename = NEWINDEX_FILE;
        else
            index_filename = INDEX_FILE;
    }

    sprintf(buf2, "%s/%s", prefix, index_filename);

    if (!(index = fopen(buf2, "r"))) {
        sprintf(buf1, "Error opening index file '%s'", buf2);
        perror(buf1);
        exit(1);
    }
    /* first, count the number of records in the file so we can malloc */
    if (mode != DB_BOOT_SHP) {
        fscanf(index, "%s\n", buf1);
        while (*buf1 != '$') {
            sprintf(buf2, "%s/%s", prefix, buf1);
            if (!(db_file = fopen(buf2, "r"))) {
                perror(buf2);
                exit(1);
            } else {
                if (mode == DB_BOOT_ZON)
                    rec_count++;
                else
                    rec_count += count_hash_records(db_file);
            }
            fclose(db_file);
            fscanf(index, "%s\n", buf1);
        }
        if (!rec_count) {
            log("SYSERR: boot error - 0 records counted");
            exit(1);
        }

        rec_count++;

        switch (mode) {
        case DB_BOOT_WLD:
            //	 CREATE(world, struct room_data, rec_count);
            world.create_bulk(rec_count);
            break;
        case DB_BOOT_MOB:
            CREATE(mob_proto, struct char_data, rec_count);
            CREATE(mob_index, struct index_data, rec_count);
            break;
        case DB_BOOT_OBJ:
            obj_proto = new obj_data[rec_count]();
            CREATE(obj_index, struct index_data, rec_count);
            break;
        case DB_BOOT_ZON:
            CREATE(zone_table, struct zone_data, rec_count + 1);
            break;
        case DB_BOOT_MDL:
            CREATE(mobile_program, char*, rec_count + 1);
            CREATE(mobile_program_zone, int, rec_count + 1);
            num_of_programs = 0;
            break;
        case DB_BOOT_SCR:
            CREATE(script_table, struct script_head, rec_count);
            break;
        }
    }
    rewind(index);
    fscanf(index, "%s\n", buf1);
    while (*buf1 != '$') {
        sprintf(buf2, "%s/%s", prefix, buf1);
        if (!(db_file = fopen(buf2, "r"))) {
            perror(buf2);
            exit(1);
        }
        sprintf(buf, "opened file %s.", buf2);
        log(buf);
        switch (mode) {
        case DB_BOOT_WLD:
            load_rooms(db_file);
            break;
        case DB_BOOT_OBJ:
            load_objects(db_file);
            break;
        case DB_BOOT_MOB:
            load_mobiles(db_file);
            break;
        case DB_BOOT_ZON:
            load_zones(db_file);
            break;
        case DB_BOOT_SHP:
            boot_the_shops(db_file, buf2);
            break;
        case DB_BOOT_MDL:
            load_mudlle(db_file);
            break;
        case DB_BOOT_SCR:
            load_scripts(db_file);
            break;
        }

        fclose(db_file);
        log("closed it.");
        fscanf(index, "%s", buf1);
    }
}

/* load the rooms */
void load_rooms(FILE* fl)
{
    static int room_nr = 0, zone = 0, virt_nr, flag, tmp, tmp2, tmp3, tmp4;
    int aff_set;
    char *temp, *temp2, chk[50];
    struct extra_descr_data* new_descr;
    struct affected_type* base_af;
    universal_list* tmplist;

    do {
        fscanf(fl, "#%d", &virt_nr);
        //      printf("reading room %d: %d\n",room_nr,virt_nr);
        sprintf(buf2, "room #%d", virt_nr);
        temp = fread_string(fl, buf2);
        for (temp2 = temp; *temp2 && *temp2 < ' '; temp2++)
            ;
        //	printf("room %d:%s.flag=%d.\n",virt_nr, temp,(*temp2 != '$'));

        if ((flag = (*temp2 != '$'))) { /* a new record to be read */
            world[room_nr].number = virt_nr;
            world[room_nr].name = temp2;
            world[room_nr].description = fread_string(fl, buf2);
            fgets(buf, 255, fl);
            tmp = tmp2 = tmp3 = tmp4 = 0;
            if (top_of_zone_table >= 0) {
                //	    fscanf(fl, " %*d ");
                sscanf(buf, "%d %d %d %d", &tmp, &tmp2, &tmp3, &tmp4);

                /* OBS: Assumes ordering of input rooms */

                if (world[room_nr].number <= (zone ? zone_table[zone - 1].top : -1)) {
                    fprintf(stderr, "Room nr %d is below zone top %d.\n", virt_nr,
                        (zone ? zone_table[zone - 1].number : -1));
                    exit(0);
                }
                while (world[room_nr].number > zone_table[zone].top)
                    if (++zone > top_of_zone_table) {
                        fprintf(stderr, "Room %d is outside of any zone.\n", virt_nr);
                        exit(0);
                    }
                world[room_nr].zone = zone;
            } else
                sscanf(buf, "%d %d %d", &tmp2, &tmp3, &tmp4);

            //	 fscanf(fl, " %d ", &tmp);
            world[room_nr].room_flags = tmp2;
            //	 fscanf(fl, " %d ", &tmp);
            world[room_nr].sector_type = checked_sector_type(tmp3, virt_nr);
            world[room_nr].level = tmp4;

            world[room_nr].funct = 0;
            world[room_nr].contents = 0;
            world[room_nr].people = 0;
            world[room_nr].light = 0; /* Zero light sources */

            if (world[room_nr].room_flags) {
                CREATE1(base_af, affected_type);
                base_af->type = ROOMAFF_SPELL;
                base_af->duration = -1;
                base_af->modifier = 0;
                base_af->location = SPELL_NONE;
                base_af->bitvector = world[room_nr].room_flags | PERMAFFECT;

                world[room_nr].affected = base_af;
                base_af = 0;
            }
            for (tmp = 0; tmp <= 5; tmp++)
                world[room_nr].dir_option[tmp] = 0;

            world[room_nr].ex_description = 0;
            aff_set = 0;

            for (;;) {
                fscanf(fl, " %s \n", chk);

                if (*chk == 'D') /* direction field */
                    setup_dir(fl, room_nr, atoi(chk + 1));
                else if (*chk == 'E') /* extra description field */ {
                    CREATE(new_descr, struct extra_descr_data, 1);
                    new_descr->keyword = fread_string(fl, buf2);
                    new_descr->description = fread_string(fl, buf2);
                    new_descr->next = world[room_nr].ex_description;
                    world[room_nr].ex_description = new_descr;

                } else if (*chk == 'F') /* extra description field */ {

                    fgets(buf, 255, fl);
                    sscanf(buf, "%d %d %d %d", &tmp, &tmp2, &tmp3, &tmp4);

                    CREATE1(base_af, affected_type);

                    if (!aff_set) { /* putting the room to the affection list */
                        tmplist = pool_to_list(&affected_list, &affected_list_pool);
                        tmplist->ptr.room = &world[room_nr];
                        tmplist->number = world[room_nr].number;
                        tmplist->type = TARGET_ROOM;
                        aff_set = 1;
                    }

                    base_af->type = tmp; // ROOMAFF_SPELL;
                    base_af->location = tmp2; // SPELL_NONE;
                    base_af->duration = -1;
                    base_af->modifier = tmp3; // spell level
                    base_af->bitvector = tmp4 | PERMAFFECT; // what flags to set

                    base_af->next = world[room_nr].affected;
                    world[room_nr].affected = base_af;

                    base_af = 0;

                } else if (*chk == 'S') /* end of current room */
                    break;
            }

            room_nr++;
        }
    } while (flag);
    RELEASE(temp); /* cleanup the area containing the terminal $  */

    top_of_world = room_nr - 1;
    top_of_world++; // this is for the dummy EXTENSION_ROOM_HEAD room
                    // printf("top_of_world=%d\n",top_of_world);
}

/* read direction data */
void setup_dir(FILE* fl, int room, int dir)
{
    int tmp;

    sprintf(buf2, "Room #%d, direction D%d", world[room].number, dir);

    CREATE(world[room].dir_option[dir], struct room_direction_data, 1);

    world[room].dir_option[dir]->general_description = fread_string(fl, buf2);
    world[room].dir_option[dir]->keyword = fread_string(fl, buf2);

    fscanf(fl, " %d ", &tmp);
    world[room].dir_option[dir]->exit_info = tmp;

    fscanf(fl, " %d ", &tmp);
    world[room].dir_option[dir]->key = tmp;

    fscanf(fl, " %d ", &tmp);
    world[room].dir_option[dir]->to_room = tmp;

    fscanf(fl, " %d ", &tmp);
    world[room].dir_option[dir]->exit_width = tmp;
    /*UPDATE*/
}

void check_start_rooms(void)
{
    extern int mortal_start_room[];
    extern int mortal_idle_room[];
    extern int retirement_home_room;
    extern int immort_start_room;
    extern int frozen_start_room;
    int tmp;

    for (tmp = 0; tmp < MAX_RACES; tmp++)
        if ((r_mortal_start_room[tmp] = real_room(mortal_start_room[tmp])) < 0)
            r_mortal_start_room[tmp] = 0;
    for (tmp = 0; tmp < MAX_RACES; tmp++)
        if ((r_mortal_idle_room[tmp] = real_room(mortal_idle_room[tmp])) < 0)
            r_mortal_idle_room[tmp] = 0;

    if ((r_retirement_home_room = real_room(retirement_home_room)) < 0) {
        log("SYSERR:  Warning: retirement room does not exist.  Change in "
            "config.cc.");
        r_retirement_home_room = r_mortal_start_room[0];
    }
    if ((r_immort_start_room = real_room(immort_start_room)) < 0) {
        if (!mini_mud && !new_mud)
            log("SYSERR:  Warning: Immort start room does not exist.  Change in "
                "config.c.");
        r_immort_start_room = r_mortal_start_room[0];
    }

    if ((r_frozen_start_room = real_room(frozen_start_room)) < 0) {
        if (!mini_mud && !new_mud)
            log("SYSERR:  Warning: Frozen start room does not exist.  Change in "
                "config.c.");
        r_frozen_start_room = r_mortal_start_room[0];
    }
}

void renum_world(void)
{
    register int room, door;

    for (room = 0; room <= top_of_world; room++)
        for (door = 0; door <= 5; door++)
            if (world[room].dir_option[door])
                if (world[room].dir_option[door]->to_room != NOWHERE)
                    world[room].dir_option[door]->to_room = real_room(world[room].dir_option[door]->to_room);
}

void symbol_to_map(int x, int y, int symb)
{
    if (x > WORLD_SIZE_X / 2)
        x = WORLD_SIZE_X / 2;
    /* A zone's coordinates come from its file and the zone editor, unchecked. */
    if (x < 0 || y < 0 || y >= WORLD_SIZE_Y) {
        vmudlog(NRM, "SYSERR: symbol_to_map: (%d, %d) is off the world map; '%c' not drawn.", x, y,
            symb);
        return;
    }
    world_map[(y + 1) * (WORLD_SIZE_X + 4) + x * 2 + 1] = symb;
}

void draw_map()
{
    int tmp;

    memset(world_map, ' ', WORLD_AREA);
    world_map[WORLD_AREA] = 0;

    for (tmp = 1; tmp < WORLD_SIZE_X + 1; tmp++) {
        world_map[tmp] = '-';
        world_map[WORLD_AREA - tmp - 3] = '-';
    }
    for (tmp = 0; tmp < WORLD_SIZE_Y + 2; tmp++) {
        world_map[tmp * (WORLD_SIZE_X + 4)] = '|';
        world_map[tmp * (WORLD_SIZE_X + 4) + WORLD_SIZE_X + 1] = '|';
        world_map[tmp * (WORLD_SIZE_X + 4) + WORLD_SIZE_X + 2] = '\n';
        world_map[tmp * (WORLD_SIZE_X + 4) + WORLD_SIZE_X + 3] = '\r';
    }
    world_map[0] = '+';
    world_map[WORLD_AREA - 3] = '+';
    world_map[WORLD_SIZE_X + 1] = '+';
    world_map[WORLD_AREA - WORLD_SIZE_X - 4] = '+';

    for (tmp = 0; tmp <= top_of_zone_table; tmp++)
        symbol_to_map(zone_table[tmp].x, zone_table[tmp].y, zone_table[tmp].symbol);
    //    printf("map is:\n%s\n",world_map);

    // Anduin...
    for (tmp = 2; tmp < 19; tmp++)
        symbol_to_map(8, tmp, '~');
    symbol_to_map(7, 17, '~');
    symbol_to_map(6, 17, '~');
    symbol_to_map(6, 16, '~');
    symbol_to_map(5, 16, '~');
    symbol_to_map(4, 16, '~');
    symbol_to_map(4, 15, '~');
    symbol_to_map(7, 19, '~');
    symbol_to_map(7, 20, '~');
    symbol_to_map(6, 21, '~');
    symbol_to_map(5, 22, '~');
    symbol_to_map(5, 23, '~');
    symbol_to_map(5, 24, '~');
    symbol_to_map(6, 25, '~');
}

//************begin Ingolemo small map addition************
void reset_small_map()
{
    for (int tmp1 = 1; tmp1 <= 2 * SMALL_WORLD_RADIUS + 1; tmp1++) {
        for (int tmp2 = 1; tmp2 <= (2 * SMALL_WORLD_RADIUS + 1) * 2 + 1; tmp2++) {
            small_map[tmp1][tmp2] = ' ';
        }
    }
}

void initialiaze_small_map()
{
    reset_small_map();
    small_map[0][0] = '+';
    small_map[0][4 * SMALL_WORLD_RADIUS + 4] = '+';
    small_map[2 * (SMALL_WORLD_RADIUS + 1)][0] = '+';
    small_map[2 * (SMALL_WORLD_RADIUS + 1)][4 * SMALL_WORLD_RADIUS + 4] = '+';
    for (int tmp = 1; tmp <= 4 * SMALL_WORLD_RADIUS + 3; tmp++) {
        small_map[0][tmp] = '-';
    }
    for (int tmp = 1; tmp <= 4 * SMALL_WORLD_RADIUS + 3; tmp++) {
        small_map[2 * SMALL_WORLD_RADIUS + 2][tmp] = '-';
    }
    for (int tmp = 1; tmp <= 2 * SMALL_WORLD_RADIUS + 1; tmp++) {
        small_map[tmp][0] = '|';
    }
    for (int tmp = 1; tmp <= 2 * SMALL_WORLD_RADIUS + 1; tmp++) {
        small_map[tmp][4 * SMALL_WORLD_RADIUS + 4] = '|';
    }
    for (int tmp = 0; tmp <= 2 * SMALL_WORLD_RADIUS + 1; tmp++) {
        small_map[tmp][4 * SMALL_WORLD_RADIUS + 5] = '\n';
    }
    for (int tmp = 0; tmp <= 2 * SMALL_WORLD_RADIUS + 1; tmp++) {
        small_map[tmp][4 * SMALL_WORLD_RADIUS + 6] = '\r';
    }
}
//************end Ingolemo small map addition************

void load_scripts(FILE* fl)
{
    static int script_no = 0;
    int tmp, tmp1, tmp2, tmp3, tmp4, tmp5, tmp6, tmp7, tmp8;
    char* check;
    script_data* newscript;
    script_data* lastcmd;

    for (;;) {
        fscanf(fl, "#%d\n", &tmp);
        //	sprintf(buf2, "beginning of script #%d", tmp);
        if (tmp == 99999)
            break;

        script_table[script_no].number = tmp;
        check = fread_string(fl, buf2);

        if (*check == '$')
            break; // end of file

        newscript = 0;
        lastcmd = 0;
        script_table[script_no].name = check;
        script_table[script_no].description = fread_string(fl, buf2);
        script_table[script_no].script = 0;

        for (;;) {
            fscanf(fl, "%d %d %d %d %d %d %d %d\n", &tmp1, &tmp2, &tmp3, &tmp4, &tmp5,
                &tmp6, &tmp7, &tmp8);

            if (tmp1 == 999)
                break;

            CREATE1(newscript, script_data);
            newscript->room = 0;
            newscript->next = 0;
            newscript->text = 0;

            if (lastcmd) {
                newscript->prev = lastcmd;
                lastcmd->next = newscript;
            } else {
                newscript->prev = 0;
                script_table[script_no].script = newscript;
            }
            lastcmd = newscript;

            newscript->command_type = tmp1;
            newscript->number = tmp2;
            newscript->param[0] = tmp3;
            newscript->param[1] = tmp4;
            newscript->param[2] = tmp5;
            newscript->param[3] = tmp6;
            newscript->param[4] = tmp7;
            newscript->param[5] = tmp8;
            newscript->text = fread_string(fl, buf2);
        }

        script_no++;
    } // for (; ;)
    top_of_script_table = script_no - 1;
}

/*************************************************************************
 *  procedures for resetting, both play-time and boot-time	 	 *
 *********************************************************************** */

int vnum_mobile(const char* searchname, const struct char_data* ch)
{
    int nr, found = 0;

    for (nr = 0; nr <= top_of_mobt; nr++) {
        if (isname(searchname, mob_proto[nr].player.name)) {
            sprintf(buf, "%3d. [%5d] %-60.60s\n\r", ++found, mob_index[nr].virt,
                mob_proto[nr].player.short_descr);
            send_to_char(buf, ch);
        }
    }

    return (found);
}

int vnum_object(const char* searchname, const struct char_data* ch)
{
    int nr, found = 0;

    for (nr = 0; nr <= top_of_objt; nr++) {
        if (isname(searchname, obj_proto[nr].name)) {
            sprintf(buf, "%3d. [%5d] %-60.60s\n\r", ++found, obj_index[nr].virt,
                obj_proto[nr].short_description);
            send_to_char(buf, ch);
        }
    }
    return (found);
}

/* create a new mobile from a prototype */
struct char_data* read_mobile(int nr, int type)
{
    extern int average_mob_life;
    int i, age, was_fixed;
    byte tmp;
    struct char_data* mob;
    void* tmpptr;
    affected_type tmp_aff{};

    if (type == VIRT) {
        if ((i = real_mobile(nr)) < 0) {
            sprintf(buf, "Mobile (V) %d does not exist in database.", nr);
            return (0);
        }
    } else {
        // A caller that passes real_mobile's -1 for a missing prototype is refused here.
        if (nr < 0 || nr > top_of_mobt) {
            vmudlog(BRF, "SYSERR: read_mobile: real number %d is outside the mob table (0 to %d).",
                nr, top_of_mobt);
            return nullptr;
        }
        i = nr;
    }

    CREATE(mob, struct char_data, 1);

    *mob = mob_proto[i];
    // The copy starts without a damage meter of its own rather than sharing the prototype's.
    mob->damage_details = nullptr;
    // Script state belongs to one character; freeing this mob releases its own.
    mob->specials.script_info = nullptr;

    mob->in_room = NOWHERE;

    mob->abilities.hit = number(mob->tmpabilities.hit, mob->abilities.hit);

    mob->tmpabilities = mob->abilities;
    mob->constabilities = mob->abilities;

    was_fixed = 0;

    if (GET_STR(mob) <= 0) {
        SET_STR(mob, 17);
        SET_STR_BASE(mob, 17);
        was_fixed = 1;
    }
    if (GET_INT(mob) <= 0) {
        GET_INT(mob) = 17;
        GET_INT_BASE(mob) = 17;
        was_fixed = 1;
    }
    if (GET_WILL(mob) <= 0) {
        GET_WILL(mob) = 17;
        GET_WILL_BASE(mob) = 17;
        was_fixed = 1;
    }
    if (GET_DEX(mob) <= 0) {
        GET_DEX(mob) = 17;
        GET_DEX_BASE(mob) = 17;
        was_fixed = 1;
    }
    if (GET_CON(mob) <= 0) {
        GET_CON(mob) = 17;
        GET_CON_BASE(mob) = 17;
        was_fixed = 1;
    }
    if (GET_LEA(mob) <= 0) {
        GET_LEA(mob) = 17;
        GET_LEA_BASE(mob) = 17;
        was_fixed = 1;
    }
    if (was_fixed) {
        sprintf(buf, "Mobile %d had its stats fixed.", mob_index[i].virt);
        mudlog(buf, CMP, LEVEL_GRGOD, TRUE);
    }

    mob->specials2.rawPerception = mob->specials2.perception = get_naked_perception(mob);
    // if((mob->specials2.perception == -1) || IS_SHADOW(mob))
    //  mob->specials2.perception = get_naked_perception(mob);

    GET_WILLPOWER(mob) = get_naked_willpower(mob);

    const WorldClock::time_point spawn_time = WorldClock::now();
    if (boot_mode) {
        age = number(0, average_mob_life * 2);
        mob->player.time.birth = time(0) - age * SECS_PER_MUD_HOUR;
        mob->player.time.played = 0;
        mob->player.time.logon = time(0) - age * SECS_PER_MUD_HOUR;
        utils::set_mob_age_in_ticks(*mob, age, spawn_time);
    } else {
        mob->player.time.birth = time(0);
        mob->player.time.played = 0;
        mob->player.time.logon = time(0);
        utils::set_mob_age_in_ticks(*mob, 0, spawn_time);
    }
    if ((mob->specials.store_prog_number != 0) && (!IS_SET(mob->specials2.act, MOB_SPEC))) {
        //     mob->specials.poofIn=(char *)calloc(SPECIAL_STACKLEN,sizeof(long));
        //     mob->specials.poofOut=(char*)calloc(1,sizeof(struct special_list));
        CREATE(tmpptr, long, SPECIAL_STACKLEN);
        mob->specials.poofIn = (char*)tmpptr;
        CREATE1(tmpptr, special_list);
        mob->specials.poofOut = (char*)tmpptr;

        tmp = mob->specials.store_prog_number;
        mob->specials.store_prog_number = 0;
        CREATE(mob->specials.union1.prog_number, int, SPECIAL_CALLLIST);
        CREATE(mob->specials.union2.prog_point, int, SPECIAL_CALLLIST);
        mob->specials.union1.prog_number[0] = tmp;
        mob->specials.union2.prog_point[0] = 0;
        mob->specials.tactics = 0;

        for (tmp = 0; tmp < SPECIAL_STACKLEN; tmp++) {
            SPECIAL_LIST_AREA(mob)->field[tmp].ptr.ch = 0;
            SPECIAL_LIST_AREA(mob)->next[tmp] = -1;
            SPECIAL_LIST_AREA(mob)->field[tmp].type = SPECIAL_VOID;
        }
        //     SPECIAL_LIST_HEAD(mob) = -1;
        SPECIAL_LIST_HEAD(mob) = 0;
        SPECIAL_LIST_AREA(mob)->field[0].type = SPECIAL_MARK;
        SPECIAL_LIST_AREA(mob)->next[0] = -1;
        mob->specials.invis_level = 0;
        CALL_MASK(mob) = 255;
    } else {
        mob->specials.poofIn = 0;
        mob->specials.poofOut = 0;
    }
    mob->specials.recite_lines = NULL;
    /* insert in list */
    mob->next = character_list;
    character_list = mob;

    mob_index[i].number++;
    //- this appeared to fix new mage, but broke prac and rent sometimes
    // mob_index[i].func = 0;

    register_npc_char(mob);

    if (MOB_FLAGGED(mob, MOB_FAST)) {
        tmp_aff.type = SPELL_ACTIVITY;
        tmp_aff.duration = -1;
        tmp_aff.modifier = 1;
        tmp_aff.location = APPLY_SPEED;
        tmp_aff.bitvector = 0;
        affect_to_char(mob, &tmp_aff);
    }

    return mob;
}

void load_mobiles(FILE* mob_f)
{
    static int i = 0;
    int nr, j;
    int tmp, tmp2, tmp3, tmp4, tmp5, tmp6;
    char chk[10], *tmpptr;
    char letter;

    if (!fscanf(mob_f, "%s\n", chk)) {
        perror("load_mobiles");
        exit(1);
    }

    for (;;) {
        if (*chk == '#') {
            sscanf(chk, "#%d\n", &nr);
            if (nr >= 99999)
                break;

            mob_index[i].virt = nr;
            mob_index[i].number = 0;
            mob_index[i].func = 0;

            clear_char(mob_proto + i, MOB_ISNPC);

            sprintf(buf2, "mob vnum %d", nr);

            /***** String data *** */
            mob_proto[i].player.name = fread_string(mob_f, buf2);
            tmpptr = mob_proto[i].player.short_descr = fread_string(mob_f, buf2);

            if (tmpptr && *tmpptr)
                if (!str_cmp(fname(tmpptr), "a") || !str_cmp(fname(tmpptr), "an") || !str_cmp(fname(tmpptr), "the"))
                    *tmpptr = ascii::to_lower(*tmpptr);

            mob_proto[i].player.long_descr = fread_string(mob_f, buf2);
            mob_proto[i].player.description = fread_string(mob_f, buf2);

            CREATE(mob_proto[i].player.title, char, 1);

            fscanf(mob_f, "%d ", &tmp);
            MOB_FLAGS(mob_proto + i) = tmp;
            SET_BIT(MOB_FLAGS(mob_proto + i), MOB_ISNPC);

            fscanf(mob_f, " %d %d %c \n", &tmp, &tmp2, &letter);
            mob_proto[i].specials.affected_by = tmp;
            GET_ALIGNMENT(mob_proto + i) = tmp2;
            GET_LOADLINE(mob_proto + i) = 0;

            /* New monsters */
            if (letter == 'N') {
                mob_proto[i].player.death_cry = fread_string(mob_f, buf2);
                mob_proto[i].player.death_cry2 = fread_string(mob_f, buf2);
            } else {
                mob_proto[i].player.death_cry = 0;
                mob_proto[i].player.death_cry2 = 0;
            }

            if ((letter == 'M') || (letter == 'N')) {
                fscanf(mob_f, " %d %d %d %d", &tmp, &tmp2, &tmp3, &tmp4);
                GET_LEVEL(mob_proto + i) = tmp;
                SET_OB(mob_proto + i) = tmp2;
                SET_DODGE(mob_proto + i) = tmp4;
                SET_PARRY(mob_proto + i) = tmp3;

                fscanf(mob_f, " %d %d", &tmp, &tmp2);
                mob_proto[i].tmpabilities.hit = tmp;
                mob_proto[i].abilities.hit = tmp2;

                fscanf(mob_f, " %d %d \n", &tmp, &tmp2);
                mob_proto[i].points.damage = tmp;
                mob_proto[i].points.ENE_regen = tmp2;
                mob_proto[i].specials.ENERGY = 1200;

                fscanf(mob_f, " %d %d %d \n", &tmp, &tmp2, &tmp3);
                GET_GOLD(mob_proto + i) = tmp;
                GET_EXP(mob_proto + i) = tmp2;
                /* Here we load owner integer */

                fscanf(mob_f, " %d %d %d %d %d \n", &tmp, &tmp2, &tmp3, &tmp4, &tmp5);
                mob_proto[i].specials.position = tmp;
                mob_proto[i].specials.default_pos = tmp2;
                mob_proto[i].player.sex = tmp3;
                mob_proto[i].player.race = tmp4;
                mob_proto[i].specials2.pref = tmp5;
                if (tmp4 < 0 || tmp4 > 20) {
                    sprintf(buf, "MOB ERROR: mobile #%d: race %d out of range 0-20", nr, tmp4);
                    mudlog(buf, NRM, LEVEL_IMMORT, TRUE);
                }

                mob_proto[i].player.prof = 0;

                fscanf(mob_f, " %d %d %d %d %d %d \n", &tmp, &tmp2, &tmp3, &tmp4, &tmp5,
                    &tmp6);
                mob_proto[i].player.weight = tmp;
                mob_proto[i].player.height = tmp2;
                mob_proto[i].specials.store_prog_number = tmp3;
                mob_proto[i].specials.butcher_item = tmp4;
                if (!IS_SET((mob_proto + i)->specials2.act, MOB_SPEC))
                    mob_proto[i].specials.store_prog_number = real_program(tmp3);
                if (letter == 'N')
                    mob_proto[i].player.corpse_num = tmp5;
                else
                    mob_proto[i].player.corpse_num = 0;
                mob_proto[i].specials2.rp_flag = tmp6;

                fscanf(mob_f, " %d %d %d %d \n", &tmp, &tmp2, &tmp3, &tmp4);
                mob_proto[i].player.prof = tmp;
                mob_proto[i].abilities.mana = tmp2;
                mob_proto[i].abilities.move = tmp3;
                mob_proto[i].player.bodytype = tmp4;

                fscanf(mob_f, " %d", &tmp);
                mob_proto[i].specials2.saving_throw = tmp;

                fscanf(mob_f, " %d %d %d %d %d %d \n", &tmp, &tmp2, &tmp3, &tmp4, &tmp5,
                    &tmp6);
                mob_proto[i].abilities.str = tmp;
                mob_proto[i].abilities.intel = tmp2;
                mob_proto[i].abilities.wil = tmp3;
                mob_proto[i].abilities.dex = tmp4;
                mob_proto[i].abilities.con = tmp5;
                mob_proto[i].abilities.lea = tmp6;

                mob_proto[i].constabilities = mob_proto[i].abilities;

                int tmp7 = 0;
                fscanf(mob_f, " %d %d %d %d %d %d %d", &tmp, &tmp2, &tmp3, &tmp4, &tmp5,
                    &tmp6, &tmp7);
                if ((tmp > language_number) || (tmp <= 0)) {
                    mob_proto[i].player.language = 0;
                } else {
                    mob_proto[i].player.language = language_skills[tmp - 1];
                }

                mob_proto[i].specials2.perception = tmp2;
                mob_proto[i].specials.resistance = tmp3;
                mob_proto[i].specials.vulnerability = tmp4;
                mob_proto[i].specials.script_number = tmp5;
                mob_proto[i].points.spirit = tmp6;
                mob_proto[i].specials2.will_teach = tmp7;

                fscanf(mob_f, " \n");
                mob_proto[i].specials.mob_options = read_mob_options(mob_f, buf2);

                for (j = 0; j < 3; j++) /* Spare */
                {
                    GET_COND(mob_proto + i, j) = -1;
                }
            } /* End new monsters */

            for (j = 0; j < MAX_WEAR; j++) /* Initialisering Ok */
            {
                mob_proto[i].equipment[j] = 0;
            }

            mob_proto[i].nr = i;
            mob_proto[i].desc = 0;

            if (!fscanf(mob_f, "%s\n", chk)) {
                sprintf(buf2, "SYSERR: Format error in mob file near mob #%d", nr);
                log(buf2);
                exit(1);
            }

            i++;
        } else if (*chk == '$') /* EOF */
            break;
        else {
            sprintf(buf2, "SYSERR: Format error in mob file near mob #%d", nr);
            log(buf2);
            exit(1);
        }
    }
    top_of_mobt = i - 1;
}

/* create a new object from a prototype */
struct obj_data* read_object(int nr, int type)
{
    struct obj_data* obj;
    int i;

    if (nr < 0) {
        log("SYSERR: trying to create obj with negative num!");
        return 0;
    }

    if (type == VIRT) {
        if ((i = real_object(nr)) < 0) {
            sprintf(buf, "Object (V) %d does not exist in database.", nr);
            return 0;
        }
    } else
        i = nr;

    obj = new obj_data(obj_proto[i]); /* sharing the prototype's text */
    // Script state belongs to one object; freeing this one releases its own.
    obj->obj_flags.script_info = nullptr;

    /* storing closed/locked state for containers */
    if (GET_ITEM_TYPE(obj) == ITEM_CONTAINER)
        obj->obj_flags.value[4] = obj->obj_flags.value[1];

    /* add obj to the object list */
    obj->next = object_list;
    obj->obj_flags.timer = -1;
    object_list = obj;

    obj_index[i].number++;

    /*
     * Users can't create objects, only immortals, so we have to assume that
     * this is 0 as it hasn't been touched by a PC.  This should be checked in
     * do_load!
     */
    obj->touched = 0;
    obj->loaded_by = 0;

    return obj;
}

/* read all objects from obj file; generate index and prototypes */
void load_objects(FILE* obj_f)
{
    static int i = 0;
    int tmp, tmp2, tmp3, tmp4, tmp5, j, nr;
    char chk[50], *tmpptr;

    if (!fscanf(obj_f, "%s\n", chk)) {
        perror("load_objects");
        exit(1);
    }

    for (;;) {
        if (*chk == '#') {
            sscanf(chk, "#%d\n", &nr);
            if (nr >= 99999)
                break;

            obj_index[i].virt = nr;
            obj_index[i].number = 0;
            obj_index[i].func = 0;

            clear_object(obj_proto + i);

            sprintf(buf2, "object #%d", nr);

            /* *** string data *** */

            object_text::fields text;
            tmpptr = fread_string(obj_f, buf2);
            if (!tmpptr) {
                fprintf(stderr, "format error at or near %s\n", buf2);
                exit(1);
            }
            text.name = take_allocated_string(tmpptr);

            tmpptr = fread_string(obj_f, buf2);
            if (*tmpptr)
                if (!str_cmp(fname(tmpptr), "a") || !str_cmp(fname(tmpptr), "an") || !str_cmp(fname(tmpptr), "the"))
                    *tmpptr = ascii::to_lower(*tmpptr);
            text.short_description = take_allocated_string(tmpptr);
            tmpptr = fread_string(obj_f, buf2);
            if (tmpptr && *tmpptr)
                *tmpptr = ascii::to_upper(*tmpptr);
            text.description = take_allocated_string(tmpptr);
            text.action_description = take_allocated_string(fread_string(obj_f, buf2));

            /* *** numeric data *** */

            fscanf(obj_f, " %d %d %d", &tmp, &tmp2, &tmp3);
            obj_proto[i].obj_flags.type_flag = tmp;
            obj_proto[i].obj_flags.extra_flags = tmp2;
            obj_proto[i].obj_flags.wear_flags = tmp3;

            fscanf(obj_f, " %d %d %d %d %d", &tmp, &tmp2, &tmp3, &tmp4, &tmp5);
            obj_proto[i].obj_flags.value[0] = tmp;
            obj_proto[i].obj_flags.value[1] = tmp2;
            obj_proto[i].obj_flags.value[2] = tmp3;
            obj_proto[i].obj_flags.value[3] = tmp4;
            obj_proto[i].obj_flags.value[4] = tmp5;

            fscanf(obj_f, " %d %d %d", &tmp, &tmp2, &tmp3);
            obj_proto[i].obj_flags.weight = tmp;
            obj_proto[i].obj_flags.cost = tmp2;
            obj_proto[i].obj_flags.cost_per_day = tmp3;

            /* An older line has four numbers: no version, not whatever tmp5 last held. */
            int level_nums[7];
            read_object_level_line(obj_f, level_nums);
            tmp = level_nums[0];
            tmp2 = level_nums[1];
            tmp3 = level_nums[2];
            tmp4 = level_nums[3];
            tmp5 = level_nums[4];
            obj_proto[i].obj_flags.level = tmp;
            obj_proto[i].obj_flags.rarity = tmp2;
            obj_proto[i].obj_flags.material = tmp3;
            obj_proto[i].obj_flags.script_number = tmp4;
            obj_proto[i].obj_flags.version = tmp5;
            obj_proto[i].obj_flags.skin_base = level_nums[5];
            obj_proto[i].obj_flags.skin_own = level_nums[6];
            /*fscanf(obj_f, " %d %d %d %d %d", &tmp, &tmp2, &tmp3, &tmp4);
            obj_proto[i].obj_flags.poisoned = tmp;
            obj_proto[i].obj_flags.poisondata[0] = tmp2;
            obj_proto[i].obj_flags.poisondata[1] = tmp3;
            obj_proto[i].obj_flags.poisondata[2] = tmp4;*/

            /* *** extra descriptions *** */

            sprintf(buf2, "%s - extra desc. section", buf2);

            while (fscanf(obj_f, " %s \n", chk), *chk == 'E') {
                object_text::extra_description extra;
                extra.keyword = take_allocated_string(fread_string(obj_f, buf2));
                extra.description = take_allocated_string(fread_string(obj_f, buf2));
                text.extra_descriptions.push_back(std::move(extra));
            }
            /* A prototype's list shows its extra descriptions last first; implement_object builds
             * it the same way. */
            std::reverse(text.extra_descriptions.begin(), text.extra_descriptions.end());
            obj_proto[i].set_text(create_object_text(std::move(text)));

            for (j = 0; (j < MAX_OBJ_AFFECT) && (*chk == 'A'); j++) {
                fscanf(obj_f, " %d %d ", &tmp, &tmp2);
                obj_proto[i].affected[j].location = tmp;
                obj_proto[i].affected[j].modifier = tmp2;
                fscanf(obj_f, " %s \n", chk);
            }

            for (; (j < MAX_OBJ_AFFECT); j++) {
                obj_proto[i].affected[j].location = APPLY_NONE;
                obj_proto[i].affected[j].modifier = 0;
            }

            obj_proto[i].in_room = NOWHERE;
            obj_proto[i].next_content = 0;
            obj_proto[i].carried_by = 0;
            obj_proto[i].in_obj = 0;
            obj_proto[i].contains = 0;
            obj_proto[i].item_number = i;
            obj_proto[i].touched = 0;

            i++;
        } else if (*chk == '$') /* EOF */
            break;
        else {
            sprintf(buf2, "Format error in obj file at or near obj #%d", nr);
            log(buf2);
            exit(1);
        }
    }
    top_of_objt = i - 1;
}

/* execute the reset command table of a given zone */
//************************************************************************
int set_exit_state(const struct room_data* room, int dir, int newstate)
{
    const int door_mask = (EX_CLOSED | EX_LOCKED);
    int tmp, tmp2;
    struct char_data* tmpmob;

    if (!room)
        return 0;
    if (!room->dir_option[dir])
        return 0;
    if (room->dir_option[dir]->to_room == NOWHERE)
        return 0;
    tmp = room->dir_option[dir]->exit_info;
    if (!IS_SET(tmp, EX_ISDOOR))
        return 0; // Can't open/close not door.
    switch (newstate) {
    case 0:
        tmp2 = 0;
        break;
    case 1:
        tmp2 = EX_CLOSED;
        break;
    case 2:
        tmp2 = EX_CLOSED | EX_LOCKED;
        break;
    default:
        tmp2 = 0;
        break;
    }
    //	tmp2 = newstate;
    tmp2 = (tmp & ~door_mask) | (tmp2 & door_mask);
    if (IS_SET(tmp, EX_ISBROKEN)) {
        sprintf(buf, "The %s blurs briefly.", room->dir_option[dir]->keyword);
        tmpmob = room->people;
        if (tmpmob) {
            act(buf, FALSE, tmpmob, 0, 0, TO_ROOM);
            act(buf, FALSE, tmpmob, 0, 0, TO_CHAR);
        }
        REMOVE_BIT(tmp2, EX_ISBROKEN);
    }
    if (IS_SET(tmp2, EX_CLOSED) && !IS_SET(tmp, EX_CLOSED)) {
        sprintf(buf, "The %s closes quietly.", room->dir_option[dir]->keyword);
        tmpmob = room->people;
        if (tmpmob) {
            act(buf, FALSE, tmpmob, 0, 0, TO_ROOM);
            act(buf, FALSE, tmpmob, 0, 0, TO_CHAR);
        }
    }
    if (IS_SET(tmp2, EX_LOCKED) && !IS_SET(tmp, EX_LOCKED)) {
        sprintf(buf, "You hear a sound of a lock snapping shut.");
        tmpmob = room->people;
        if (tmpmob) {
            act(buf, FALSE, tmpmob, 0, 0, TO_ROOM);
            act(buf, FALSE, tmpmob, 0, 0, TO_CHAR);
        }
    }
    if (!IS_SET(tmp2, EX_LOCKED) && IS_SET(tmp, EX_LOCKED)) {
        sprintf(buf, "You hear a sound of a key turning..");
        tmpmob = room->people;
        if (tmpmob) {
            act(buf, FALSE, tmpmob, 0, 0, TO_ROOM);
            act(buf, FALSE, tmpmob, 0, 0, TO_CHAR);
        }
    }
    if (!IS_SET(tmp2, EX_CLOSED) && IS_SET(tmp, EX_CLOSED)) {
        sprintf(buf, "%s opens quietly.", room->dir_option[dir]->keyword);
        tmpmob = room->people;
        if (tmpmob) {
            act(buf, FALSE, tmpmob, 0, 0, TO_ROOM);
            act(buf, FALSE, tmpmob, 0, 0, TO_CHAR);
        }
    }
    room->dir_option[dir]->exit_info = tmp2;
    return 1;
}

/*************************************************************************
 *  stuff related to the save/load player system *
 *********************************************************************** */

// New load system (Fingolfin) under construction

#define KEY_INT(the_field, element) \
    if (!strcmp(line, the_field)) { \
        tmp1 = atoi(value);         \
        element = tmp1;             \
        break;                      \
    }

#define KEY_STR(the_field, element, length)                       \
    if (!strcmp(line, the_field)) {                               \
        copy_key_string(element, sizeof(element), value, length); \
        break;                                                    \
    }

#define KEY_LONG_STR(the_field, element, length)                                                            \
    if (!strcmp(line, the_field)) {                                                                         \
        for (tmp1 = 0; position < input_end && *position != '~' && tmp1 < (length - 1); position++, tmp1++) \
            element[tmp1] = *position;                                                                      \
        element[tmp1] = '\0';                                                                               \
        /* A string longer than the field is truncated, not fatal: skip the rest up to the '~'. */          \
        while (position < input_end && *position != '~')                                                    \
            position++;                                                                                     \
        if (position >= input_end) {                                                                        \
            sprintf(buf, "load_player_from_text: malformed long string for %s", name);                      \
            log(buf);                                                                                       \
            return -1;                                                                                      \
        }                                                                                                   \
        position++;                                                                                         \
        while (position < input_end && (*position == '\r' || *position == '\n'))                            \
            position++;                                                                                     \
        break;                                                                                              \
    }

#define KEY_AFF(the_field)                                                    \
    if (!strcmp(line, the_field)) {                                           \
        sscanf(value, "%d %d %d %d %d %d", &tmp1, &tmp2, &tmp3, &tmp4, &tmp5, \
            &tmp6);                                                           \
        if (tmp1 < 0 || tmp1 >= MAX_AFFECT) {                                 \
            log_slot_out_of_range(name, line, tmp1, MAX_AFFECT);              \
            break;                                                            \
        }                                                                     \
        if (tmp2 < 0 || tmp2 >= MAX_SKILLS) {                                 \
            log_affect_type_out_of_range(name, tmp1, tmp2);                   \
            break;                                                            \
        }                                                                     \
        char_element->affected[tmp1].type = tmp2;                             \
        char_element->affected[tmp1].duration = tmp3;                         \
        char_element->affected[tmp1].modifier = tmp4;                         \
        char_element->affected[tmp1].location = tmp5;                         \
        char_element->affected[tmp1].bitvector = tmp6;                        \
        break;                                                                \
    }

#define KEY_STATS(the_field, e1, e2, e3, e4, e5, e6)                          \
    if (!strcmp(line, the_field)) {                                           \
        sscanf(value, "%d %d %d %d %d %d", &tmp1, &tmp2, &tmp3, &tmp4, &tmp5, \
            &tmp6);                                                           \
        e1 = tmp1;                                                            \
        e2 = tmp2;                                                            \
        e3 = tmp3;                                                            \
        e4 = tmp4;                                                            \
        e5 = tmp5;                                                            \
        e6 = tmp6;                                                            \
        break;                                                                \
    }

#define KEY_AB(the_field, e1, e2, e3, e4)                         \
    if (!strcmp(line, the_field)) {                               \
        sscanf(value, "%d %d %d %d", &tmp1, &tmp2, &tmp3, &tmp4); \
        e1 = tmp1;                                                \
        e2 = tmp2;                                                \
        e3 = tmp3;                                                \
        e4 = tmp4;                                                \
        break;                                                    \
    }

#define KEY_ARRAY(the_field, element)                                                \
    if (!strcmp(line, the_field)) {                                                  \
        const int slot_count = static_cast<int>(sizeof(element) / sizeof(element[0])); \
        sscanf(value, "%d %d", &tmp1, &tmp2);                                        \
        if (tmp1 < 0 || tmp1 >= slot_count) {                                        \
            log_slot_out_of_range(name, line, tmp1, slot_count);                     \
            break;                                                                   \
        }                                                                            \
        element[tmp1] = tmp2;                                                        \
        break;                                                                       \
    }

namespace {

int normalize_tactics_value(int value)
{
    return (value >= TACTICS_DEFENSIVE && value <= TACTICS_BERSERK) ? value : TACTICS_NORMAL;
}

int normalize_shooting_value(int value)
{
    return (value >= SHOOTING_SLOW && value <= SHOOTING_FAST) ? value : SHOOTING_NORMAL;
}

int normalize_casting_value(int value)
{
    return (value >= CASTING_SLOW && value <= CASTING_FAST) ? value : CASTING_NORMAL;
}

void sanitize_persisted_combat_state(struct char_special2_data* specials2)
{
    if (specials2 == nullptr)
        return;

    specials2->tactics = normalize_tactics_value(specials2->tactics);
    specials2->shooting = normalize_shooting_value(specials2->shooting);
    specials2->casting = normalize_casting_value(specials2->casting);
    specials2->two_handed = specials2->two_handed ? 1 : 0;
}

/* Copies a player file string value into the fixed field <destination> of <destination_size>
 * bytes: at most <length> characters, the width the file gives the field, and always leaving
 * room for the terminator. The rest of the field is zeroed. */
void copy_key_string(char* destination, size_t destination_size, const char* value, size_t length)
{
    const size_t limit = std::min(length, destination_size - 1);
    size_t copied = 0;
    while (copied < limit && value[copied] != '\0' && value[copied] != '\n') {
        destination[copied] = value[copied];
        ++copied;
    }
    memset(destination + copied, 0, destination_size - copied);
}

/* Logs a player file line whose <slot> index is outside the <slot_count> slots of its field. */
void log_slot_out_of_range(const char* player_name, const char* key, int slot, int slot_count)
{
    snprintf(buf, sizeof(buf),
        "SYSERR: load_player_from_text: %s's '%s' line names slot %d, outside 0-%d; line skipped.",
        player_name, key, slot, slot_count - 1);
    log(buf);
}

/* Logs a player file affect whose <type> is outside the skill table every affect reader
 * indexes; the affect is not loaded. */
void log_affect_type_out_of_range(const char* player_name, int slot, int type)
{
    snprintf(buf, sizeof(buf),
        "SYSERR: load_player_from_text: %s's affect in slot %d has type %d, outside 0-%d; skipped.",
        player_name, slot, type, MAX_SKILLS - 1);
    log(buf);
}

} // namespace

int load_player_from_text(char* name, const char* player_text, struct char_file_u* char_element)
{
    int tmp, tmp1, tmp2, tmp3, tmp4, tmp5, tmp6, end, return_value;
    char line[100];
    char *tmpchar, *value, *position;
    const char* input_end = nullptr;

    memset((char*)char_element, 0, sizeof(struct char_file_u));

    for (tmpchar = name; *tmpchar; tmpchar++)
        *tmpchar = ascii::to_lower(*tmpchar);

    for (tmp = 0; tmp <= top_of_p_table; tmp++)
        if (!str_cmp((player_table + tmp)->name, name))
            break;

    return_value = 0;

    if (tmp > top_of_p_table) {
        sprintf(buf, "load_player: player %s not in player_table", name);
        log(buf);
        return -1;
    }

    char_element->player_index = tmp;
    if (player_text == nullptr) {
        sprintf(buf, "Couldn't parse character file text for %s\n", name);
        log(buf);
        return -1;
    }
    input_end = player_text + strlen(player_text);

    for (tmp1 = 0; tmp1 < MAX_AFFECT; tmp1++) {
        char_element->affected[tmp1].type = 0;
        char_element->affected[tmp1].duration = 0;
        char_element->affected[tmp1].modifier = 0;
        char_element->affected[tmp1].location = 0;
        char_element->affected[tmp1].bitvector = 0;
    }

    for (tmp1 = 0; tmp1 < MAX_SKILLS; tmp1++)
        char_element->skills[tmp1] = 0;

    end = FALSE;
    position = const_cast<char*>(player_text);
    memset(char_element->description, 0, 512);
    while (end == FALSE) {
        if (position >= input_end) {
            sprintf(buf, "load_player_from_text: malformed player data for %s (unexpected end of input)", name);
            log(buf);
            return -1;
        }

        /* clear line, then read off a line */
        memset(line, 0, sizeof(line));
        for (tmpchar = position, tmp1 = 0; tmpchar < input_end && (*tmpchar != '\n') && (*tmpchar != '\r') && (*tmpchar != '\0');
            tmpchar++, tmp1++) {
            if (tmp1 >= static_cast<int>(sizeof(line) - 1)) {
                sprintf(buf, "load_player_from_text: malformed player data for %s (line too long)", name);
                log(buf);
                return -1;
            }
            line[tmp1] = *tmpchar;
        }

        position = tmpchar;
        while (position < input_end && (*position == '\r' || *position == '\n'))
            ++position;

        for (tmp1 = 0; tmp1 < (int)(MIN(12, strlen(line))); tmp1++)
            if (isspace(line[tmp1])) {
                line[tmp1] = '\0';
                break;
            }
        value = line + 12;

        switch (UPPER(line[0])) {
        case '#':
            break;

        case 'A':
            KEY_INT("alignment", char_element->specials2.alignment);
            KEY_INT("act", char_element->specials2.act);
            KEY_AFF("affect");
            break;

        case 'B':
            KEY_INT("bodytype", char_element->bodytype);
            KEY_INT("birth", char_element->birth);
            KEY_INT("bad_pws", char_element->specials2.bad_pws);
            KEY_ARRAY("bodyparts", char_element->points.bodypart_hit);
            break;

        case 'C':
            KEY_INT("casting", char_element->specials2.casting);
            KEY_INT("conditions0", char_element->specials2.conditions[0]);
            KEY_INT("conditions1", char_element->specials2.conditions[1]);
            KEY_INT("conditions2", char_element->specials2.conditions[2]);
            KEY_INT("color_mask", char_element->profs.color_mask);
            if (!strcmp(line, "colorfg")) {
                int index = 0;
                int mode = 0;
                int ansi = 0;
                int red = 0;
                int green = 0;
                int blue = 0;
                if (sscanf(value, "%d %d %d %d %d %d", &index, &mode, &ansi, &red, &green, &blue) == 6
                    && index >= 0 && index < MAX_COLOR_FIELDS) {
                    char_element->profs.color_settings[index].foreground.mode = static_cast<unsigned char>(mode);
                    char_element->profs.color_settings[index].foreground.ansi = static_cast<unsigned char>(ansi);
                    char_element->profs.color_settings[index].foreground.red = static_cast<unsigned char>(red);
                    char_element->profs.color_settings[index].foreground.green = static_cast<unsigned char>(green);
                    char_element->profs.color_settings[index].foreground.blue = static_cast<unsigned char>(blue);
                    char_element->profs.colors[index] = static_cast<char>(ansi);
                }
                break;
            }
            if (!strcmp(line, "colorbg")) {
                int index = 0;
                int mode = 0;
                int ansi = 0;
                int red = 0;
                int green = 0;
                int blue = 0;
                if (sscanf(value, "%d %d %d %d %d %d", &index, &mode, &ansi, &red, &green, &blue) == 6
                    && index >= 0 && index < MAX_COLOR_FIELDS) {
                    char_element->profs.color_settings[index].background.mode = static_cast<unsigned char>(mode);
                    char_element->profs.color_settings[index].background.ansi = static_cast<unsigned char>(ansi);
                    char_element->profs.color_settings[index].background.red = static_cast<unsigned char>(red);
                    char_element->profs.color_settings[index].background.green = static_cast<unsigned char>(green);
                    char_element->profs.color_settings[index].background.blue = static_cast<unsigned char>(blue);
                }
                break;
            }
            KEY_ARRAY("color", char_element->profs.colors);
            break;

        case 'D':
            KEY_LONG_STR("description", char_element->description, 512);
            KEY_INT("damage", char_element->points.damage);
            if (!strcmp(line, "dodge")) {
                SET_DODGE(char_element) = atoi(value);
                break;
            }
            break;

        case 'E':
            KEY_INT("ENE_regen", char_element->points.ENE_regen);
            KEY_INT("exp", char_element->points.exp);
            KEY_INT("encumb", char_element->points.encumb);
            if (!strcmp(line, "end"))
                end = TRUE;
            break;

        case 'F':
            KEY_INT("freeze_lvl", char_element->specials2.freeze_level);
            break;

        case 'G':
            KEY_INT("gold", char_element->points.gold);
            break;

        case 'H':
            KEY_INT("height", char_element->height);
            KEY_INT("hometown", char_element->hometown);
            KEY_STR("host", char_element->host, HOST_LEN);
            break;

        case 'I':
            if (!strcmp(line, "idnum")) {
                char_element->specials2.idnum = atoi(value);
                return_value = atoi(value);
                break;
            }
            break;

        case 'J':
            break;

        case 'K':
            printf("%s", value);
            break;

        case 'L':
            KEY_INT("level", char_element->level);
            KEY_INT("language", char_element->language);
            KEY_INT("last_logon", char_element->last_logon);
            KEY_INT("load_room", char_element->specials2.load_room);
            break;

        case 'M':
            KEY_INT("mini_lvl", char_element->specials2.mini_level);
            KEY_INT("morale", char_element->specials2.morale);
            KEY_INT("max_mini_lv", char_element->specials2.max_mini_level);
            break;

        case 'N':
            KEY_STR("name", char_element->name, 20);
            break;

        case 'O':
            KEY_INT("owner", char_element->specials2.owner);
            if (!strcmp(line, "ob")) {
                SET_OB(char_element) = atoi(value);
                break;
            }
            break;

        case 'P':
            KEY_INT("prof", char_element->prof);
            KEY_INT("played", char_element->played);
            KEY_STR("password", char_element->pwd, MAX_PWD_LENGTH);
            KEY_INT("pref", char_element->specials2.pref);
            KEY_INT("perception", char_element->specials2.perception);
            if (!strcmp(line, "parry")) {
                SET_PARRY(char_element) = atoi(value);
                break;
            }
            KEY_STATS(
                "permstats", char_element->constabilities.str,
                char_element->constabilities.lea, char_element->constabilities.intel,
                char_element->constabilities.wil, char_element->constabilities.dex,
                char_element->constabilities.con);
            KEY_AB("permabil", char_element->constabilities.hit,
                char_element->constabilities.mana,
                char_element->constabilities.move, tmp);
            KEY_ARRAY("prof_coef", char_element->profs.prof_coof);
            KEY_ARRAY("prof_level", char_element->profs.prof_level);
            KEY_ARRAY("prof_exp", char_element->profs.prof_exp);
            break;

        case 'Q':
            break;

        case 'R':
            KEY_INT("race", char_element->race);
            KEY_INT("rerolls", char_element->specials2.rerolls);
            KEY_INT("rp_flag", char_element->specials2.rp_flag);
            KEY_INT("retiredon", char_element->specials2.retiredon);
            break;

        case 'S':
            KEY_INT("sex", char_element->sex);
            KEY_INT("shooting", char_element->specials2.shooting);
            KEY_INT("sp_to_learn", char_element->specials2.spells_to_learn);
            KEY_INT("spec", char_element->profs.specialization);
            KEY_ARRAY("skills", char_element->skills);
            break;

        case 'T':
            KEY_INT("tactics", char_element->specials2.tactics);
            KEY_STR("title", char_element->title, 80);
            KEY_ARRAY("talks", char_element->talks);
            KEY_INT("twohanded", char_element->specials2.two_handed);
            KEY_STATS("tmpstats", char_element->tmpabilities.str,
                char_element->tmpabilities.lea,
                char_element->tmpabilities.intel,
                char_element->tmpabilities.wil, char_element->tmpabilities.dex,
                char_element->tmpabilities.con);
            KEY_AB("tmpabil", char_element->tmpabilities.hit,
                char_element->tmpabilities.mana, char_element->tmpabilities.move,
                char_element->points.spirit);
            break;

        case 'U':
            break;

        case 'V':
            break;

        case 'W':
            KEY_INT("weight", char_element->weight);
            KEY_INT("wimpy", char_element->specials2.wimp_level);
            break;

        case 'X':
            break;

        case 'Y':
            break;

        case 'Z':
            break;
        }
    }
    decrypt_line((unsigned char*)char_element->pwd, MAX_PWD_LENGTH);
    sanitize_persisted_combat_state(&char_element->specials2);

    return 1;
}

int load_player(char* name, struct char_file_u* char_element)
{
    int tmp;
    // Sized off the field it copies, not a round number. It was 100 while ch_file was 80, which
    // made it safe by accident; widening ch_file to 160 for account-native paths took that away and
    // an ordinary long email address was enough to run off the end of this buffer on every login.
    char playerfname[sizeof(player_table->ch_file)];
    char* pf = 0;

    for (tmp = 0; name[tmp]; ++tmp)
        name[tmp] = ascii::to_lower(name[tmp]);

    for (tmp = 0; tmp <= top_of_p_table; tmp++)
        if (!str_cmp((player_table + tmp)->name, name))
            break;

    if (tmp > top_of_p_table) {
        sprintf(buf, "load_player: player %s not in player_table", name);
        log(buf);
        return -1;
    }

    snprintf(playerfname, sizeof(playerfname), "%s", (player_table + tmp)->ch_file);
    if (has_suffix(playerfname, ".character.json"))
        return load_player_from_account_json_path(name, playerfname, char_element);

    file_to_string_alloc(playerfname, &pf);
    if (!(pf)) {
        sprintf(buf, "Couldn't find character file for %s in the player_table\n",
            name);
        log(buf);
        return -1;
    }

    const int result = load_player_from_text(name, pf, char_element);
    RELEASE(pf);
    return result;
}

int find_name(const char* name);

/* Load a char, TRUE if loaded, FALSE if not */
int load_char(char* name, struct char_file_u* char_element)
{
    int ret;
    extern void convert_old_colormask(struct char_file_u*);

    if (*name == '\0')
        return -1;

    ret = load_player(name, char_element);

    if (ret >= 0)
        convert_old_colormask(char_element);

    return ret;
}

int load_char_from_text(char* name, const char* player_text, struct char_file_u* char_element)
{
    int ret;
    extern void convert_old_colormask(struct char_file_u*);

    if (*name == '\0')
        return -1;

    ret = load_player_from_text(name, player_text, char_element);

    if (ret >= 0)
        convert_old_colormask(char_element);

    return ret;
}

/* copy data from the file structure to a char struct */
void store_to_char(const struct char_file_u* st, struct char_data* ch)
{
    int i;

    ch->player_index = st->player_index;
    GET_SEX(ch) = st->sex;
    GET_PROF(ch) = st->prof;
    GET_RACE(ch) = st->race;
    GET_BODYTYPE(ch) = st->bodytype;
    GET_LEVEL(ch) = st->level;
    ch->player.language = st->language;

    ch->player.short_descr = 0;
    ch->player.long_descr = 0;

    if (*st->title) {
        CREATE(ch->player.title, char, strlen(st->title) + 1);
        strcpy(ch->player.title, st->title);
    } else
        GET_TITLE(ch) = 0;

    if (*st->description) {
        CREATE(ch->player.description, char, strlen(st->description) + 1);
        strcpy(ch->player.description, st->description);
    } else {
        CREATE(ch->player.description, char, 1);
        ch->player.description[0] = 0;
    }

    ch->player.hometown = st->hometown;

    ch->player.time.birth = st->birth;
    ch->player.time.played = st->played;
    ch->player.time.logon = time(0);

    for (i = 0; i < MAX_TOUNGE; i++)
        ch->player.talks[i] = st->talks[i];

    /* Reuse the block clear_char made: the copy overwrites all of it. */
    if (!ch->profs) {
        CREATE1(ch->profs, char_prof_data);
    }
    memcpy(ch->profs, &(st->profs), sizeof(struct char_prof_data));
    ch->specials.alias = 0;

    ch->player.weight = st->weight;
    /* weight fix!! should be removed some time */
    if (ch->player.weight <= 200)
        ch->player.weight = get_race_weight(ch);
    ch->player.height = st->height;
    ch->tmpabilities = st->tmpabilities;
    ch->constabilities = st->constabilities;

    ch->points = st->points;
    ch->specials2 = st->specials2;
    sanitize_persisted_combat_state(&ch->specials2);
    // Here, before entering the game applies the account-wide preferences, so an account with no
    // stored preferences is seeded with the mode this gives.
    replace_autoexits_msdp_bit(*ch, st->last_logon);

    /* New dynamic skill system: only PCs have a skill array allocated. */

    if (!ch->skills)
        CREATE(ch->skills, byte, MAX_SKILLS);
    for (i = 0; i < MAX_SKILLS; i++)
        SET_SKILL(ch, i, st->skills[i]);
    if (!ch->knowledge)
        CREATE(ch->knowledge, byte, MAX_SKILLS);
    recalc_skills(ch);

    ch->specials.carry_weight = 0;
    ch->specials.carry_items = 0;
    SET_PARRY(ch) = 0;
    ch->points.damage = 0; // st->points.damage;
    SET_DODGE(ch) = 0;
    SET_OB(ch) = 0;
    ch->points.encumb = 0;
    ch->specials2.leg_encumb = 0;
    ch->points.ENE_regen = st->points.ENE_regen;
    ch->specials.ENERGY = 1200;
    utils::set_tactics(*ch, ch->specials2.tactics);
    utils::set_shooting(*ch, ch->specials2.shooting);

    utils::set_specialization(*ch, game_types::PS_None);
    int spec = st->profs.specialization;
    utils::set_specialization(*ch, game_types::player_specs(spec));
    utils::set_casting(*ch, ch->specials2.casting);

    CREATE(ch->player.name, char, strlen(st->name) + 1);
    strcpy(ch->player.name, st->name);

    reset_damage_meter(*ch);

    /* Add all spell effects.

       Permanent affects are deliberately NOT restored - see char_to_store for why they are no
       longer written. They are all item-granted (equip_char re-fires APPLY_SPELL for every
       equipped item a few steps later, in Crash_load), so restoring them here would double up
       with the item's own affect, and would keep granting the affect for an item the character
       no longer has. Dropping them on the read side as well as the write side is what repairs
       the characters already carrying an orphaned record on disk: without this, every save
       written before the fix keeps its orphan forever. */
    for (i = 0; i < MAX_AFFECT; i++) {
        if (st->affected[i].type && !affect_is_permanent(st->affected[i].duration))
            affect_to_char(ch, &st->affected[i]);
    }

    ch->in_room = GET_LOADROOM(ch);

    affect_total(ch);

    if (ch->specials2.two_handed)
        SET_BIT(ch->specials.affected_by, AFF_TWOHANDED);
    else
        REMOVE_BIT(ch->specials.affected_by, AFF_TWOHANDED);

    /* If you're not poisioned and you've been away for more than
      an hour, we'll set your HMV back to full */

    if (!IS_AFFECTED(ch, AFF_POISON) && (((long)(time(0) - st->last_logon)) >= SECS_PER_REAL_HOUR)) {
        ch->tmpabilities = ch->abilities;
    }
}

/* copy vital data from a players char-structure to the file structure */
void char_to_store(struct char_data* ch, struct char_file_u* st)
{
    int i;
    struct affected_type* af;

    /* Unaffect everything a character can be affected by */
    affect_total(ch, AFFECT_TOTAL_REMOVE);

    /* Permanent affects are not persisted. An affect the tick loop will never expire
       (limits.cpp affect_update: a duration < 0 is skipped by the decrement) is, on a player,
       always item-granted: affect_modify's APPLY_SPELL case (handler.cpp) is the only caller in
       the tree that passes is_object = 1, and it is reached only from equip_char/unequip_char.
       equip_char re-fires it for every equipped item on every login (Crash_load), so the item
       re-grants its own affect and there is nothing to save. Writing them was what let a
       character keep a resist/evasion/armor affect for an item they no longer have, and let
       affects for different elements pile up one per login. */
    int stored = 0;
    int visited = 0;
    /* Bounded at MAX_AFFECT visits, the same bound affected_by_spell and affect_remove walk this
       list under, so a corrupt list cannot hang a save. */
    for (af = ch->affected; af && (visited < MAX_AFFECT); af = af->next, ++visited) {
        if (affect_is_permanent(af->duration))
            continue;
        if (stored >= MAX_AFFECT)
            break;
        st->affected[stored] = *af;
        st->affected[stored].next = 0;
        ++stored;
    }

    for (i = stored; i < MAX_AFFECT; i++) {
        st->affected[i].type = 0; /* Zero signifies not used */
        st->affected[i].duration = 0;
        st->affected[i].modifier = 0;
        st->affected[i].location = 0;
        st->affected[i].bitvector = 0;
        st->affected[i].effect_modifier = 0;
        st->affected[i].next = 0;
    }

    if ((stored >= MAX_AFFECT) && af)
        log("SYSERR: WARNING: OUT OF STORE ROOM FOR AFFECTED TYPES!!!");

    st->player_index = GET_INDEX(ch);
    st->birth = ch->player.time.birth;
    st->played = ch->player.time.played;
    st->played += (long)(time(0) - ch->player.time.logon);
    st->last_logon = time(0);

    ch->player.time.played = st->played;
    ch->player.time.logon = time(0);

    st->hometown = ch->player.hometown;
    memcpy(&(st->profs), ch->profs, sizeof(struct char_prof_data));

    st->weight = GET_WEIGHT(ch);
    st->height = GET_HEIGHT(ch);
    st->sex = GET_SEX(ch);
    st->prof = GET_PROF(ch);
    st->race = GET_RACE(ch);
    st->bodytype = GET_BODYTYPE(ch);
    st->level = GET_LEVEL(ch);
    st->language = ch->player.language;
    st->constabilities = ch->constabilities;
    st->tmpabilities = ch->tmpabilities;
    st->points = ch->points;
    st->specials2 = ch->specials2;

    st->points.dodge = GET_DODGE(ch);
    st->points.OB = GET_OB(ch);
    st->points.damage = GET_DAMAGE(ch);
    st->points.parry = GET_PARRY(ch);
    st->points.ENE_regen = GET_ENE_REGEN(ch);
    st->specials2.tactics = GET_TACTICS(ch);
    st->specials2.shooting = GET_SHOOTING(ch);
    st->specials2.casting = GET_CASTING(ch);
    st->specials2.two_handed = IS_TWOHANDED(ch) ? 1 : 0;
    sanitize_persisted_combat_state(&st->specials2);

    if (GET_TITLE(ch))
        strcpy(st->title, GET_TITLE(ch));
    else
        *st->title = '\0';

    if (ch->player.description) {
        if (strlen(ch->player.description) >= 512)
            ch->player.description[511] = 0;
        strcpy(st->description, ch->player.description);
    } else
        *st->description = '\0';

    for (i = 0; i < MAX_TOUNGE; i++)
        st->talks[i] = ch->player.talks[i];

    for (i = 0; i < MAX_SKILLS; i++)
        st->skills[i] = ch->skills[i];

    strcpy(st->name, GET_NAME(ch));

    /* add spell and eq affections back in now */
    affect_total(ch, AFFECT_TOTAL_SET);
} /* Char to store */

int create_entry(const char* name)
{
    int i;

    if (top_of_p_table == -1) {
        CREATE(player_table, struct player_index_element, 1);
        top_of_p_table = 0;
    } else {
        inc_p_table();
    }
    CREATE(player_table[top_of_p_table].name, char, strlen(name) + 1);
    (player_table + top_of_p_table)->flags = 0;
    (player_table + top_of_p_table)->ch_file[0] = 0;
    (player_table + top_of_p_table)->warpoints = 0;
    (player_table + top_of_p_table)->race = 0;
    (player_table + top_of_p_table)->rank = PKILL_UNRANKED;
    (player_table + top_of_p_table)->totalrank = PKILL_UNRANKED;
    for (i = 0; (*(player_table[top_of_p_table].name + i) = LOWER(*(name + i)));
        i++)
        ;
    return (top_of_p_table);
}

int ensure_player_index_entry(const char* name)
{
    if (name == nullptr || *name == '\0')
        return -1;

    for (int index = 0; index <= top_of_p_table; ++index) {
        if (ascii::equals_ignoring_case((player_table + index)->name, name)) {
            return index;
        }
    }

    char normalized_name[MAX_NAME_LENGTH + 1];
    std::snprintf(normalized_name, sizeof(normalized_name), "%s", name);
    return create_entry(normalized_name);
}

void update_player_index_entry_from_store(struct char_file_u* stored_character)
{
    update_player_index_entry_from_store(stored_character, nullptr, nullptr);
}

bool update_player_index_entry_from_store(
    struct char_file_u* stored_character, const char* character_path, std::string* error_message)
{
    if (stored_character == nullptr || stored_character->name[0] == '\0') {
        if (error_message != nullptr)
            *error_message = "Cannot update player index for an empty stored character.";
        return false;
    }

    if (character_path != nullptr && *character_path != '\0') {
        const size_t path_length = strlen(character_path);
        const size_t path_capacity = sizeof(player_table[0].ch_file);
        if (path_length >= path_capacity) {
            if (error_message != nullptr)
                *error_message = "Account character storage path is too long for the live player index.";
            sprintf(buf,
                "update_player_index_entry_from_store: account-native path for %s is %zu bytes; player index limit is %zu",
                stored_character->name, path_length, path_capacity - 1);
            log(buf);
            return false;
        }
    }

    const int player_index = ensure_player_index_entry(stored_character->name);
    if (player_index < 0) {
        if (error_message != nullptr)
            *error_message = "Could not create a live player index entry.";
        return false;
    }

    stored_character->player_index = player_index;
    player_table[player_index].level = stored_character->level;
    player_table[player_index].race = stored_character->race;
    player_table[player_index].idnum = stored_character->specials2.idnum;
    player_table[player_index].log_time = stored_character->last_logon;
    player_table[player_index].flags = stored_character->specials2.act;
    if (character_path != nullptr && *character_path != '\0')
        std::snprintf(player_table[player_index].ch_file, sizeof(player_table[player_index].ch_file), "%s", character_path);
    if (error_message != nullptr)
        error_message->clear();
    return true;
}

/* create a new entry in the in-memory index table for the player file */
int old_create_entry(const char* name)
{
    int i, num;
    struct player_index_element* tmpel;

    //   printf("create_entry: top=%d\n",top_of_p_table);
    if (top_of_p_table == -1) {
        CREATE(player_table, struct player_index_element, 1);
        top_of_p_table = 0;
        num = 0;
        i = 0;
    } else {
        for (i = 0; i <= top_of_p_table; i++)
            if (player_table + i)
                if (IS_SET((player_table + i)->flags, PLR_DELETED))
                    break;

        if (i > top_of_p_table) {
            log("Could not find a deleted player, reallocating player_table."); // Fingolfin
                                                                                // -
                                                                                // looks
                                                                                // to
                                                                                // me
                                                                                // as
                                                                                // though
                                                                                // there
                                                                                // is
                                                                                // a
                                                                                // memory
                                                                                // leak
                                                                                // here
            CREATE(tmpel, struct player_index_element,
                top_of_p_table + 1); // old player_table is not freed
            if (!tmpel) {
                perror("create entry");
                exit(1);
            }
            memcpy(tmpel, player_table,
                top_of_p_table * sizeof(player_index_element));
            top_of_p_table++;
        } else
            RELEASE(player_table[i].name);

        num = i;
    }
    //   printf("placing the new player in position %d, total
    //   %d\n",num,top_of_p_table);
    CREATE(player_table[num].name, char, strlen(name) + 1);
    // printf("passed created, i=%d,num=%d\n",i,num);
    (player_table + i)->flags = 0;
    // (player_table + i)->title[0] = 0;
    (player_table + i)->warpoints = 0;
    (player_table + i)->race = 0;
    /* copy lowercase equivalent of name to table field */
    //   printf("create entry:copying the name %s, num=%d\n",name, num);
    for (i = 0; (*(player_table[num].name + i) = LOWER(*(name + i))); i++)
        ;

    return (num);
}

//  Moves a valid character file to the /zzz/ directory and deletes their
//  in-memory index record

void move_char_deleted(int index)
{
    char temp[100];

    sprintf(temp, "mv %s players/ZZZ/%s", (player_table + index)->ch_file,
        (player_table + index)->name);
    system(temp);
    player_table[index].name[0] = 0;
    player_table[index].idnum = 0;
}

void delete_character_file(const struct char_data* ch)
{
    int tmp;

    for (tmp = 0; tmp <= top_of_p_table; tmp++) {
        if (!str_cmp((player_table + tmp)->name, ch->player.name))
            break;
    }

    if (tmp > top_of_p_table) {
        send_to_char("Bug: you are not in the character list: cannot delete.\n",
            ch);
        sprintf(buf,
            "delete_character_file: could not find player: cannot delete: %s\n",
            ch->player.name);
        log(buf);
        return;
    }

    move_char_deleted(tmp);
}

/* write the vital data of a player to the player file */

void encrypt_line(unsigned char* line, int len);

// Serialize ch to scratch_path in the legacy versioned-text format. Returns false and
// removes the partial scratch on any write/close error, so the caller skips finalize and
// never destroys the live file. Its bytes match the legacy save_player output except where
// that wrote garbage past an unterminated password or host field.
bool write_player_text(struct char_data* ch, int load_room, const char* scratch_path)
{
    struct char_file_u chd;
    int tmp;

    FILE* pf = fopen(scratch_path, "w");
    if (!pf) {
        return false;
    }

    char_to_store(ch, &chd);
    strcpy(chd.pwd, ch->desc->pwd);
    strncpy(chd.host, ch->desc->host, HOST_LEN);
    chd.host[HOST_LEN] = '\0'; // strncpy leaves a host of HOST_LEN or more bytes unterminated
    if (!PLR_FLAGGED(ch, PLR_LOADROOM))
        chd.specials2.load_room = load_room;

    fprintf(pf, "#player\n"); // so we can have other #sections later...
    fprintf(pf, "version     %d\n", SAVE_VERSION);
    fprintf(pf, "name        %s\n", chd.name);
    fprintf(pf, "sex         %d\n", chd.sex);
    fprintf(pf, "prof        %d\n", chd.prof);
    fprintf(pf, "race        %d\n", chd.race);
    fprintf(pf, "bodytype    %d\n", chd.bodytype);
    fprintf(pf, "level       %d\n", chd.level);
    fprintf(pf, "language    %d\n", chd.language);
    fprintf(pf, "birth       %ld\n", chd.birth);
    fprintf(pf, "played      %d\n", chd.played);
    fprintf(pf, "weight      %d\n", chd.weight);
    fprintf(pf, "height      %d\n", chd.height);
    fprintf(pf, "title       %s\n", chd.title);
    fprintf(pf, "hometown    %d\n", chd.hometown);
    fprintf(pf, "description \n%s~\n", chd.description);
    fprintf(pf, "last_logon  %ld\n", chd.last_logon);
    memcpy(pwdcrypt, chd.pwd, MAX_PWD_LENGTH);
    encrypt_line((unsigned char*)pwdcrypt, MAX_PWD_LENGTH);
    // The encrypted password fills pwdcrypt with no terminator, and the loader reads
    // MAX_PWD_LENGTH bytes back.
    fprintf(pf, "password    %.*s\n", MAX_PWD_LENGTH, pwdcrypt);
    fprintf(pf, "host        %s\n", chd.host);
    fprintf(pf, "idnum       %ld\n", chd.specials2.idnum);
    fprintf(pf, "load_room   %d\n", chd.specials2.load_room);
    fprintf(pf, "sp_to_learn %d\n", chd.specials2.spells_to_learn);
    fprintf(pf, "alignment   %d\n", chd.specials2.alignment);
    fprintf(pf, "act         %ld\n", chd.specials2.act);
    fprintf(pf, "pref        %ld\n", chd.specials2.pref);
    fprintf(pf, "wimpy       %d\n", chd.specials2.wimp_level);
    fprintf(pf, "freeze_lvl  %d\n", chd.specials2.freeze_level);
    fprintf(pf, "bad_pws     %d\n", chd.specials2.bad_pws);
    fprintf(pf, "conditions0 %d\n", chd.specials2.conditions[0]);
    fprintf(pf, "conditions1 %d\n", chd.specials2.conditions[1]);
    fprintf(pf, "conditions2 %d\n", chd.specials2.conditions[2]);
    fprintf(pf, "mini_lvl    %d\n", chd.specials2.mini_level);
    fprintf(pf, "morale      %d\n", chd.specials2.morale);
    fprintf(pf, "owner       %d\n", chd.specials2.owner);
    fprintf(pf, "rerolls     %d\n", chd.specials2.rerolls);
    fprintf(pf, "max_mini_lv %d\n", chd.specials2.max_mini_level);
    fprintf(pf, "perception  %d\n", chd.specials2.perception);
    fprintf(pf, "rp_flag     %d\n", chd.specials2.rp_flag);
    fprintf(pf, "retiredon   %d\n", chd.specials2.retiredon);
    fprintf(pf, "tactics     %d\n", chd.specials2.tactics);
    fprintf(pf, "shooting    %d\n", chd.specials2.shooting);
    fprintf(pf, "casting     %d\n", chd.specials2.casting);
    fprintf(pf, "twohanded   %d\n", chd.specials2.two_handed);
    fprintf(pf, "ob          %d\n", chd.points.OB);
    fprintf(pf, "damage      %d\n", chd.points.damage);
    fprintf(pf, "ENE_regen   %d\n", chd.points.ENE_regen);
    fprintf(pf, "parry       %d\n", chd.points.parry);
    fprintf(pf, "dodge       %d\n", chd.points.dodge);
    fprintf(pf, "gold        %d\n", chd.points.gold);
    fprintf(pf, "exp         %d\n", chd.points.exp);
    fprintf(pf, "encumb      %d\n", chd.points.encumb);
    fprintf(pf, "spec        %d\n", chd.profs.specialization);

    for (tmp = 0; tmp < MAX_COLOR_FIELDS; ++tmp)
        if (chd.profs.colors[tmp] != CNRM)
            fprintf(pf, "color       %d %d\n", tmp, chd.profs.colors[tmp]);
    for (tmp = 0; tmp < MAX_COLOR_FIELDS; ++tmp) {
        const color_value_data& foreground = chd.profs.color_settings[tmp].foreground;
        const color_value_data& background = chd.profs.color_settings[tmp].background;
        if (foreground.mode != COLOR_VALUE_DEFAULT)
            fprintf(pf, "colorfg     %d %d %d %d %d %d\n", tmp, foreground.mode, foreground.ansi, foreground.red, foreground.green, foreground.blue);
        if (background.mode != COLOR_VALUE_DEFAULT)
            fprintf(pf, "colorbg     %d %d %d %d %d %d\n", tmp, background.mode, background.ansi, background.red, background.green, background.blue);
    }

    for (tmp = 0; tmp < MAX_TOUNGE; tmp++)
        fprintf(pf, "talks       %d %d\n", tmp, chd.talks[tmp]);

    for (tmp = 0; tmp < MAX_SKILLS; tmp++)
        if (chd.skills[tmp])
            fprintf(pf, "skills      %d %d\n", tmp, chd.skills[tmp]);

    for (tmp = 0; tmp < MAX_AFFECT; tmp++)
        if (chd.affected[tmp].duration != 0) {
            fprintf(pf, "affect      %d %d %d %d %d %ld\n", tmp,
                chd.affected[tmp].type, chd.affected[tmp].duration,
                chd.affected[tmp].modifier, chd.affected[tmp].location,
                chd.affected[tmp].bitvector);
        }

    for (tmp = 0; tmp < MAX_BODYPARTS; tmp++)
        fprintf(pf, "bodyparts   %d %d\n", tmp, chd.points.bodypart_hit[tmp]);

    fprintf(pf, "tmpstats    %d %d %d %d %d %d\n", chd.tmpabilities.str,
        chd.tmpabilities.lea, chd.tmpabilities.intel, chd.tmpabilities.wil,
        chd.tmpabilities.dex, chd.tmpabilities.con);

    fprintf(pf, "tmpabil     %d %d %d %d\n", chd.tmpabilities.hit,
        chd.tmpabilities.mana, chd.tmpabilities.move, chd.points.spirit);

    fprintf(pf, "permstats    %d %d %d %d %d %d\n", chd.constabilities.str,
        chd.constabilities.lea, chd.constabilities.intel,
        chd.constabilities.wil, chd.constabilities.dex,
        chd.constabilities.con);

    fprintf(pf, "permabil     %d %d %d %d\n", chd.constabilities.hit,
        chd.constabilities.mana, chd.constabilities.move, 0);

    for (tmp = 0; tmp < MAX_PROFS + 1; tmp++)
        fprintf(pf, "prof_coef   %d %d\n", tmp, chd.profs.prof_coof[tmp]);

    for (tmp = 0; tmp < MAX_PROFS + 1; tmp++)
        fprintf(pf, "prof_level  %d %d\n", tmp, chd.profs.prof_level[tmp]);

    for (tmp = 0; tmp < MAX_PROFS + 1; tmp++)
        fprintf(pf, "prof_exp    %d %ld\n", tmp, chd.profs.prof_exp[tmp]);

    fprintf(pf, "end\n");

    if (ferror(pf)) {
        fclose(pf);
        std::remove(scratch_path);
        return false;
    }
    if (fclose(pf) != 0) {
        std::remove(scratch_path);
        return false;
    }
    return true;
}

/* New player save (Fingolfin) under construction */

void save_player(struct char_data* ch, int load_room, int index_pos)
{
    char name[255];
    char* tmpchar;
    char playerfname[100];

    strcpy(name, GET_NAME(ch));
    for (tmpchar = name; *tmpchar; tmpchar++)
        *tmpchar = ascii::to_lower(*tmpchar);

    switch (ascii::to_lower(*name)) {
    case 'a':
    case 'b':
    case 'c':
    case 'd':
    case 'e':
        sprintf(playerfname, "players/A-E/%s", name);
        break;
    case 'f':
    case 'g':
    case 'h':
    case 'i':
    case 'j':
        sprintf(playerfname, "players/F-J/%s", name);
        break;
    case 'k':
    case 'l':
    case 'm':
    case 'n':
    case 'o':
        sprintf(playerfname, "players/K-O/%s", name);
        break;
    case 'p':
    case 'q':
    case 'r':
    case 's':
    case 't':
        sprintf(playerfname, "players/P-T/%s", name);
        break;
    case 'u':
    case 'v':
    case 'w':
    case 'x':
    case 'y':
    case 'z':
        sprintf(playerfname, "players/U-Z/%s", name);
        break;
    default:
        sprintf(playerfname, "players/ZZZ/%s", name);
        break;
    }

    // If serialization fails, do NOT finalize: a failed finalize must never destroy the
    // live file. Leave the existing save intact and retry next cycle.
    if (!write_player_text(ch, load_room, "players/temp")) {
        return;
    }

    char versioned[120];
    snprintf(versioned, sizeof(versioned), "%s.%d.%d.%d.%ld.%ld", playerfname,
        (player_table + index_pos)->level, (player_table + index_pos)->race,
        (player_table + index_pos)->idnum,
        (long)(player_table + index_pos)->log_time,
        (player_table + index_pos)->flags);

    char dirpath[100];
    snprintf(dirpath, sizeof(dirpath), "%s", playerfname);
    char* dirslash = strrchr(dirpath, '/');
    if (dirslash) {
        *dirslash = '\0';
    }
    if (finalize_player_file_rename("players/temp", dirpath, name, versioned)) {
        sprintf((player_table + index_pos)->ch_file, "%s", versioned);
    } else {
        log("save_player: could not finalize player file.");
    }
}

void save_char(struct char_data* ch, int load_room, int notify_char)
{
    int tmp;
    char_file_u chd {};

    if (IS_NPC(ch) || (!ch->desc)) {
        sprintf(buf, "save_char: (%s) zero desc or is_npc\n", GET_NAME(ch));
        log(buf);
        return;
    }

    /* if load_room isn't anywhere, but they are somewhere, we'll set
     * load_room to that somewhere */
    if ((load_room == NOWHERE) && (ch->in_room != NOWHERE))
        load_room = world[ch->in_room].number;

    ch->specials2.load_room = load_room;

    //  Send player a msg if this is an autosave.
    if (notify_char) {
        sprintf(buf, "Saving %s.\n\r", GET_NAME(ch));
        send_to_char(buf, ch);
    }

    /* whois update block */
    for (tmp = 0; tmp <= top_of_p_table; tmp++)
        if (!str_cmp((player_table + tmp)->name, ch->player.name))
            break;

    if (tmp > top_of_p_table) {
        send_to_char(
            "Error: you are not being saved.  Please contact an immortal.\n\r", ch);
        sprintf(buf, "save_char: could not find player %s: Not saving.\n",
            ch->player.name);
        log(buf);
        return;
    }

    (player_table + tmp)->log_time = time(0);
    (player_table + tmp)->level = ch->player.level;
    (player_table + tmp)->idnum = ch->specials2.idnum;
    (player_table + tmp)->flags = PLR_FLAGS(ch);
    (player_table + tmp)->race = ch->player.race;
    char_to_store(ch, &chd);
    chd.specials2.load_room = load_room;

    std::string owner_account_name;
    std::string account_error;
    const bool account_native_player_entry = has_suffix((player_table + tmp)->ch_file, ".character.json");
    const bool linked_character = account::find_linked_character_owner_account(".", GET_NAME(ch), &owner_account_name, &account_error) && !owner_account_name.empty();
    if (linked_character) {
        // An account whose storage key will not resolve makes every account_character_* path
        // collapse onto accounts/__invalid_account__. Nothing enumerates that directory, so a save
        // written there is lost the moment the process restarts -- and, worse, the branch below
        // that repairs a "missing" character file would CREATE it there and then repoint
        // player_table at it, so the real file goes stale while the log reports success. Refuse
        // loudly instead: a refused save is one save, a redirected save is every save from here on.
        const std::string account_directory = account::account_character_directory(".", owner_account_name, GET_NAME(ch));
        if (account::is_invalid_account_storage_directory(account_directory)) {
            sprintf(buf, "save_char: REFUSING to save %s: account '%s' has no resolvable storage key, so its character files would land in %s and be lost. NOTHING was saved for this character.",
                GET_NAME(ch), owner_account_name.c_str(), account_directory.c_str());
            log(buf);
            mudlog(buf, BRF, LEVEL_IMMORT, TRUE);
            return;
        }

        bool wrote_account_character_file = false;
        std::string character_file_error;
        const bool has_account_character_file = account::account_character_file_exists(".", owner_account_name, GET_NAME(ch), &character_file_error);
        if (has_account_character_file) {
            std::string write_error;
            if (!account::write_account_character_file(".", owner_account_name, chd, &write_error)) {
                sprintf(buf, "save_char: failed to write account-native character file for %s: %s",
                    GET_NAME(ch), write_error.c_str());
                log(buf);
            } else
                wrote_account_character_file = true;
        } else if (!character_file_error.empty()) {
            sprintf(buf, "save_char: failed to inspect account-native character file for %s: %s",
                GET_NAME(ch), character_file_error.c_str());
            log(buf);
        } else {
            std::string write_error;
            if (!account::write_account_character_file(".", owner_account_name, chd, &write_error)) {
                sprintf(buf, "save_char: failed to repair missing account-native character file for %s: %s",
                    GET_NAME(ch), write_error.c_str());
                log(buf);
            } else
                wrote_account_character_file = true;
        }
        if (wrote_account_character_file) {
            ch->specials.saved_character_file = true;
            const std::string account_character_path = account::account_character_player_path(".", owner_account_name, GET_NAME(ch));
            std::string player_index_error;
            if (!update_player_index_entry_from_store(&chd, account_character_path.c_str(), &player_index_error)) {
                sprintf(buf, "save_char: failed to refresh account-native player index for %s: %s",
                    GET_NAME(ch), player_index_error.c_str());
                log(buf);
            }
        }
        ppc_store_character_to_account(owner_account_name, ch);
    } else if (account_native_player_entry) {
        if (account_error.empty())
            sprintf(buf, "save_char: refusing legacy fallback for account-native character %s because linked ownership could not be resolved", GET_NAME(ch));
        else
            sprintf(buf, "save_char: refusing legacy fallback for account-native character %s: %s", GET_NAME(ch), account_error.c_str());
        log(buf);
    } else {
        save_player(ch, load_room, tmp); // New save into individual files
    }
}

/************************************************************************
 *  procs of a (more or less) general utility nature			*
 ********************************************************************** */

/* read and allocate space for a '~'-terminated string from a given file */
char* fread_string(FILE* fl, const char* error)
{
    char buf[MAX_STRING_LENGTH], tmp[MAX_STRING_LENGTH];
    char* rslt;
    char* tmppoint;
    int flag, markfirst;

    bzero(buf, MAX_STRING_LENGTH);
    markfirst = 0;
    do {
        *tmp = 0;
        if (!fgets(tmp, MAX_STRING_LENGTH, fl)) {
            fprintf(stderr, "fread_string: format error at or near %s\n", error);
            exit(0);
        }

        /* Here we skip blank lines in the beginning of the text */
        if (!markfirst) {
            for (tmppoint = tmp; *tmppoint <= ' ' && *tmppoint; tmppoint++)
                continue;
            if (!*tmppoint)
                *tmp = 0;
            markfirst = 1;
        }

        for (tmppoint = tmp; (*tmppoint < ' ') && (*tmppoint != 0); tmppoint++)
            continue;

        // The text needs room for its terminator.
        if (strlen(tmppoint) + strlen(buf) >= MAX_STRING_LENGTH) {
            log("SYSERR: fread_string: string too large (db.c)");
            exit(0);
        } else
            strcat(buf, tmppoint);

        // Walk back from before the kept newline to the last non-blank byte. A blank first line
        // leaves buf empty, so the walk can end in front of buf, where there is nothing to test.
        int last_index = static_cast<int>(strlen(buf)) - 2;
        while (last_index >= 0 && isspace(static_cast<unsigned char>(buf[last_index])))
            last_index--;
        flag = last_index >= 0 && buf[last_index] == '~';
        if (flag)
            buf[last_index] = 0;
        else if (strlen(buf)) {
            // The line break adds '\r' before the terminator.
            if (strlen(buf) + 2 > MAX_STRING_LENGTH) {
                log("SYSERR: fread_string: string too large (db.c)");
                exit(0);
            }
            *(buf + strlen(buf) + 1) = '\0';
            *(buf + strlen(buf)) = '\r';
        }
    } while (!flag);

    /* do the allocate boogie  */
    if (strlen(buf) > 0) {
        CREATE(rslt, char, strlen(buf) + 1);
        strcpy(rslt, buf);
    } else
        CREATE(rslt, char, 1);

    return (rslt);
}

/*
 * Read to end of line into static buffer
 *  this function is an amended version found in Smaug - I think we should
 * credit them in some way, though to say that our code is in any way
 * smaug-based would be misleading.  On the other hand, this function is very
 * simple and we could have written it ourselves :)
 */

char* fread_line(FILE* fp)
{
    static char line[MAX_STRING_LENGTH];
    char* pline;
    char c;
    int ln;

    pline = line;
    line[0] = '\0';
    ln = 0;

    /*
     * Skip blanks.
     * Read first char.
     */
    do {
        if (feof(fp)) {
            log("fread_line: EOF encountered on read.\n\r");
            strcpy(line, "");
            return line;
        }
        c = getc(fp);
    } while (isspace(c));

    ungetc(c, fp);
    do {
        if (feof(fp)) {
            log("fread_line: EOF encountered on read.\n\r");
            *pline = '\0';
            return line;
        }
        c = getc(fp);
        *pline++ = c;
        ln++;
        if (ln >= (MAX_STRING_LENGTH - 1)) {
            log("fread_line: line too long");
            break;
        }
    } while (c != '\n' && c != '\r');

    do {
        c = getc(fp);
    } while (c == '\n' || c == '\r');

    ungetc(c, fp);
    *pline = '\0';
    return line;
}

/* release memory allocated for a char struct */
void free_char(struct char_data* ch)
{
    if (game_rules::big_brother::is_created())
        game_rules::big_brother::instance().on_character_freed(ch);
    note_char_freed(ch);
    /* A lend still in scope would otherwise give the room back to freed memory. */
    room_lend::end_for(ch);
    /* Its own describe command or an immortal's string command may be typing into one. */
    stop_editing_text({ &ch->player.name, &ch->player.title, &ch->player.short_descr,
        &ch->player.long_descr, &ch->player.description });
    untrack_specialized_mage(ch);
    forget_freed_exposed_target(ch);
    clear_account_backed_object_bytes_for_character(ch);

    RELEASE(ch->specials.poofIn);
    RELEASE(ch->specials.poofOut);

    while (ch->affected)
        affect_remove(ch, ch->affected);

    if (!IS_NPC(ch) || (IS_NPC(ch) && ch->nr == -1)) {

        /* Not GET_NAME, which is a mob's short description. */
        RELEASE(ch->player.name);
        RELEASE(ch->player.title);
        RELEASE(ch->player.short_descr);
        RELEASE(ch->player.long_descr);
        RELEASE(ch->player.description);
        RELEASE(ch->specials.mob_options);
        RELEASE(ch->profs);
    } /*  else if ((i = ch->nr) > -1) {
     if (ch->player.name && ch->player.name != mob_proto[i].player.name)
       RELEASE(ch->player.name);
     if (ch->player.title && ch->player.title != mob_proto[i].player.title)
       RELEASE(ch->player.title);
     if (ch->player.short_descr && ch->player.short_descr !=
   mob_proto[i].player.short_descr) RELEASE(ch->player.short_descr); if
   (ch->player.long_descr && ch->player.long_descr !=
   mob_proto[i].player.long_descr) RELEASE(ch->player.long_descr); if
   (ch->player.description && ch->player.description !=
   mob_proto[i].player.description) RELEASE(ch->player.description);
   } */

    if (ch->skills) {
        RELEASE(ch->skills);
        if (IS_NPC(ch))
            log("SYSERR: Mob had skills array allocated!");
    }
    if (ch->knowledge) {
        RELEASE(ch->knowledge);
    }
    // printf("skills freed, and others\n");

    RELEASE(ch->specials.recite_lines);
    ch->extra_specialization_data.reset();
    free_damage_meter(*ch);
    remove_char_exists(ch->abs_number);
    RELEASE(ch);
}

/* Logs a SYSERR when 'object' has text fields but no shared text: text set by hand belongs to
   whoever set it, and deleting the object frees none of it. */
static void log_hand_set_object_text(const obj_data& object)
{
    if (object.shared_text()) {
        return;
    }
    const bool has_text = object.name || object.description || object.short_description
        || object.action_description || object.ex_description;
    if (!has_text) {
        return;
    }

    int virtual_number = -1;
    if (object.item_number >= 0 && object.item_number <= top_of_objt) {
        virtual_number = obj_index[object.item_number].virt;
    }
    const char* shown_name = "(none)";
    if (object.short_description) {
        shown_name = object.short_description;
    }
    const std::string message = "SYSERR: free_obj: object " + std::to_string(virtual_number)
        + " (" + shown_name + ") has text set by hand, which nothing frees";
    log(message.c_str());
}

/* release memory allocated for an obj struct */
void free_obj(struct obj_data* obj)
{
    /* A writer's editor must not outlive the note it writes on. */
    stop_writing_on_note(*obj);
    if (game_rules::big_brother::is_created())
        game_rules::big_brother::instance().on_object_freed(obj);
    note_object_freed(obj);
    log_hand_set_object_text(*obj);

    /* "setfree off" keeps freed memory for debugging, as RELEASE does. Deleting the object lets go
     * of its text, which goes with the last object showing it. */
    if (global_release_flag) {
        delete obj;
    }
}

// The read in file_to_string_read_lines() asks for up to the limit plus one byte in one call.
static_assert(text_file_byte_limit
        < static_cast<std::size_t>(std::numeric_limits<std::streamsize>::max()),
    "a read of the text-file limit plus one byte must fit in std::streamsize");

/* Logs, as a SYSERR from 'function_name', that 'file_path' was not loaded
   because it is larger than text_file_byte_limit. */
static void log_text_file_over_limit(std::string_view function_name,
    const std::filesystem::path& file_path)
{
    const std::string message = "SYSERR: " + std::string(function_name) + ": "
        + file_path.string() + " is larger than the " + std::to_string(text_file_byte_limit)
        + "-byte limit and was not loaded";
    log(message.c_str());
}

/* Reads the file 'name' into 'out_content': each line of the file, with its
   '\n' when it has one, followed by '\r'. Lines are never split, and a last
   line without '\n' is kept. An empty file yields "". Returns false if the
   file cannot be opened, which is logged without a SYSERR tag because some
   files are optional, such as LASTDEATH_FILE before anyone has died. Also
   returns false, logged as a SYSERR, if 'name' is not a regular file (a
   directory, pipe or device) or the file is larger than text_file_byte_limit. */
static bool file_to_string_read_lines(std::string_view name, std::string& out_content)
{
    namespace fs = std::filesystem;

    const fs::path file_path(name);

    // A missing file falls through to the open below, which logs it without a
    // SYSERR. A path whose type cannot be read also falls through; the size
    // limit still applies to whatever the open finds.
    std::error_code status_error;
    const fs::file_status file_status = fs::status(file_path, status_error);
    const bool is_existing_non_regular_file = !status_error
        && fs::exists(file_status) && !fs::is_regular_file(file_status);
    if (is_existing_non_regular_file) {
        const std::string message = "SYSERR: " + std::string(__func__) + ": "
            + file_path.string() + " is not a regular file and was not loaded";
        log(message.c_str());
        return false;
    }

    std::ifstream file_stream(file_path, std::ios::binary);
    if (!file_stream.is_open()) {
        const std::string message
            = std::string(__func__) + ": could not open " + file_path.string();
        log(message.c_str());
        return false;
    }

    // A file known to be over the limit is refused before anything is read.
    // Otherwise its size, when known, sizes a single read.
    std::error_code size_error;
    const std::uintmax_t file_size = fs::file_size(file_path, size_error);
    if (!size_error && file_size > text_file_byte_limit) {
        log_text_file_over_limit(__func__, file_path);
        return false;
    }

    // Every read stops one byte past the limit. When the size was unknown or
    // wrong, or the file grew after the size check, that extra byte is what
    // shows the file is too large below.
    const std::size_t read_limit = text_file_byte_limit + 1;
    std::size_t first_request = read_limit;
    if (!size_error) {
        first_request = static_cast<std::size_t>(file_size) + 1;
    }

    std::string raw_content(first_request, '\0');
    file_stream.read(raw_content.data(), static_cast<std::streamsize>(first_request));
    std::size_t bytes_read = static_cast<std::size_t>(file_stream.gcount());

    const bool has_more_than_reported = bytes_read == first_request && first_request < read_limit;
    if (has_more_than_reported) {
        raw_content.resize(read_limit);
        const std::size_t remaining_request = read_limit - bytes_read;
        file_stream.read(raw_content.data() + bytes_read,
            static_cast<std::streamsize>(remaining_request));
        bytes_read += static_cast<std::size_t>(file_stream.gcount());
    }
    raw_content.resize(bytes_read);

    if (raw_content.size() > text_file_byte_limit) {
        log_text_file_over_limit(__func__, file_path);
        return false;
    }

    const std::ptrdiff_t newline_count = std::count(raw_content.begin(), raw_content.end(), '\n');
    const bool has_unterminated_last_line = !raw_content.empty() && raw_content.back() != '\n';
    std::size_t output_size = raw_content.size() + static_cast<std::size_t>(newline_count);
    if (has_unterminated_last_line) {
        output_size += 1;
    }

    out_content.clear();
    out_content.reserve(output_size);

    std::string_view remaining(raw_content);
    while (!remaining.empty()) {
        const std::size_t newline_position = remaining.find('\n');
        std::size_t line_length = remaining.size();
        if (newline_position != std::string_view::npos) {
            line_length = newline_position + 1;
        }

        out_content.append(remaining.substr(0, line_length));
        out_content += '\r';
        remaining.remove_prefix(line_length);
    }

    return true;
}

/* Reads the file 'name' as described at file_to_string_read_lines(). On
   success releases the old 'buffer', points it at a new str_dup() copy of the
   content and returns true. Returns false and leaves 'buffer' unchanged if the
   file cannot be opened. */
static bool replace_with_file_contents(std::string_view name, char*& buffer)
{
    std::string content;
    if (!file_to_string_read_lines(name, content)) {
        return false;
    }

    RELEASE(buffer);
    buffer = str_dup(content.c_str());
    return true;
}

/* Reads the file 'name' into *buf, as described at replace_with_file_contents(),
   and returns 0. Returns -1 and leaves *buf unchanged if the file cannot be
   opened or is larger than text_file_byte_limit, or, logged as a SYSERR, if
   'name' or 'buf' is null. */
int file_to_string_alloc(const char* name, char** buf)
{
    if (name == nullptr || buf == nullptr) {
        const std::string message
            = std::string("SYSERR: ") + __func__ + ": called with a null name or buffer";
        log(message.c_str());
        return -1;
    }

    if (!replace_with_file_contents(name, *buf)) {
        return -1;
    }

    return 0;
}

int get_char_directory(const char* orig_name, char* filename)
{
    char *ptr, name[30];

    if (!*orig_name)
        return 0;

    strcpy(name, orig_name);
    for (ptr = name; *ptr; ptr++)
        *ptr = ascii::to_lower(*ptr);

    switch (ascii::to_lower(*name)) {
    case 'a':
    case 'b':
    case 'c':
    case 'd':
    case 'e':
        sprintf(filename, "/A-E/");
        break;
    case 'f':
    case 'g':
    case 'h':
    case 'i':
    case 'j':
        sprintf(filename, "/F-J/");
        break;
    case 'k':
    case 'l':
    case 'm':
    case 'n':
    case 'o':
        sprintf(filename, "/K-O/");
        break;
    case 'p':
    case 'q':
    case 'r':
    case 's':
    case 't':
        sprintf(filename, "/P-T/");
        break;
    case 'u':
    case 'v':
    case 'w':
    case 'x':
    case 'y':
    case 'z':
        sprintf(filename, "/U-Z/");
        break;
    default:
        sprintf(filename, "/ZZZ/");
        break;
    }

    return 1;
}

/* clear some of the the working variables of a char */
void reset_char(struct char_data* ch)
{
    int i;

    for (i = 0; i < MAX_WEAR; i++) /* Initialisering */
        ch->equipment[i] = 0;

    ch->followers = 0;
    ch->master = 0;
    ch->next_die = 0;
    ch->carrying = 0;
    ch->next = 0;
    ch->next_fighting = 0;
    ch->next_in_room = 0;
    ch->specials.fighting = 0;
    ch->specials.position = POSITION_STANDING;
    ch->specials.default_pos = POSITION_STANDING;
    ch->specials.carry_weight = 0;
    ch->specials.carry_items = 0;
    ch->specials.was_in_room = -1;

    if (GET_HIT(ch) <= 0)
        GET_HIT(ch) = 1;
    if (GET_MOVE(ch) <= 0)
        GET_MOVE(ch) = 1;
    if (GET_MANA(ch) <= 0)
        GET_MANA(ch) = 1;
}

/* clear ALL the working variables of a char and do NOT free any space
 * alloc'ed*/
void clear_char(struct char_data* ch, int mode)
{
    memset((char*)ch, (char)'\0', (int)sizeof(struct char_data));
    /* No slot yet: register_npc_char / register_pc_char give one. 0 is a real
     * slot (the first character registered at boot), and a character left at 0
     * marked that one gone when it was freed (stat file, set file). */
    ch->abs_number = -1;
    CREATE1(ch->profs, char_prof_data);
    memset(ch->profs->colors, CNRM,
        sizeof(ch->profs->colors[0]) * MAX_COLOR_FIELDS);

    ch->specials.alias = 0;
    ch->in_room = NOWHERE;
    ch->specials.was_in_room = NOWHERE;
    ch->specials.position = POSITION_STANDING;
    ch->specials.default_pos = POSITION_STANDING;
    SET_TACTICS(ch, TACTICS_NORMAL);
    SET_SHOOTING(ch, SHOOTING_NORMAL);
    SET_CASTING(ch, CASTING_NORMAL);
    ch->specials.script_info = 0;
    ch->specials.script_number = 0;
    ch->specials2.rp_flag = 0;
    ch->specials2.retiredon = 0;
    ch->specials2.hide_flags = 0;
    utils::set_specialization(*ch, game_types::PS_None);

    SET_DODGE(ch) = 0; /* Basic Armor */
    if (ch->abilities.mana < 100)
        ch->abilities.mana = 100;

    if (mode != MOB_ISNPC) {
        CREATE(ch->skills, byte, MAX_SKILLS);
        CREATE(ch->knowledge, byte, MAX_SKILLS);
        if (ch->desc)
            bzero(ch->desc->pwd, MAX_PWD_LENGTH);
    }
}

void clear_object(struct obj_data* obj)
{
    *obj = obj_data();

    obj->item_number = -1;
    obj->in_room = NOWHERE;
    obj->obj_flags.timer = -1;
    obj->obj_flags.script_info = 0;
}

/* initialize a new character only if prof is set */
void init_char(struct char_data* ch)
{
    int i;

    set_title(ch);

    ch->player.short_descr = 0;
    ch->player.long_descr = 0;
    ch->player.description = 0;

    ch->player.hometown = number(1, 4);

    ch->player.time.birth = time(0);
    ch->player.time.played = 0;
    ch->player.time.logon = time(0);

    for (i = 0; i < MAX_TOUNGE; i++)
        ch->player.talks[i] = 0;

    SET_STR(ch, 9);
    GET_INT(ch) = 9;
    GET_WILL(ch) = 9;
    GET_DEX(ch) = 9;
    GET_CON(ch) = 9;

    /* make favors for sex */
    ch->player.weight = get_race_weight(ch) * (85 + number(0, 30)) / 100;
    ch->player.height = get_race_height(ch) * (85 + number(0, 30)) / 100;

    ch->abilities.mana = 100;
    ch->tmpabilities.mana = GET_MAX_MANA(ch);
    ch->tmpabilities.hit = GET_MAX_HIT(ch);
    ch->abilities.move = 82;
    ch->tmpabilities.move = GET_MAX_MOVE(ch);
    GET_DODGE(ch) = 0;

    ch->specials2.idnum = ++top_idnum;

    if (!ch->skills)
        CREATE(ch->skills, byte, MAX_SKILLS);

    for (i = 0; i < MAX_SKILLS; i++) {
        SET_SKILL(ch, i, 0);
        SET_KNOWLEDGE(ch, i, 0);
    }

    ch->specials.affected_by = race_affect[GET_RACE(ch)];

    ch->specials2.saving_throw = 0;
    ch->specials2.rp_flag = 0;

    for (i = 0; i < 3; i++)
        GET_COND(ch, i) = (GET_LEVEL(ch) == LEVEL_IMPL ? -1 : 24);

    reset_damage_meter(*ch);

    // The default preferences.
    PRF_FLAGS(ch) |= PRF_SPAM | PRF_NARRATE | PRF_CHAT | PRF_WIZ | PRF_SING | PRF_PROMPT | PRF_ECHO | PRF_SPINNER;
    set_msdp_mode(*ch, NEW_CHARACTER_MSDP_MODE);
}

int checked_sector_type(int sector_type, int room_number)
{
    extern char num_of_sector_types;
    if (sector_type >= 0 && sector_type < num_of_sector_types) {
        return sector_type;
    }

    int checked = SECT_INSIDE;
    if (sector_type >= num_of_sector_types) {
        checked = num_of_sector_types - 1;
    }

    char complaint[MAX_STRING_LENGTH];
    snprintf(complaint, sizeof(complaint), "SYSERR: checked_sector_type: room %d has sector type %d; using %d.",
        room_number, sector_type, checked);
    log(complaint);
    return checked;
}

/* returns the real number of the room with given virt number */
int real_room(int virt)
{
    int bot, top, mid;

    bot = 0;
    top = top_of_world;

    /* perform binary search on world-table */
    for (;;) {
        mid = (bot + top) / 2;

        //      if ((world + mid)->number == virt)
        if (world[mid].number == virt)
            return (mid);
        if (bot >= top) {
            if (!mini_mud && !new_mud && virt)
                fprintf(stderr, "Room %d does not exist in database\n", virt);
            return (-1);
        }
        //      if ((world + mid)->number > virt)
        if (world[mid].number > virt)
            top = mid - 1;
        else
            bot = mid + 1;
    }
}

/* returns the real number of the monster with given virt number */
int real_mobile(int virt)
{
    int bot, top, mid;
    bot = 0;
    top = top_of_mobt;

    /* perform binary search on mob-table */
    for (;;) {
        mid = (bot + top) / 2;

        if ((mob_index + mid)->virt == virt) {
            return (mid);
        }
        if (bot >= top) {
            return (-1);
        }
        if ((mob_index + mid)->virt > virt) {
            top = mid - 1;
        } else {
            bot = mid + 1;
        }
    }
}

/* returns the real number of the object with given virt number */
int real_object(int virt)
{
    int bot, top, mid;

    bot = 0;
    top = top_of_objt;

    /* perform binary search on obj-table */
    for (;;) {
        mid = (bot + top) / 2;

        if ((obj_index + mid)->virt == virt) {
            return (mid);
        }
        if (bot >= top) {
            return (-1);
        }
        if ((obj_index + mid)->virt > virt) {
            top = mid - 1;
        } else {
            bot = mid + 1;
        }
    }
}

int real_program(int virt)
{
    int tmp = 0;

    for (tmp = 0; tmp <= num_of_programs; tmp++) {
        if (mobile_program_zone[tmp] == virt) {
            break;
        }
    }

    if (tmp == num_of_programs + 1) {
        return 0;
    }

    return tmp;
}

void load_mudlle(FILE* fp)
{
    int tmp;
    char str[MAX_STRING_LENGTH];
    char* tmpstr;

    fgets(str, MAX_STRING_LENGTH, fp);
    tmpstr = str;
    while (*tmpstr && (*tmpstr < ' '))
        tmpstr++;
    do {
        sscanf(tmpstr + 1, "%d", &tmp);
        bzero(str, MAX_STRING_LENGTH);
        if (tmp == 99999)
            break;
        num_of_programs++;
        mobile_program_zone[num_of_programs] = tmp;
        do {
            tmpstr = str + strlen(str);
            fgets(tmpstr, MAX_STRING_LENGTH, fp);
            while (*tmpstr && (*tmpstr < ' '))
                tmpstr++;
        } while (*tmpstr != '#');
        *tmpstr = 0;
        mobile_program[num_of_programs] = str_dup(str);
    } while (1);
}

void boot_mudlle()
{
    int i;
    char* tmpstr;

    for (i = 1; i <= num_of_programs; i++) {
        tmpstr = mobile_program[i];
        mobile_program[i] = mudlle_converter(mobile_program[i]);
        //    printf("mobile_program[%d]=%s.\n",i,mobile_program[i]);
        RELEASE(tmpstr);
    }
}

//*************************************************************************
//*************************** Crime functions *****************************
//*************************************************************************

int know_of_crime(int criminal, int victim, int witness);
// void forget_crimes(char_data *ch, int criminal);
void read_crime_file();

void boot_crimes() { read_crime_file(); }

void record_crime(const char_data* criminal, const char_data* victim, int crime,
    int wit_type)
{
    struct char_data* tmpchar;

    if (IS_NPC(victim) || (GET_LEVEL(victim) >= LEVEL_IMMORT) || (IS_NPC(criminal)))
        return;
    for (tmpchar = world[victim->in_room].people; tmpchar;
        tmpchar = tmpchar->next_in_room) {
        if ((tmpchar == criminal) || (IS_NPC(tmpchar)) || (GET_LEVEL(tmpchar) >= LEVEL_IMMORT))
            continue;
        add_crime(criminal->specials2.idnum, victim->specials2.idnum,
            tmpchar->specials2.idnum, crime, wit_type);
    }
    return;
}

void read_crime_file()
{
    crime_record_type tmprecord;
    int tmp, count;

    num_of_crimes = 0;
    if (!(crime_file = fopen(CRIME_FILE, "rb"))) {
        log("Crime file does not exist, creating it.");
        num_of_crimes = 0;
        crime_file = 0;
        CREATE1(crime_record, crime_record_type);
    } else {
        while (!feof(crime_file)) {
            if (fread(&tmprecord, sizeof(crime_record_type), 1, crime_file))
                num_of_crimes++;
        }
        CREATE(crime_record, crime_record_type, num_of_crimes);
        fseek(crime_file, 0, SEEK_SET);
        tmp = 0;
        while (!feof(crime_file) && (tmp < num_of_crimes)) {
            fread(crime_record + tmp, sizeof(crime_record_type), 1, crime_file);
            tmp++;
        }
        fclose(crime_file);
        crime_file = 0;
    }
    for (tmp = 0, count = 0; tmp < num_of_crimes; tmp++) {
        crime_record[tmp].criminal = find_player_in_table("", crime_record[tmp].criminal);
        crime_record[tmp].victim = find_player_in_table("", crime_record[tmp].victim);
        crime_record[tmp].witness = find_player_in_table("", crime_record[tmp].witness);
    }
}

void add_crime(int criminal, int victim, int witness, int crime, int wit_type)
{
    int time_kill;
    crime_record_type* tmprecord;

    if (know_of_crime(find_player_in_table("", criminal),
            find_player_in_table("", victim),
            find_player_in_table("", witness)))
        return;
    CREATE(tmprecord, crime_record_type, num_of_crimes + 1);
    memcpy(tmprecord, crime_record, num_of_crimes * sizeof(crime_record_type));
    RELEASE(crime_record);
    crime_record = tmprecord;

    time_kill = time(0);
    crime_record[num_of_crimes].crime_time = time_kill;
    crime_record[num_of_crimes].criminal = criminal;
    crime_record[num_of_crimes].victim = victim;
    crime_record[num_of_crimes].witness = witness;
    crime_record[num_of_crimes].crime = crime;
    crime_record[num_of_crimes].witness_type = wit_type;

    sprintf(buf, "criminal: %d, victim: %d, witness: %d", criminal, victim,
        witness);
    log(buf);

    crime_file = fopen(CRIME_FILE, "ab");

    if (crime_file) {
        fwrite(crime_record + num_of_crimes, sizeof(crime_record_type), 1,
            crime_file);
        fclose(crime_file);
    } else
        mudlog("Could not open crime_file for writing.", NRM, LEVEL_IMMORT, TRUE);

    crime_record[num_of_crimes].criminal = find_player_in_table("", criminal);
    crime_record[num_of_crimes].victim = find_player_in_table("", victim);
    crime_record[num_of_crimes].witness = find_player_in_table("", witness);

    num_of_crimes++;
}

int know_of_crime(int criminal, int victim, int witness)
{
    int tmp;

    for (tmp = 0; tmp < num_of_crimes; tmp++)
        if ((criminal == crime_record[tmp].criminal) && (victim == crime_record[tmp].victim) && (witness == crime_record[tmp].witness))
            return 1;
    return 0;
}

void forget_crimes(const char_data* ch, int criminal)
{
    crime_record_type* tmprecord;
    int tmp, count, not_write;

    if (IS_NPC(ch) || !RACE_GOOD(ch))
        return;
    count = 0;
    if (criminal == -1) // -1 is forget all crimes witnessed
        for (tmp = 0; tmp < num_of_crimes; tmp++)
            if (crime_record[tmp].witness == find_player_in_table("", ch->specials2.idnum))
                count = 1;
    if (!(criminal == -1))
        for (tmp = 0; tmp < num_of_crimes; tmp++)
            if ((crime_record[tmp].witness == find_player_in_table("", ch->specials2.idnum)) && (crime_record[tmp].criminal == find_player_in_table("", criminal)))
                count = 1;
    if (!count)
        return;

    crime_file = fopen(CRIME_FILE, "wb");
    if (!crime_file)
        return;
    CREATE1(tmprecord, crime_record_type);
    count = 0;

    for (tmp = 0; tmp < num_of_crimes; tmp++) {
        if (criminal == -1) // -1 is forget all - player has died etc
            not_write = !(crime_record[tmp].witness == find_player_in_table("", ch->specials2.idnum));
        else
            not_write = !((crime_record[tmp].witness == find_player_in_table("", ch->specials2.idnum)) && (crime_record[tmp].criminal == find_player_in_table("", criminal)));
        if (not_write) {
            tmprecord[0].crime_time = crime_record[tmp].crime_time;
            tmprecord[0].criminal = (player_table + crime_record[tmp].criminal)->idnum;
            tmprecord[0].victim = (player_table + crime_record[tmp].victim)->idnum;
            tmprecord[0].witness = (player_table + crime_record[tmp].witness)->idnum;
            tmprecord[0].crime = crime_record[tmp].crime;
            tmprecord[0].witness_type = crime_record[tmp].witness_type;
            fwrite(tmprecord, sizeof(crime_record_type), 1, crime_file);
            count++;
        }
    }
    fclose(crime_file);
    sprintf(buf, "Crimes rewritten:%d.", count);
    log(buf);
    RELEASE(tmprecord);
    RELEASE(crime_record);
    read_crime_file();
}

//*************************************************************************
//*************************************************************************

// Every member, not the six this used to set. The world is allocated with `new room_data[]`, so
// anything left out here is whatever the allocator last had in that block until the loader writes
// it -- and IS_DARK (utils.h) reads sector_type, room_flags and light, so a room that has not been
// loaded yet answers "is it dark in here?" out of stale heap bytes. room_track and bleed_track are
// absent on purpose: their own element constructors already zero them.
room_data::room_data()
{
    number = -1;
    zone = 0;
    level = 0;
    sector_type = SECT_INSIDE;
    name = 0;
    description = 0;
    ex_description = 0;
    for (int direction = 0; direction < NUM_OF_DIRS; direction++)
        dir_option[direction] = 0;
    room_flags = 0;
    alignment = 0;
    light = 0;
    bfs_dir = 0;
    bfs_next = 0;
    funct = 0;
    contents = 0;
    people = 0;
    affected = NULL;
}

void dummy_room_data(room_data* room)
{
    int tmp;

    room->name = str_dup("New room");
    room->description = str_dup("\n\r");
    room->ex_description = 0;
    room->contents = 0;
    room->people = 0;

    for (tmp = 0; tmp < NUM_OF_DIRS; tmp++) {
        room->dir_option[tmp] = 0;
    }
    room->number = -1;
    room->zone = 0;
    room->sector_type = 0;
    room->room_flags = 0;
    room->light = 0;
}
room_data_extension::room_data_extension()
{
    int tmp;
    CREATE(extension_world, room_data, EXTENSION_SIZE);
    for (tmp = 0; tmp < EXTENSION_SIZE; tmp++)
        dummy_room_data(extension_world + tmp);
    extension_next = 0;
}
room_data_extension::~room_data_extension()
{
    if (extension_next)
        delete extension_next;
    RELEASE(extension_world);
}

void room_data::create_exit(int dir, int room, char connect)
{
    int this_room;
    extern int rev_dir[];

    //  printf("create_exit called for room %d\n",room);
    this_room = real_room(number);

    if (room < 0)
        room = this_room;

    if ((dir < 0) || (dir >= NUM_OF_DIRS))
        return;

    if (dir_option[dir]) {
        //    RELEASE(dir_option[dir]->general_description);
        //    RELEASE(dir_option[dir]->keyword);
    } else {
        /* CREATE, not new: exits are freed with RELEASE. */
        CREATE1(dir_option[dir], room_direction_data);
        dir_option[dir]->general_description = str_dup("");
        dir_option[dir]->keyword = str_dup("");
        dir_option[dir]->exit_width = 0;
        dir_option[dir]->exit_info = 0;
        dir_option[dir]->key = -1;
    }
    dir_option[dir]->to_room = real_room(world[room].number);
    //  printf("exit to room %d,
    //  %d\n",dir_option[dir]->to_room,world[room].number);
    if (connect && (room != this_room))
        world[room].create_exit(rev_dir[dir], this_room, FALSE);
    //  printf("create exift returns\n");
}
//************************************************************************
int room_data::create_room(int zone)
{
    // here adding a room, returns the real number of the room

    int place;
    room_data_extension* ext;
    room_data* new_room;
    // checking the base first

    new_room = 0;

    // sprintf(mybuf,"create room, base, total %d %d",BASE_LENGTH, TOTAL_LENGTH);
    //  log(mybuf);

    for (place = 0; place < TOTAL_LENGTH; place++) {
        //    printf("create_room, checking %d:
        //    %d\n",place,(BASE_WORLD+place)->number);
        if (world[place].number < 0)
            break;
    }

    if (place >= TOTAL_LENGTH) {
        //    printf("could not create room\n");
        //    exit(0);  // temporary passage

        place = TOTAL_LENGTH;
        if (!BASE_EXTENSION) {
            BASE_EXTENSION = new room_data_extension;
            TOTAL_LENGTH += EXTENSION_SIZE;
            //      sprintf(mybuf,"created first, total=%d",TOTAL_LENGTH);
            //      log(mybuf);
            // printf(" numbersm %d %d\n",world[place].number, world[place+1].number);
            new_room = BASE_EXTENSION->extension_world;
        } else {
            for (ext = BASE_EXTENSION; ext->extension_next; ext = ext->extension_next)
                ;

            ext->extension_next = new room_data_extension;
            //      sprintf(mybuf,"created next, total=%d",TOTAL_LENGTH);
            //      log(mybuf);
            new_room = ext->extension_next->extension_world;
            TOTAL_LENGTH += EXTENSION_SIZE;
        }
    } else
        new_room = &world[place];

    /* A free slot holds either nothing (a booted world's spare slot) or the placeholder text
     * dummy_room_data gave it, which it replaces. */
    RELEASE(new_room->name);
    RELEASE(new_room->description);
    dummy_room_data(new_room);
    if (place == 0)
        new_room->number = 0;
    else
        new_room->number = world[place - 1].number + 1;

    //  sprintf(mybuf,"created %d, %d",place, new_room->number);
    //  log(mybuf);

    new_room->zone = zone;
    top_of_world++;
    return place;
}

/*
 * This function's only called once, after all rooms in the
 * database have been counted.  It allocates as many rooms as
 * are needed on boot.
 */
void room_data::create_bulk(int amount)
{
    int tmp;

    if (BASE_WORLD != 0) {
        printf("Double allocation for room_data!\n");
        exit(0);
    }

    // BASE_WORLD = (room_data *)calloc(sizeof(room_data), amount +
    // EXTENSION_SIZE);
    BASE_WORLD = new room_data[amount + EXTENSION_SIZE];
    if (!BASE_WORLD) {
        printf("Could not allocate %d rooms for room_data\n", amount);
        exit(0);
    }
    BASE_LENGTH = amount + EXTENSION_SIZE - 1;
    TOTAL_LENGTH = amount + EXTENSION_SIZE - 1;

    for (tmp = 0; tmp < EXTENSION_SIZE; tmp++)
        dummy_room_data(BASE_WORLD + amount - 1 + tmp);

    (BASE_WORLD + amount - 1)->number = EXTENSION_ROOM_HEAD;

    // remember that top_of_world is increased due to this in load_rooms
    BASE_EXTENSION = 0;
}
//**********************************************************************
void room_data::delete_room()
{
    printf("room_data desctructor was called.\n");
    if (BASE_EXTENSION)
        delete BASE_EXTENSION;
}

int running_mob_vnum = -1;
int running_mob_room_vnum = -1;

/*
 * One backtrace_symbols() line, "binary(mangled+0x1f) [0x...]", as
 * "function(args)+0x1f" in out.  The line is cut up in place.  Anything
 * missing -- no line, no name, no offset -- leaves that part out, so out may
 * be empty; this runs on an error path and must never fail itself.
 */
void negative_room_caller_name(char* line, char* out, size_t out_size)
{
    char* name;
    char* offset = 0;
    char* demangled = 0;
    int status = 0;

    if (!out || out_size == 0)
        return;
    out[0] = '\0';
    if (!line)
        return;

    char* open = strchr(line, '(');
    char* plus = open ? strchr(open, '+') : 0;
    char* close = open ? strchr(open, ')') : 0;
    if (!open || !close || (plus && plus > close))
        return;

    *(plus ? plus : close) = '\0';
    name = open + 1;
    if (!*name)
        return;
    if (plus && close > plus + 1) {
        *close = '\0';
        offset = plus + 1;
    }

    demangled = abi::__cxa_demangle(name, 0, 0, &status);
    if (status == 0 && demangled)
        name = demangled;

    if (offset)
        snprintf(out, out_size, "%s+%s", name, offset);
    else
        snprintf(out, out_size, "%s", name);
    free(demangled);
}

/*
 * world[] was given a negative room outside any zone command or script line,
 * so no builder line is to blame.  Name the function that made the call and
 * the offset into it, so a coder can find the line against the same build:
 *   gdb -batch -ex "info line *('one_mobile_activity(char_data*)'+0x1b1-1)" bin/ageland
 * (less one: the offset is the return address, just past the call).  During a
 * mob's turn, also name the mob and the room it started the turn in.  Runs only on this error path; everything it allocates is
 * freed before it returns, and anything it cannot find is left out.
 */
static void report_negative_room_caller(void)
{
    void* frames[3];
    char** names;
    char caller[256] = "";
    char mob[64] = "";
    char msg[512];
    int n;

    /* frames[0] is this function, frames[1] world[], frames[2] its caller. */
    n = backtrace(frames, 3);
    names = (n == 3) ? backtrace_symbols(frames + 2, 1) : 0;
    if (names)
        negative_room_caller_name(names[0], caller, sizeof(caller));

    /* Numbers saved at the start of the mob's turn; the mob itself may be
     * gone by now, so nothing here reads from it. */
    if (running_mob_vnum >= 0 || running_mob_room_vnum >= 0)
        snprintf(mob, sizeof(mob), ", mob %d, room %d", running_mob_vnum, running_mob_room_vnum);
    if (caller[0])
        snprintf(msg, sizeof(msg), "world[] called for negative room number from %s%s", caller, mob);
    else
        snprintf(msg, sizeof(msg), "world[] called for negative room number%s.", mob);
    mudlog(msg, NRM, LEVEL_GOD, TRUE);

    free(names);
}

room_data& room_data::operator[](int i)
{
    int offset;
    room_data_extension* ext;

    if (!BASE_WORLD) {
        printf("room_data called, but not allocated\n");
        exit(0);
    }

    if (i < 0) {
        /*
         * The lookup silently runs against room 0 instead.  Name the most
         * specific thing that was running: a script line (innermost -- a
         * script can run inside a zone command), then a zone command, then
         * the calling function.
         */
        if (!report_script_negative_room() && !report_zone_negative_room())
            report_negative_room_caller();
        return *(BASE_WORLD);
    }

    if (i >= BASE_LENGTH) {
        offset = i - BASE_LENGTH;
        //    printf("[] extra, offset=%d\n",offset);
        ext = BASE_EXTENSION;
        while (ext && (offset >= EXTENSION_SIZE)) {
            ext = ext->extension_next;
            offset -= EXTENSION_SIZE;
        }
        if (!ext) {
            sprintf(buf, "room_data called for a room outside the world, %d\n", i);
            mudlog(buf, NRM, LEVEL_GRGOD, TRUE);
            if (i == r_immort_start_room)
                exit(0);
            else
                return world[r_immort_start_room];
        }
        //    printf("return, offse=%d\n",offset);
        return *(ext->extension_world + offset);
    }

    return *(BASE_WORLD + i);
}

void write_exploits(char_data* ch, const exploit_record* record)
{
    if (ch != nullptr && ch->desc != nullptr && *ch->desc->account_name != '\0') {
        account::AccountData account_data;
        std::string account_error;
        if (account::read_account_file(".", ch->desc->account_name, &account_data, &account_error)
            && !account::account_has_character(account_data, GET_NAME(ch))) {
            return;
        }
    }

    std::string error_message;
    if (!write_exploit_record_for_character(".", GET_NAME(ch), *record, &error_message)) {
        snprintf(buf, sizeof(buf), "**ERROR: Could not persist exploit file for character: %s", error_message.c_str());
        mudlog(buf, NRM, LEVEL_IMMORT, TRUE);
    } else {
        // Anti-rollback: an exploit record (PK -> killer; death/level/stat/birth/... -> victim) marks a
        // state-changing event. Persist the character immediately after the CONFIRMED write so a crash
        // before the next autosave snapshot cannot roll the event back. Gated on the successful write
        // only -- not the orphaned-account early return above, nor a logged write failure.
        save_char(ch, NOWHERE, 0);
    }
}

namespace {

void set_db_error(std::string* error_message, const std::string& message)
{
    if (error_message)
        *error_message = message;
}

bool read_binary_file_contents(const std::string& path, std::string* contents, std::string* error_message)
{
    if (contents == nullptr) {
        set_db_error(error_message, "Output buffer must not be null.");
        return false;
    }

    FILE* file = std::fopen(path.c_str(), "rb");
    if (file == nullptr) {
        set_db_error(error_message, "Failed to open file '" + path + "': " + std::string(strerror(errno)));
        return false;
    }

    contents->clear();
    char buffer[1024];
    while (true) {
        const size_t bytes_read = std::fread(buffer, sizeof(char), sizeof(buffer), file);
        if (bytes_read > 0)
            contents->append(buffer, bytes_read);

        if (bytes_read < sizeof(buffer)) {
            if (std::ferror(file)) {
                std::fclose(file);
                set_db_error(error_message, "Failed to read file '" + path + "'.");
                return false;
            }
            break;
        }
    }

    std::fclose(file);
    set_db_error(error_message, "");
    return true;
}

FILE* open_secure_temp_output_file(const std::string& path, std::string* error_message)
{
    const int file_descriptor = open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
    if (file_descriptor < 0) {
        set_db_error(error_message, "Failed to open temporary exploit file '" + path + "': " + std::string(strerror(errno)));
        return nullptr;
    }

    FILE* file = fdopen(file_descriptor, "wb");
    if (file == nullptr) {
        close(file_descriptor);
        std::remove(path.c_str());
        set_db_error(error_message, "Failed to create stream for temporary exploit file '" + path + "'.");
        return nullptr;
    }

    set_db_error(error_message, "");
    return file;
}

} // namespace

bool load_exploit_records_for_character(const std::string& root_directory, const std::string& character_name, std::vector<exploit_record>* records, std::string* error_message)
{
    if (records == nullptr) {
        set_db_error(error_message, "Exploit record output vector must not be null.");
        return false;
    }

    std::string owner_account_name;
    if (!account::find_linked_character_owner_account(root_directory, character_name, &owner_account_name, error_message))
        return false;

    if (!owner_account_name.empty()) {
        std::vector<exploit_record> account_records;
        if (account::read_account_exploit_file(root_directory, owner_account_name, character_name, &account_records, error_message)) {
            const std::string runtime_path = account::legacy_exploits_file_path(root_directory, character_name);
            if (std::remove(runtime_path.c_str()) != 0 && errno != ENOENT) {
                set_db_error(error_message, "Failed to retire legacy exploit file '" + runtime_path + "': " + std::string(strerror(errno)));
                return false;
            }

            *records = std::move(account_records);
            set_db_error(error_message, "");
            return true;
        }

        const std::string read_error = error_message ? *error_message : "";
        bool account_file_exists = false;
        std::string inspect_error;
        if (!account::inspect_account_exploit_file(root_directory, owner_account_name, character_name, &account_file_exists, &inspect_error)) {
            set_db_error(error_message, inspect_error);
            return false;
        }
        if (account_file_exists) {
            set_db_error(error_message, read_error);
            return false;
        }

        set_db_error(error_message, "");
    }

    records->clear();

    const std::string runtime_path = account::legacy_exploits_file_path(root_directory, character_name);
    FILE* runtime_file = std::fopen(runtime_path.c_str(), "rb");
    if (runtime_file == nullptr) {
        if (errno != ENOENT) {
            set_db_error(error_message, "Failed to open exploit file '" + runtime_path + "': " + std::string(strerror(errno)));
            return false;
        }

        set_db_error(error_message, "");
        return true;
    }
    std::fclose(runtime_file);

    std::string bytes;
    if (!read_binary_file_contents(runtime_path, &bytes, error_message))
        return false;

    if (bytes.size() % exploits_json::LEGACY_EXPLOIT_RECORD_SIZE == 0) {
        std::string decode_error;
        if (!exploits_json::exploit_records_from_binary(bytes, records, &decode_error)) {
            set_db_error(error_message, "Failed to decode exploit file '" + runtime_path + "': " + decode_error);
            return false;
        }

        set_db_error(error_message, "");
        return true;
    }

    // A legacy file that is not a whole number of records cannot be trusted at all; dropping it
    // lets the character's history restart instead of failing every later read and append.
    const std::string drop_message = std::string("SYSERR: ") + __func__ + ": removing exploit file '" + runtime_path
        + "' for " + character_name + ": " + std::to_string(bytes.size()) + " bytes is not a whole number of records.";
    log(drop_message.c_str());
    if (std::remove(runtime_path.c_str()) != 0 && errno != ENOENT) {
        set_db_error(error_message, "Failed to remove malformed exploit file '" + runtime_path + "': " + std::string(strerror(errno)));
        return false;
    }

    set_db_error(error_message, "");
    return true;
}

bool write_exploit_record_for_character(const std::string& root_directory, const std::string& character_name, const exploit_record& record, std::string* error_message)
{
    std::vector<exploit_record> records;
    if (!load_exploit_records_for_character(root_directory, character_name, &records, error_message))
        return false;

    records.insert(records.begin(), record);

    std::string owner_account_name;
    if (!account::find_linked_character_owner_account(root_directory, character_name, &owner_account_name, error_message))
        return false;

    if (!owner_account_name.empty()) {
        if (!account::write_account_exploit_file(root_directory, owner_account_name, character_name, records, error_message))
            return false;

        const std::string runtime_path = account::legacy_exploits_file_path(root_directory, character_name);
        if (std::remove(runtime_path.c_str()) != 0 && errno != ENOENT) {
            set_db_error(error_message, "Failed to retire legacy exploit file '" + runtime_path + "': " + std::string(strerror(errno)));
            return false;
        }

        set_db_error(error_message, "");
        return true;
    }

    std::string existing_history_bytes;
    if (!exploits_json::exploit_records_to_binary(records, &existing_history_bytes, error_message))
        return false;

    const std::string runtime_path = account::legacy_exploits_file_path(root_directory, character_name);
    const std::string temp_path = runtime_path + ".tmp";

    FILE* file = open_secure_temp_output_file(temp_path, error_message);
    if (file == nullptr)
        return false;

    const size_t bytes_written = existing_history_bytes.empty()
        ? 0
        : std::fwrite(existing_history_bytes.data(), sizeof(char), existing_history_bytes.size(), file);
    const int close_result = std::fclose(file);

    if (bytes_written != existing_history_bytes.size() || close_result != 0) {
        std::remove(temp_path.c_str());
        set_db_error(error_message, "Failed to write temporary exploit file '" + temp_path + "'.");
        return false;
    }

    if (std::rename(temp_path.c_str(), runtime_path.c_str()) != 0) {
        std::remove(temp_path.c_str());
        set_db_error(error_message, "Failed to move temporary exploit file into place: " + std::string(strerror(errno)));
        return false;
    }

    set_db_error(error_message, "");
    return true;
}

namespace {

// Weapons built +6 OB and magic. A saved copy of one is, field for field, a plain weapon someone
// cast enchant weapon on, so the two are told apart by number.
const int kWeaponsBuiltWithSixOb[] = { 5039, 5410, 5614 };

bool is_unrecorded_enchant(const objects_json::ObjectRecord& record)
{
    if (!record.enchants.empty() || !IS_SET(record.extra_flags, ITEM_MAGIC))
        return false;
    if (record.affects[0].location != APPLY_OB || record.affects[0].modifier != 6)
        return false;
    for (size_t index = 1; index < record.affects.size(); ++index)
        if (record.affects[index].location != APPLY_NONE)
            return false;
    for (int vnum : kWeaponsBuiltWithSixOb)
        if (record.item_number == vnum)
            return false;
    const int rnum = real_object(record.item_number);
    return rnum >= 0 && obj_proto[rnum].obj_flags.type_flag == ITEM_WEAPON;
}

// The spell leaves ITEM_ANTI_EVIL for a good caster and ITEM_ANTI_GOOD for an evil one. A copy
// carrying both got one of them from its prototype; that one is not the caster's.
int unrecorded_enchant_align(const objects_json::ObjectRecord& record)
{
    int flags = record.extra_flags & (ITEM_ANTI_GOOD | ITEM_ANTI_EVIL);
    if (flags == (ITEM_ANTI_GOOD | ITEM_ANTI_EVIL))
        flags &= ~obj_proto[real_object(record.item_number)].obj_flags.extra_flags;
    if (flags == ITEM_ANTI_EVIL)
        return ENCHANT_ALIGN_GOOD;
    if (flags == ITEM_ANTI_GOOD)
        return ENCHANT_ALIGN_EVIL;
    return ENCHANT_ALIGN_NEUTRAL;
}

int record_old_enchants_in(std::vector<objects_json::ObjectRecord>* records)
{
    int recorded = 0;
    for (objects_json::ObjectRecord& record : *records)
        if (is_unrecorded_enchant(record)) {
            record.enchants.push_back({ ENCHANT_OB, unrecorded_enchant_align(record), 6 });
            recorded++;
        }
    return recorded;
}

// The same for a save still in its binary form; bytes with nothing to record are left as they
// are. The tolerant read: an idle-out save has no follower section (see
// write_linked_character_object_file).
bool record_old_enchants_in_object_bytes(std::string* bytes, std::string* error_message)
{
    objects_json::ObjectSaveData data;
    if (!objects_json::legacy_object_save_data_from_binary(*bytes, &data, nullptr, error_message))
        return false;
    if (record_old_object_enchants(&data) == 0)
        return true;
    return objects_json::object_save_data_to_binary(data, bytes, error_message);
}

} // namespace

/*
 * Before enchants were recorded on objects (obj_data::enchants), an enchant weapon cast was only
 * what it left on the weapon: ITEM_MAGIC and +6 OB as the one affect. This gives each such weapon
 * in a save from that time its record, once: load_object_save_bytes_for_character calls it for an
 * object file still at OBJECTS_SCHEMA_VERSION_UNRECORDED_ENCHANTS, and every save from then on is
 * written at OBJECTS_SCHEMA_VERSION, where nothing is guessed. It reads only the saved copy and
 * that its number is a weapon, so it gives the same answer whenever the character first returns.
 * Returns how many it recorded.
 */
int record_old_object_enchants(objects_json::ObjectSaveData* data)
{
    int recorded = record_old_enchants_in(&data->objects);
    for (objects_json::FollowerData& follower : data->followers)
        recorded += record_old_enchants_in(&follower.objects);
    return recorded;
}

bool load_object_save_bytes_for_character(const std::string& root_directory, const std::string& character_name, std::string* bytes, std::string* error_message)
{
    if (bytes == nullptr) {
        set_db_error(error_message, "Object-save output buffer must not be null.");
        return false;
    }

    std::string owner_account_name;
    if (!account::find_linked_character_owner_account(root_directory, character_name, &owner_account_name, error_message))
        return false;

    if (!owner_account_name.empty()) {
        int schema_version = objects_json::OBJECTS_SCHEMA_VERSION;
        if (account::read_account_object_file(root_directory, owner_account_name, character_name, bytes, error_message, &schema_version)) {
            if (schema_version == objects_json::OBJECTS_SCHEMA_VERSION_UNRECORDED_ENCHANTS)
                return record_old_enchants_in_object_bytes(bytes, error_message);
            return true;
        }

        const std::string read_error = error_message ? *error_message : "";
        bool account_object_exists = false;
        std::string inspect_error;
        if (!account::inspect_account_object_file(root_directory, owner_account_name, character_name, &account_object_exists, &inspect_error)) {
            set_db_error(error_message, inspect_error);
            return false;
        }
        if (account_object_exists) {
            set_db_error(error_message, read_error);
            return false;
        }
    }

    const std::string runtime_path = account::legacy_object_file_path(root_directory, character_name);
    FILE* runtime_file = std::fopen(runtime_path.c_str(), "rb");
    if (runtime_file != nullptr) {
        std::fclose(runtime_file);
        if (!read_binary_file_contents(runtime_path, bytes, error_message))
            return false;
        // A bare .obj says nothing of when it was written, and the next save is written as
        // recorded. One that will not parse is handed on as it is, for Crash_load to judge.
        std::string recorded_bytes = *bytes;
        if (record_old_enchants_in_object_bytes(&recorded_bytes, nullptr))
            *bytes = std::move(recorded_bytes);
        return true;
    }

    if (errno != ENOENT) {
        set_db_error(error_message, "Failed to open object file '" + runtime_path + "': " + std::string(strerror(errno)));
        return false;
    }

    bytes->clear();
    set_db_error(error_message, "");
    return true;
}

namespace {

// Where add_exploit_record() sends finished records; nullptr means write_exploits().
ExploitRecordWriterFn exploit_record_writer_override = nullptr;

void persist_exploit_record(char_data& recipient, const exploit_record& record)
{
    if (exploit_record_writer_override != nullptr) {
        exploit_record_writer_override(recipient, record);
        return;
    }

    // write_exploits() takes a mutable pointer; a copy keeps `record` read-only whatever it does.
    exploit_record record_copy = record;
    write_exploits(&recipient, &record_copy);
}

} // namespace

void set_exploit_record_writer_for_testing(ExploitRecordWriterFn writer)
{
    exploit_record_writer_override = writer;
}

void add_exploit_record(int recordtype, char_data* victim, int iIntParam,
    const char* chParam)
{
    struct char_data* killer;
    struct exploit_record exploitrec {};
    int iFirstDeath = 0;
    long ct;
    char* tmstr;

    if (IS_NPC(victim) || (GET_LEVEL(victim) >= LEVEL_IMMORT))
        return;

    /* get time as a string */
    ct = time(0);
    tmstr = (char*)asctime(localtime(&ct));
    *(tmstr + strlen(tmstr) - 1) = '\0';
    snprintf(exploitrec.chtime, sizeof(exploitrec.chtime), "%s", tmstr);

    // It's a PK record
    switch (recordtype) {
    case EXPLOIT_PK: {
        std::set<char_data*> seen_chars;
        for (killer = combat_list; killer; killer = killer->next_fighting) {
            if (killer->specials.fighting == victim) {
                char_data* cur_killer = killer;
                if (IS_NPC(killer)) {
                    if (killer->master && (MOB_FLAGGED(killer, MOB_PET) || MOB_FLAGGED(killer, MOB_ORC_FRIEND))) {
                        cur_killer = killer->master;
                    }
                }

                // If we have a killer and he's unique, add it to the exploits.
                if (cur_killer && !IS_NPC(cur_killer) && seen_chars.insert(cur_killer).second) {
                    // only trophies for chars
                    // A fresh record per trophy, so no bytes of an earlier one carry over.
                    exploit_record trophy {};
                    trophy.type = EXPLOIT_PK;
                    snprintf(trophy.chtime, sizeof(trophy.chtime), "%s", tmstr);
                    trophy.lVictimID = GET_IDNUM(victim);
                    snprintf(trophy.chVictimName, sizeof(trophy.chVictimName), "%s", GET_NAME(victim));
                    trophy.iVictimLevel = GET_LEVEL(victim);
                    trophy.iKillerLevel = GET_LEVEL(cur_killer);

                    // player to write to, structure
                    persist_exploit_record(*cur_killer, trophy);
                }
            }
        }
    } break;

    case EXPLOIT_DEATH: {
        std::set<char_data*> seen_chars;
        for (killer = combat_list; killer; killer = killer->next_fighting) {
            if (killer->specials.fighting == victim) {
                char_data* cur_killer = killer;
                if (IS_NPC(killer)) {
                    if (killer->master && (MOB_FLAGGED(killer, MOB_PET) || MOB_FLAGGED(killer, MOB_ORC_FRIEND))) {
                        cur_killer = killer->master;
                    }
                }

                // If we have a killer and he's unique, add it to the exploits.
                if (cur_killer && !IS_NPC(cur_killer) && seen_chars.insert(cur_killer).second) {
                    // only trophies for chars
                    // A fresh record per entry, so a shorter name leaves no tail of a longer one.
                    exploit_record death_entry {};
                    death_entry.type = EXPLOIT_DEATH;
                    snprintf(death_entry.chtime, sizeof(death_entry.chtime), "%s", tmstr);
                    death_entry.lVictimID = GET_IDNUM(cur_killer);
                    // killed by..
                    snprintf(death_entry.chVictimName, sizeof(death_entry.chVictimName), "%s", GET_NAME(cur_killer));
                    death_entry.iVictimLevel = GET_LEVEL(victim);
                    death_entry.iKillerLevel = GET_LEVEL(cur_killer);
                    // used to indicate separators between subsequent deaths.
                    if (iFirstDeath == 0) {
                        death_entry.iIntParam = 1;
                        iFirstDeath++;
                    } else {
                        death_entry.iIntParam = 0;
                    }

                    // player to write to, structure
                    persist_exploit_record(*victim, death_entry);
                }
            }
        }
    } break;

    case EXPLOIT_LEVEL:
        exploitrec.iIntParam = iIntParam;
        exploitrec.type = EXPLOIT_LEVEL;
        persist_exploit_record(*victim, exploitrec);
        break;

    case EXPLOIT_BIRTH:
        exploitrec.type = EXPLOIT_BIRTH;
        persist_exploit_record(*victim, exploitrec);
        break;

    case EXPLOIT_STAT:
        exploitrec.type = EXPLOIT_STAT;
        snprintf(exploitrec.chVictimName, sizeof(exploitrec.chVictimName), "%s", chParam);
        exploitrec.iIntParam = iIntParam;
        persist_exploit_record(*victim, exploitrec);
        break;

    case EXPLOIT_MOBDEATH:
        exploitrec.type = EXPLOIT_MOBDEATH;
        snprintf(exploitrec.chVictimName, sizeof(exploitrec.chVictimName), "%s", chParam);
        exploitrec.iVictimLevel = GET_LEVEL(victim);
        exploitrec.iIntParam = iIntParam;
        persist_exploit_record(*victim, exploitrec);
        break;

    case EXPLOIT_RETIRED:
        exploitrec.type = EXPLOIT_RETIRED;
        persist_exploit_record(*victim, exploitrec);
        break;

    case EXPLOIT_ACHIEVEMENT:
        exploitrec.type = EXPLOIT_ACHIEVEMENT;
        snprintf(exploitrec.chVictimName, sizeof(exploitrec.chVictimName), "%s", chParam);
        persist_exploit_record(*victim, exploitrec);
        break;

    case EXPLOIT_NOTE:
        exploitrec.type = EXPLOIT_NOTE;
        snprintf(exploitrec.chVictimName, sizeof(exploitrec.chVictimName), "%s", chParam);
        persist_exploit_record(*victim, exploitrec);
        break;

    case EXPLOIT_POISON:
        exploitrec.type = EXPLOIT_POISON;
        persist_exploit_record(*victim, exploitrec);
        break;

    case EXPLOIT_REGEN_DEATH:
        exploitrec.type = EXPLOIT_REGEN_DEATH;
        persist_exploit_record(*victim, exploitrec);
        break;
    }
    return;
}

int delete_exploits_file(const char* name)
{
    char filename[70];
    char tname[60];
    char* tmpchar;
    char temp[100];
    strcpy(tname, name);
    for (tmpchar = tname; *tmpchar; tmpchar++)
        *tmpchar = ascii::to_lower(*tmpchar);

    switch (ascii::to_lower(*tname)) {
    case 'a':
    case 'b':
    case 'c':
    case 'd':
    case 'e':
        sprintf(filename, "exploits/A-E/%s.exploits", tname);
        break;
    case 'f':
    case 'g':
    case 'h':
    case 'i':
    case 'j':
        sprintf(filename, "exploits/F-J/%s.exploits", tname);
        break;
    case 'k':
    case 'l':
    case 'm':
    case 'n':
    case 'o':
        sprintf(filename, "exploits/K-O/%s.exploits", tname);
        break;
    case 'p':
    case 'q':
    case 'r':
    case 's':
    case 't':
        sprintf(filename, "exploits/P-T/%s.exploits", tname);
        break;
    case 'u':
    case 'v':
    case 'w':
    case 'x':
    case 'y':
    case 'z':
        sprintf(filename, "exploits/U-Z/%s.exploits", tname);
        break;
    default:
        sprintf(filename, "exploits/ZZZ/%s.exploits", tname);
        break;
    }
    sprintf(temp, "Deleting trophy file: %s", tname);
    mudlog(temp, NRM, LEVEL_IMMORT, TRUE);

    // no checks, because file might not even exist
    if (unlink(filename) < 0) {
        //   if (errno != ENOENT) { /* if it fails, NOT because of no file */
        //      sprintf(buf1, "SYSERR: deleting exploit file %s (2)", filename);
        //      perror(buf1);
        //   }
    }

    return (1);
}

// A rename of a character whose files live in account storage, resolved but not yet carried out.
// The legacy path below deletes the character's file and lets the next save recreate it under the
// new name; for an account-native character that delete destroys the only copy, and account.json
// goes on naming a file that is no longer there -- the roster then shows the row as "[ ?? ???]" and
// it can never be played again.
//
// Deciding and doing are separate steps because one thing has to happen BETWEEN them: the namechange
// exploit record. write_exploits refuses to write for a character its own account no longer lists,
// and committing the rename rewrites account.json to the new name while GET_NAME(ch) is still the
// old one -- so a record written after the commit is silently dropped.
struct account_native_rename {
    bool applies = false;
    std::string owner_account_name;
    std::string old_name;
    std::string new_character_path;
};

// A refusal is both logged (for the syslog) and reported back in words, because the only caller that
// can reach a rename is `wizset <victim> name <newname>`, which has an immortal waiting on an answer.
static void set_rename_error(std::string* error_message, const std::string& message)
{
    if (error_message != nullptr)
        *error_message = message;
}

// Returns false only when the rename should be ABANDONED. A character that is not account-native is
// not this function's business and reports success with plan->applies left false. Nothing on disk
// has moved when this returns, either way.
static bool plan_account_native_rename(const struct char_data* ch, int player_i, const char* newname,
    account_native_rename* plan, std::string* error_message)
{
    *plan = account_native_rename();
    if (!has_suffix(player_table[player_i].ch_file, ".character.json"))
        return true;

    plan->old_name = GET_NAME(ch);
    if (!account::is_valid_account_name(newname)) {
        sprintf(buf, "rename_char: refusing to rename account-native character %s to %s: the account layer rejects that name",
            plan->old_name.c_str(), newname);
        log(buf);
        set_rename_error(error_message, "the account layer will not accept that name.");
        return false;
    }

    std::string account_error;
    if (!account::find_linked_character_owner_account(".", plan->old_name, &plan->owner_account_name, &account_error)) {
        sprintf(buf, "rename_char: refusing to rename %s: linked ownership could not be resolved: %s",
            plan->old_name.c_str(), account_error.c_str());
        log(buf);
        set_rename_error(error_message, "the owning account could not be resolved: " + account_error);
        return false;
    }

    if (plan->owner_account_name.empty()) {
        sprintf(buf, "rename_char: refusing to rename %s: stored in account storage but no account claims it",
            plan->old_name.c_str());
        log(buf);
        set_rename_error(error_message, "the character is in account storage but no account claims it.");
        return false;
    }

    plan->new_character_path = account::account_character_player_path(".", plan->owner_account_name,
        account::normalize_account_name(newname));

    // Checked here, before any file moves, because every other writer of ch_file goes through
    // update_player_index_entry_from_store, which REFUSES an over-length path rather than truncating
    // it. Truncating instead would drop the ".character.json" suffix the live save path tests for,
    // and populate_player_index_entry_from_store rebuilds this same path at boot and exit(1)s when
    // it does not fit -- one rename would be enough to stop the server booting at all.
    if (plan->new_character_path.size() >= sizeof(player_table[player_i].ch_file)) {
        sprintf(buf, "rename_char: refusing to rename %s to %s: the account-native path is %zu bytes; player index limit is %zu",
            plan->old_name.c_str(), newname, plan->new_character_path.size(),
            sizeof(player_table[player_i].ch_file) - 1);
        log(buf);
        set_rename_error(error_message, "that name makes the stored path too long for the player index. A shorter name will fit.");
        return false;
    }

    plan->applies = true;
    return true;
}

// Moves the character, object and exploits files, rewrites account.json, and repoints the player
// index at the new path. Returns false when the rename could not be carried out.
static bool commit_account_native_rename(int player_i, const char* newname,
    const account_native_rename& plan, std::string* error_message)
{
    std::string rename_error;
    if (!account::admin_rename_linked_character(".", plan.owner_account_name, plan.old_name, newname,
            time(0), nullptr, &rename_error)) {
        sprintf(buf, "rename_char: could not rename %s to %s in account %s: %s",
            plan.old_name.c_str(), newname, plan.owner_account_name.c_str(), rename_error.c_str());
        log(buf);
        set_rename_error(error_message, "the account layer could not carry it out: " + rename_error);
        return false;
    }

    // The player index must follow the files, or the next save resolves the old path. Planning
    // already refused a path that would not fit, so this cannot truncate.
    std::snprintf(player_table[player_i].ch_file, sizeof(player_table[player_i].ch_file), "%s",
        plan.new_character_path.c_str());
    return true;
}

int rename_char(struct char_data* ch, char* newname, std::string* error_message)
{
    char namebuf[64], *c, new_exploit_file[64], old_exploit_file[64];
    int player_i, i;

    // Split one condition per refusal: the caller is an immortal typing `wizset ... name ...`, and
    // "it did not work" without a reason is what sent them to the syslog to guess.
    set_rename_error(error_message, "");
    if (!*newname || !ch) {
        set_rename_error(error_message, "no new name was given.");
        return -1;
    }
    if (find_player_in_table(newname, -1) != -1) {
        set_rename_error(error_message, "that name is already taken.");
        return -1;
    }
    if (!Crash_get_filename(GET_NAME(ch), buf)) {
        set_rename_error(error_message, "that character's object file could not be resolved.");
        return -1;
    }
    if ((player_i = find_name(GET_NAME(ch))) < 0) {
        set_rename_error(error_message, "that character is not in the player index.");
        return -1;
    }

    // Account-native characters are renamed through the account layer, which moves the three files
    // and rewrites account.json together. A refusal here aborts the rename entirely rather than
    // falling through to the legacy path, whose rm would destroy the character. Nothing has moved
    // yet -- only the decision has been made.
    account_native_rename account_rename;
    if (!plan_account_native_rename(ch, player_i, newname, &account_rename, error_message))
        return -1;

    /* note this in exploits, i hate the ! on NOTE, so we use ACHIEVEMENT */
    // Written while the account still lists the OLD name, because write_exploits refuses to write
    // for a character its account does not claim -- and the commit below rewrites account.json to
    // the new name while GET_NAME(ch) is still the old one. The commit then moves the exploits file
    // along with the character, so the record follows it to the new name. A commit that fails after
    // this point leaves the record behind under the old name, which is the honest outcome: the
    // namechange was attempted, and both the attempt and the failure are logged.
    sprintf(namebuf, "Name: %s->%s", GET_NAME(ch), newname);
    vmudlog(BRF, "%s namechanged: now known as %s.", GET_NAME(ch), newname);
    add_exploit_record(EXPLOIT_ACHIEVEMENT, ch, 0, namebuf);

    const bool renamed_in_account_storage = account_rename.applies;
    if (renamed_in_account_storage && !commit_account_native_rename(player_i, newname, account_rename, error_message))
        return -1;

    if (!renamed_in_account_storage) {
        /* remove their char file */
        sprintf(namebuf, "rm %s", buf);
        system(namebuf);
    }

    /* make the name file-ready */
    for (c = newname; *c; ++c) {
        const char plain_character = unaccent(*c);
        *c = ascii::to_lower(plain_character);
    }

    if (!renamed_in_account_storage) {
        /* get the name of the new exploit file */
        get_char_directory(newname, namebuf);
        sprintf(new_exploit_file, "exploits%s%s.exploits", namebuf, newname);

        /* get the name of the old exploit file */
        get_char_directory(GET_NAME(ch), namebuf);
        strcpy(buf, GET_NAME(ch));
        for (c = buf; *c; ++c) {
            const char plain_character = unaccent(*c);
            *c = ascii::to_lower(plain_character);
        }

        sprintf(old_exploit_file, "exploits%s%s.exploits", namebuf, buf);

        /* now move the exploits */
        sprintf(buf, "mv %s %s", old_exploit_file, new_exploit_file);
        system(buf);

        /* now remove their ch_file */
        sprintf(namebuf, "rm %s", player_table[player_i].ch_file);
        system(namebuf);
    }
    // else: admin_rename_linked_character already moved the character, object and exploits files
    // and rewrote account.json, and ch_file has been repointed at the new path. Falling through to
    // the legacy steps here is exactly the bug this guard exists to prevent.

    /* release the buffers in the player table and in their personal
     * char_data structure */
    RELEASE(player_table[player_i].name);
    RELEASE(ch->player.name);

    i = strlen(newname);
    /* make new buffers for the length of the new name */
    CREATE(player_table[player_i].name, char, i + 1);
    CREATE(ch->player.name, char, i + 1);

    /* first letter uppercase */
    *newname = ascii::to_upper(*newname);
    /* assign and terminate */
    strncpy(player_table[player_i].name, newname, i);
    player_table[player_i].name[i] = 0;

    strncpy(ch->player.name, newname, i);
    ch->player.name[i] = 0;

    return 1;
}
