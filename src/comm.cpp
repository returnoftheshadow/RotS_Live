/* ************************************************************************
 *   File: comm.c                                        Part of CircleMUD *
 *  Usage: Communication, socket handling, main(), central game loop       *
 *                                                                         *
 *  All rights reserved.  See license.doc for complete information.        *
 *                                                                         *
 *  Copyright (C) 1993 by the Trustees of the Johns Hopkins University     *
 *  CircleMUD is based on DikuMUD, Copyright (C) 1990, 1991.               *
 ************************************************************************ */

#include <algorithm>
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>

#include "platdef.h"
#include <signal.h>
#include <string.h>

#include "act_move.h"
#include "big_brother.h"
#include "char_utils.h"
#include "color.h"
#include "comm.h"
#include "connection_entry_policy.h"
#include "crash_report.h"
#include "db.h"
#include "freed_watch.h"
#include "game_boot_options.h"
#include "game_heartbeat.h"
#include "game_run_settings.h"
#include "game_time_text.h"
#include "handler.h"
#include "interpre.h"
#include "limits.h"
#include "log_once.h"
#include "mob_progs/banker.h"
#include "note_writing.h"
#include "perf_monitor.h"
#include "prompt_marker.h"
#include "protocol.h"
#include "rots_net.h"
#include "script.h"
#include "server_log.h"
#include "signal_requests.h"
#include "signals.h"
#include "spells.h"
#include "standard_classes.h"
#include "structs.h"
#include "utils.h"
#include "warrior_spec_handlers.h"
#include "weather.h"
#include "zone.h"

#include <charconv>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <iomanip>
#include <limits>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#define MAX_HOSTNAME 256
#define OPT_USEC 250000 /* time delay corresponding to 4 passes/sec */
#define DFLT_PORT 1024
#define MAX_PLAYERS 255
#define MAX_DESCRIPTORS_AVAILABLE 256

// select() waits on every player connection and the listening socket in one fd_set.
static_assert(MAX_PLAYERS + 1 <= FD_SETSIZE, "an fd_set cannot hold every connection and the listener");

/* externs */
extern int restrict;
extern int mini_mud;
extern int new_mud;
extern int no_rent_check;
extern char* DFLT_DIR;
extern int mortal_start_room[];
extern struct room_data world; /* In db.c */
extern struct char_data* character_list; /* In db.c */
extern struct index_data* mob_index;
extern int top_of_mobt;
extern int top_of_world; /* In db.c */
extern struct time_info_data time_info; /* In db.c */
extern struct char_data* waiting_list; /* in db.cpp */
extern char help[];
extern unsigned long stat_ticks_passed;
extern unsigned long stat_mortals_counter;
extern unsigned long stat_immortals_counter;
// Zenith's adjustment to show stats (whitie/darkie)
extern unsigned long stat_whitie_counter;
extern unsigned long stat_darkie_counter;
extern unsigned long stat_whitie_legend_counter;
extern unsigned long stat_darkie_legend_counter;
extern int get_percent_absorb(const char_data* character);

/* local globals */
struct descriptor_data *descriptor_list = 0, *next_to_process = 0;
struct txt_block* bufpool = 0; /* pool of large output buffers */
int buf_largecount; /* # of large buffers which exist */
int buf_overflows; /* # of overflows of output */
int buf_switches; /* # of switches from small to large buf */
int circle_shutdown = 0; /* clean shutdown */
int circle_reboot = 0; /* reboot the game after a shutdown */
int no_specials = 0; /* Suppress ass. of special routines */
int last_desc = 0; /* last unique num assigned to a desc. */
SocketType mother_desc = 0; /* file desc of the mother connection */
SocketType maxdesc; /* highest desc num used */
int avail_descs; /* max descriptors available */
int tics = 0; /* for extern checkpointing */
int has_proxy; /* Game expects to be proxied */

int iCommands = 0;

struct txt_block* txt_block_pool = 0;
int txt_block_counter = 0;

extern int nameserver_is_slow; /* see config.c */
extern char* GREETINGS;

int process_output(struct descriptor_data* t);
int isbanned(char* hostname);

namespace {

// Parses a TCP port (> 1024) from text into *port.
// Bug: checks only isdigit(*text) and parsed_port <= 1024, so trailing non-digits are
// accepted and values exceeding sh_int overflow on cast.
bool parse_port_value(const char* text, sh_int* port, std::string* error_message)
{
    if (text == nullptr || *text == '\0') {
        if (error_message)
            *error_message = "Port argument expected after option -p.";
        return false;
    }

    if (!isdigit(*text)) {
        if (error_message)
            *error_message = "Illegal port #";
        return false;
    }

    const int parsed_port = atoi(text);
    if (parsed_port <= 1024) {
        if (error_message)
            *error_message = "Illegal port #";
        return false;
    }

    *port = static_cast<sh_int>(parsed_port);
    return true;
}

// The long option that sets the random seed, written after its leading "--".
constexpr std::string_view RANDOM_SEED_OPTION = "random-seed";

} // namespace

bool parse_random_seed_value(
    std::string_view text, unsigned int& out_seed, std::string* out_error_message)
{
    if (text.empty()) {
        if (out_error_message) {
            *out_error_message = "Random seed expected after option --random-seed.";
        }
        return false;
    }

    unsigned int parsed_seed = 0;
    const char* const text_end = text.data() + text.size();
    const std::from_chars_result parse_result = std::from_chars(text.data(), text_end, parsed_seed);
    // Characters after the digits make the value illegal even when the digits overflow.
    if (parse_result.ptr != text_end || parse_result.ec == std::errc::invalid_argument) {
        if (out_error_message) {
            *out_error_message
                = "Illegal random seed " + std::string(text) + "; use a whole number with no sign.";
        }
        return false;
    }
    if (parse_result.ec == std::errc::result_out_of_range) {
        if (out_error_message) {
            *out_error_message = "Random seed " + std::string(text)
                + " is too large; the largest is "
                + std::to_string(std::numeric_limits<unsigned int>::max()) + ".";
        }
        return false;
    }

    out_seed = parsed_seed;
    return true;
}

namespace {

// Whether text ends in '\n' or '\r'; false when it is empty.
bool ends_with_newline(std::string_view text)
{
    return !text.empty() && ISNEWL(text.back());
}

// Resolves peer_address into descriptor->host via reverse DNS (unless nameserver_is_slow),
// falling back to dotted-quad IPv4.
void populate_descriptor_host(descriptor_data* descriptor, uint32_t peer_address)
{
    char resolved_host[MAX_HOSTNAME + 1];

    if (nameserver_is_slow || !rots_net::resolve_host_name(peer_address, resolved_host, sizeof(resolved_host))) {
        const int i = peer_address;
        sprintf(descriptor->host, "%d.%d.%d.%d", (i & 0x000000FF), (i & 0x0000FF00) >> 8,
            (i & 0x00FF0000) >> 16, (i & 0xFF000000) >> 24);
        if (!nameserver_is_slow) {
            char lookup_failure[96];
            snprintf(lookup_failure, sizeof(lookup_failure),
                "Host name lookup failed for %s; using the numeric address.", descriptor->host);
            log(lookup_failure);
        }
        return;
    }

    strncpy(descriptor->host, resolved_host, 49);
    *(descriptor->host + 49) = '\0';
}

// Negotiates telnet/MSDP protocols and sends GREETINGS plus the account email prompt.
// Returns 1 on success, -1 on fatal output error.
int send_initial_login_output(descriptor_data* descriptor)
{
    ProtocolNegotiate(descriptor);
    SEND_TO_Q(GREETINGS, descriptor);
    SEND_TO_Q("Account email: ", descriptor);
    if (*(descriptor->output) && process_output(descriptor) < 0)
        return -1;
    return 1;
}

// Returns true (and logs) if descriptor->host has a BAN_ALL site ban.
bool reject_banned_descriptor_host(descriptor_data* descriptor)
{
    if (descriptor == nullptr || isbanned(descriptor->host) != BAN_ALL)
        return false;

    if (strcmp(descriptor->host, "shrout.org")) {
        sprintf(buf2, "Connection attempt denied from [%s]", descriptor->host);
        mudlog(buf2, NRM, LEVEL_GOD, TRUE);
    }

    return true;
}

// Reads any remaining bytes of the 4-byte proxy peer IP header, resolves the host,
// checks bans, and sends initial login output. Returns 1 when ready, 0 on EAGAIN, -1 on error.
int finish_proxy_header_if_ready(descriptor_data* descriptor)
{
    if (descriptor == nullptr || !descriptor->waiting_for_proxy_header)
        return 1;

    char* buffer = reinterpret_cast<char*>(&descriptor->proxy_peer_address);
    while (descriptor->proxy_peer_bytes_read < sizeof(descriptor->proxy_peer_address)) {
        const rots_net::ssize_type bytes_read = rots_net::read_socket(descriptor->descriptor,
            buffer + descriptor->proxy_peer_bytes_read,
            sizeof(descriptor->proxy_peer_address) - descriptor->proxy_peer_bytes_read);
        if (bytes_read > 0) {
            descriptor->proxy_peer_bytes_read += static_cast<byte>(bytes_read);
            continue;
        }

        if (bytes_read == 0) {
            log("EOF encountered while reading proxy header.");
            return -1;
        }

        const int read_error = rots_net::last_error();
        if (rots_net::error_is_would_block(read_error))
            return 0;

        write_error_to_server_log("reading proxy header");
        return -1;
    }

    populate_descriptor_host(descriptor, descriptor->proxy_peer_address);
    if (reject_banned_descriptor_host(descriptor))
        return -1;
    descriptor->waiting_for_proxy_header = false;
    return send_initial_login_output(descriptor);
}

} // namespace

/* functions in this file */
int get_from_q(struct txt_q* queue, char* dest);
void game_loop(SocketType s, const GameRunSettings& settings);
SocketType init_socket(sh_int port);
SocketType pnew_connection(SocketType s);
void check_pre_login_idle(); /* below, in this file */
SocketType pnew_descriptor(SocketType s);
int process_output(struct descriptor_data* t);
int process_input(struct descriptor_data* t);
void close_sockets(SocketType s);
void flush_queues(struct descriptor_data* d);
int perform_subst(struct descriptor_data* t, char* orig, char* subst);
void complete_delay(struct char_data* ch);
void stat_update();

bool parse_startup_options(int argc, char** argv, StartupOptions* options, std::string* error_message)
{
    if (options == nullptr)
        return false;

    StartupOptions parsed_options {};
    parsed_options.port = DFLT_PORT;
    parsed_options.dir = DFLT_DIR;
    parsed_options.mini_mud = false;
    parsed_options.new_mud = false;
    parsed_options.no_rent_check = false;
    parsed_options.restrict_game = false;
    parsed_options.no_specials = false;
    parsed_options.has_proxy = false;

    bool port_specified = false;
    int pos = 1;

    while ((pos < argc) && (*(argv[pos]) == '-')) {
        switch (*(argv[pos] + 1)) {
        case 'd':
            if (*(argv[pos] + 2))
                parsed_options.dir = argv[pos] + 2;
            else if (++pos < argc)
                parsed_options.dir = argv[pos];
            else {
                if (error_message)
                    *error_message = "Directory arg expected after option -d.";
                return false;
            }
            break;
        case 'm':
            parsed_options.mini_mud = true;
            parsed_options.no_rent_check = true;
            break;
        case 'n':
            parsed_options.new_mud = true;
            parsed_options.no_rent_check = true;
            break;
        case 'q':
            parsed_options.no_rent_check = true;
            break;
        case 'r':
            parsed_options.restrict_game = true;
            break;
        case 's':
            parsed_options.no_specials = true;
            break;
        case 'p': {
            const char* port_text = nullptr;
            if (*(argv[pos] + 2))
                port_text = argv[pos] + 2;
            else if (++pos < argc)
                port_text = argv[pos];
            else {
                if (error_message)
                    *error_message = "Port argument expected after option -p.";
                return false;
            }

            if (!parse_port_value(port_text, &parsed_options.port, error_message))
                return false;
            port_specified = true;
            break;
        }
        case 'x':
            parsed_options.has_proxy = true;
            break;
        case '-': {
            // A long option, written --name value or --name=value.
            const std::string_view long_option(argv[pos] + 2);
            const std::size_t equals_position = long_option.find('=');
            const std::string_view option_name = long_option.substr(0, equals_position);
            if (option_name != RANDOM_SEED_OPTION) {
                if (error_message) {
                    *error_message = "SYSERR: Unknown option --" + std::string(option_name)
                        + " in argument string.";
                }
                return false;
            }

            std::string_view seed_text;
            if (equals_position != std::string_view::npos) {
                seed_text = long_option.substr(equals_position + 1);
            } else if (++pos < argc) {
                seed_text = argv[pos];
            }

            unsigned int random_seed = 0;
            if (!parse_random_seed_value(seed_text, random_seed, error_message)) {
                return false;
            }
            parsed_options.random_seed = random_seed;
            break;
        }
        default:
            if (error_message) {
                char local_buf[128];
                sprintf(local_buf, "SYSERR: Unknown option -%c in argument string.", *(argv[pos] + 1));
                *error_message = local_buf;
            }
            return false;
        }
        pos++;
    }

    if (pos < argc) {
        if (port_specified) {
            if (error_message)
                *error_message = "Unexpected extra argument after startup options.";
            return false;
        }
        if (!parse_port_value(argv[pos], &parsed_options.port, error_message))
            return false;
        pos++;
    }

    if (pos < argc) {
        if (error_message)
            *error_message = "Unexpected extra argument after startup options.";
        return false;
    }

    *options = parsed_options;
    return true;
}

void seed_random_numbers(
    std::optional<unsigned int> requested_seed, RandomSeedSource& draw_fresh_seed)
{
    if (requested_seed.has_value()) {
        std::srand(*requested_seed);
        const std::string message = "Random numbers seeded with "
            + std::to_string(*requested_seed) + " from --random-seed.";
        log(message.c_str());
        return;
    }

    const unsigned int fresh_seed = draw_fresh_seed();
    std::srand(fresh_seed);
    const std::string message = "Random numbers seeded with " + std::to_string(fresh_seed)
        + "; start with --random-seed " + std::to_string(fresh_seed) + " to repeat them.";
    log(message.c_str());
}

unsigned int draw_clock_seed()
{
    // Folding the high half into the low half keeps both the fast-changing nanoseconds and the
    // date in the 32 bits std::srand takes.
    const std::chrono::system_clock::time_point now = std::chrono::system_clock::now();
    const std::chrono::system_clock::duration since_epoch = now.time_since_epoch();
    const std::chrono::nanoseconds nanoseconds_since_epoch
        = std::chrono::duration_cast<std::chrono::nanoseconds>(since_epoch);
    const std::uint64_t nanoseconds = static_cast<std::uint64_t>(nanoseconds_since_epoch.count());
    static_assert(std::numeric_limits<unsigned int>::digits >= 32, "the folded seed must fit");
    return static_cast<std::uint32_t>(nanoseconds ^ (nanoseconds >> 32));
}

/* extern fcnts */
void boot_db(void);
void string_add(struct descriptor_data* d, char* str);
void show_string(struct descriptor_data* d, char* input);
int isbanned(char* hostname);
void* virt_program_number(int number);
void* virt_obj_program_number(int number);
void replace_aliases(const char_data* ch, char* line);

// int gethostname(char *, int);

namespace {

// Returns true for connection states whose input is a secret (password or reset code)
// that must not be echoed to snoops.
bool is_secret_input_state(int connection_state)
{
    switch (connection_state) {
    case CON_PWDNRM:
    case CON_PWDGET:
    case CON_PWDCNF:
    case CON_PWDNQO:
    case CON_PWDNEW:
    case CON_PWDNCNF:
    case CON_ACCTPWD:
    case CON_ACCTNEWPWD:
    case CON_ACCTNEWPWDCNF:
    case CON_ACCTRESETOLD:
    case CON_ACCTRESETNEW:
    case CON_ACCTRESETCNF:
    case CON_ACCTLEGPWD:
    case CON_ACCTVERIFY:
    case CON_DELCNF1:
    case CON_ACCTDELCNF1:
    case CON_ACCTFORGOTCODE:
    case CON_ACCTFORGOTNEW:
    case CON_ACCTFORGOTCNF:
        return true;
    default:
        return false;
    }
}

} // namespace

ACMD(do_cast);
SPECIAL(intelligent);
char* wait_wheel[8] = { "\r|\r", "\r\\\r", "\r-\r", "\r/\r", "\r|\r", "\r\\\r", "\r-\r", "\r/\r" };

void sigsegv_handler(int sig)
{
    const bool has_second_thread = background_log_thread_runs();
    if (has_second_thread) {
        // The restart script waits for this program to end. The limit leaves as much time for the
        // report as finish_background_log_in_signal_handler() takes for the log.
        limit_crash_time(std::chrono::seconds(10));
        finish_background_log_in_signal_handler();
    }

    crash_report::write(sig);
    if (has_second_thread) {
        // exit() frees memory, which would wait for ever if the crash was inside malloc(): with a
        // second thread, malloc() takes a lock that this thread then still holds.
        std::_Exit(1);
    }
    exit(1);
}

/* *********************************************************************
 *  main game loop and related stuff				       *
 ********************************************************************* */

// Characters with a mage specialization currently tracked for Expose Elements cleanup.
// TODO(drelidan):  Move this into a place that makes sense.  We're cooking pasta!
std::vector<char_data*> specialized_mages;

// Opens sockets, boots the world, runs game_loop(), and tears down sockets on exit.
void run_the_game(GameRunSettings settings)
{
    SocketType s;

    void signal_setup(void);

    descriptor_list = NULL;

    log("Signal trapping.");
    signal_setup();

    const int socket_startup_error = rots_net::startup();
    if (socket_startup_error != 0) {
        fprintf(stderr, "Could not start the socket library: error %d\n", socket_startup_error);
        exit(1);
    }

    log("Opening mother connection.");
    mother_desc = s = init_socket(settings.port);

    boot_db();

    // Bug: formats sizeof(char_data) (size_t) with %d.
    sprintf(buf, "The char_data size is %d.", sizeof(char_data));
    log(buf);
    if (boot_option(BOOT_BACKGROUND_LOG) != 0) {
        start_background_log();
    }
    log("Entering game loop.");

    specialized_mages.clear();
    game_loop(s, settings);

    // A stop signal that arrived during the last pass still logs its notice and exits with 0.
    perform_signal_requests(game_signal_steps());

    close_sockets(s);
    rots_net::shutdown();
    // fclose(player_fl);

    if (circle_reboot) {
        log("Rebooting.");
        end_program(52); /* what's so great about HHGTTG, anyhow? */
    }

    log("Normal termination of game.");
}

// Resets Expose Elements state for tracked specialized mages whose target left the room
// or was freed, and drops entries that no longer hold a mage specialization.
void clean_expose_elements()
{
    for (char_iter iter = specialized_mages.begin(); iter != specialized_mages.end();) {
        char_data* mage = *iter;
        if (mage->extra_specialization_data.is_mage_spec()) {
            elemental_spec_data* spec_data = mage->extra_specialization_data.get_mage_spec();
            if (spec_data == NULL) {
                log("SYSERR: clean_expose_elements: a mage specialisation has no expose-elements data");
            } else if (spec_data->exposed_target || spec_data->exposed_target_freed) {
                // The mage has cast 'expose elements' on a target.  If that target is no longer
                // in the room, remove this.  A freed target is in no room: its mark is already
                // cleared, and the search below cannot find it.
                int room_number = mage->in_room;
                const room_data& current_room = world[room_number];

                bool found_target = false;
                for (char_data* person = current_room.people; person;
                     person = person->next_in_room) {
                    if (person == spec_data->exposed_target) {
                        found_target = true;
                        break;
                    }
                }

                if (!found_target) {
                    send_to_char("Your target is no longer vulnerable to your spells.\r\n", mage);
                    spec_data->reset();
                }
            }

            ++iter;
        } else {
            // character no longer has a mage spec - remove them from our tracked list
            iter = specialized_mages.erase(iter);
        }
    }
}

// Registers mage in specialized_mages if not already present (declared in utils.h).
void track_specialized_mage(char_data* mage)
{
    if (!mage)
        return;

    char_iter found_mage = std::find(specialized_mages.begin(), specialized_mages.end(), mage);
    if (found_mage == specialized_mages.end()) {
        specialized_mages.push_back(mage);
    }
}

// Removes mage from specialized_mages (declared in utils.h).
void untrack_specialized_mage(const char_data* mage)
{
    if (!mage)
        return;

    char_iter found_mage = std::remove(specialized_mages.begin(), specialized_mages.end(), mage);
    if (found_mage != specialized_mages.end()) {
        specialized_mages.erase(found_mage);
    }
}

/* Declared in utils.h. */
void forget_freed_exposed_target(const char_data* target)
{
    if (!target) {
        log("SYSERR: forget_freed_exposed_target: no target");
        return;
    }

    for (char_data* mage : specialized_mages) {
        elemental_spec_data* spec_data = mage->extra_specialization_data.get_mage_spec();
        if (spec_data && spec_data->exposed_target == target) {
            spec_data->reset();
            spec_data->exposed_target_freed = true;
        }
    }
}

void add_prompt(char* prompt, const struct char_data* ch, long flag);

char* trim_prompt_blanks(char* prompt)
{
    if (prompt == nullptr) {
        log("SYSERR: trim_prompt_blanks: no prompt");
        return nullptr;
    }
    char* start = prompt;
    if (prompt[0] == ' ') {
        start++;
    }
    // An empty prompt has no last character to look at.
    const size_t prompt_length = strlen(prompt);
    if (prompt_length > 0 && prompt[prompt_length - 1] == ' ') {
        prompt[prompt_length - 1] = '\0';
    }
    return start;
}

// Returns floor(current / maximum * 100), or 0 when current <= 0 or maximum <= 0.
static int get_stat_percent(int current, int maximum)
{
    if (maximum <= 0)
        return 0;
    if (current <= 0)
        return 0;

    const float percent = (static_cast<float>(current) / static_cast<float>(maximum)) * 100.0f;

    return static_cast<int>(percent);
}

// Returns character's current health as an integer percentage (0 if <= 0; unclamped > 100).
int get_health_percent(const char_data* character)
{
    return get_stat_percent(GET_HIT(character), GET_MAX_HIT(character));
}

// Appends an MSDP variable name token (MSDP_VAR <name> MSDP_VAL) to out_payload.
static void append_msdp_table_name(std::string& out_payload, const char* name)
{
    out_payload += static_cast<char>(MSDP_VAR);
    out_payload += name;
    out_payload += static_cast<char>(MSDP_VAL);
}

// Appends an integer MSDP variable key-value pair to out_payload.
static void append_msdp_table_value(std::string& out_payload, const char* name, int value)
{
    append_msdp_table_name(out_payload, name);
    // Room for every digit of an int and its sign.
    char digits[std::numeric_limits<int>::digits10 + 2];
    const std::to_chars_result written = std::to_chars(digits, digits + sizeof(digits), value);
    out_payload.append(digits, written.ptr);
}

// Replaces out_payload with group's GROUP table, keeping the string's storage. A null group gives
// an empty MEMBERS array.
static void build_group_msdp_table(std::string& out_payload, const group_data* group)
{
    out_payload.clear();
    append_msdp_table_name(out_payload, "MEMBERS");
    out_payload += static_cast<char>(MSDP_ARRAY_OPEN);

    if (group != nullptr) {
        for (const_char_iter iter = group->begin(); iter != group->end(); ++iter) {
            const char_data* member = *iter;
            if (member == nullptr)
                continue;

            out_payload += static_cast<char>(MSDP_VAL);
            out_payload += static_cast<char>(MSDP_TABLE_OPEN);
            append_msdp_table_name(out_payload, "NAME");
            MSDPAppendSanitized(out_payload, GET_NAME(member));
            append_msdp_table_value(out_payload, "HEALTH",
                get_stat_percent(GET_HIT(member), GET_MAX_HIT(member)));
            append_msdp_table_value(out_payload, "MANA",
                get_stat_percent(GET_MANA(member), GET_MAX_MANA(member)));
            append_msdp_table_value(out_payload, "MOVEMENT",
                get_stat_percent(GET_MOVE(member), GET_MAX_MOVE(member)));
            out_payload += static_cast<char>(MSDP_TABLE_CLOSE);
        }
    }

    out_payload += static_cast<char>(MSDP_ARRAY_CLOSE);
}

// OPPONENT_HEALTH_MAX while fighting: OPPONENT_HEALTH is a percentage.
constexpr int OPPONENT_HEALTH_MAX_IN_FIGHT = 100;

// character's level in profession at the level cap. Floored at 0, because an Uruk with no mage
// points has a negative mage coefficient.
static int max_profession_level(int profession, const char_data& character)
{
    return std::max(0, utils::get_prof_coof(profession, character) * LEVEL_MAX / 1000);
}

std::array<char, MSDP_CLASS_VALUE_SIZE> msdp_class_value(const char_data& character)
{
    std::array<char, MSDP_CLASS_VALUE_SIZE> value {};
    if (character.profs == nullptr) {
        logMudErrorOnce("a character has no profession data; CLASS is sent empty");
        return value;
    }

    const StandardClass* const standard_class = find_standard_class_matching(character);
    if (standard_class != nullptr) {
        const std::string_view class_name = standard_class->name;
        char* const value_text = value.data();
        const std::size_t value_capacity = value.size() - 1;
        class_name.copy(value_text, value_capacity);
        return value;
    }

    const int warrior_level = max_profession_level(PROF_WARRIOR, character);
    const int ranger_level = max_profession_level(PROF_RANGER, character);
    const int mystic_level = max_profession_level(PROF_CLERIC, character);
    const int mage_level = max_profession_level(PROF_MAGE, character);
    std::snprintf(value.data(), value.size(), "%dw %dr %dt %dm", warrior_level, ranger_level,
        mystic_level, mage_level);
    return value;
}

std::array<char, MSDP_SERVER_TIME_SIZE> msdp_server_time_value(const std::tm& clock_time)
{
    std::array<char, MSDP_SERVER_TIME_SIZE> value {};
    // strftime leaves the buffer unspecified when it fails, so a failure sends an empty value.
    const std::size_t written = std::strftime(value.data(), value.size(), "%H:%M", &clock_time);
    if (written == 0) {
        return {};
    }
    return value;
}

// Refreshes and flushes MSDP variables for all CON_PLYNG player descriptors once per pulse.
void msdp_update()
{
    // Reused for every player's GROUP table. MSDPSetTable copies the text, so nothing keeps it, and
    // building a table allocates only when a group outgrows every earlier one.
    static std::string group_payload;

    // One clock reading serves every player this pulse. Without a local time, SERVER_TIME keeps
    // its last value. The failure goes to standard error, because vmudlog reads the clock too.
    const std::time_t now = std::time(nullptr);
    const std::tm* local_now = nullptr;
    if (now != static_cast<std::time_t>(-1)) {
        local_now = std::localtime(&now);
    }
    std::array<char, MSDP_SERVER_TIME_SIZE> server_time {};
    if (local_now != nullptr) {
        server_time = msdp_server_time_value(*local_now);
    } else {
        logStdErrorOnce("the server's local time is unavailable; SERVER_TIME is not updated");
    }

    for (auto desc = descriptor_list; desc; desc = desc->next) {
        if (!desc->character || IS_NPC(desc->character)) {
            continue;
        }

        // Only publish MSDP state once the player is in the game. At login/menu states
        // load_character() parks the load_room vnum in in_room, which would otherwise
        // index world[] as an rnum and publish an unrelated room.
        if (desc->connected != CON_PLYNG) {
            continue;
        }

        if (!desc->pProtocol) {
            continue;
        }

        if (desc->character->in_room < 0 || desc->character->in_room > top_of_world) {
            continue;
        }

        // Skip computing character values while unsent; the next sendable pulse recomputes them.
        if (!MSDPCanSendCharacterValues(desc)) {
            MSDPNoteInGamePulse(desc);
            MSDPUpdate(desc);
            continue;
        }

        MSDPSetString(desc, eMSDP_CHARACTER_NAME, GET_NAME(desc->character));
        if (local_now != nullptr) {
            MSDPSetString(desc, eMSDP_SERVER_TIME, server_time.data());
        }
        MSDPSetNumber(desc, eMSDP_ALIGNMENT, GET_ALIGNMENT(desc->character));
        const int experience = GET_EXP(desc->character);
        const int level_start_experience = xp_to_level(GET_LEVEL(desc->character));
        const int next_level_experience = xp_to_level(GET_LEVEL(desc->character) + 1);
        MSDPSetNumber(desc, eMSDP_EXPERIENCE, experience);
        MSDPSetNumber(desc, eMSDP_EXPERIENCE_MAX, next_level_experience);
        MSDPSetNumber(desc, eMSDP_EXPERIENCE_TNL, next_level_experience - experience);
        MSDPSetNumber(
            desc, eMSDP_EXPERIENCE_TNL_MAX, next_level_experience - level_start_experience);
        MSDPSetNumber(desc, eMSDP_HEALTH, GET_HIT(desc->character));
        MSDPSetNumber(desc, eMSDP_HEALTH_MAX, GET_MAX_HIT(desc->character));

        msdp_room_refresh(desc, *desc->character);
        MSDPSetNumber(desc, eMSDP_LEVEL, GET_LEVEL(desc->character));
        MSDPSetNumber(desc, eMSDP_MANA, GET_MANA(desc->character));
        MSDPSetNumber(desc, eMSDP_MANA_MAX, GET_MAX_MANA(desc->character));
        MSDPSetNumber(desc, eMSDP_MOVEMENT, GET_MOVE(desc->character));
        MSDPSetNumber(desc, eMSDP_MOVEMENT_MAX, GET_MAX_MOVE(desc->character));
        MSDPSetNumber(desc, eMSDP_MONEY, GET_GOLD(desc->character));
        MSDPSetString(desc, eMSDP_RACE, pc_races[utils::get_race(*desc->character)]);
        MSDPSetNumber(desc, eMSDP_STR, GET_STR(desc->character));
        MSDPSetNumber(desc, eMSDP_INT, GET_INT(desc->character));
        MSDPSetNumber(desc, eMSDP_WILL, GET_WILL(desc->character));
        MSDPSetNumber(desc, eMSDP_DEX, GET_DEX(desc->character));
        MSDPSetNumber(desc, eMSDP_CON, GET_CON(desc->character));
        MSDPSetNumber(desc, eMSDP_LEA, GET_LEA(desc->character));
        MSDPSetNumber(desc, eMSDP_STR_PERM, GET_STR_BASE(desc->character));
        MSDPSetNumber(desc, eMSDP_INT_PERM, GET_INT_BASE(desc->character));
        MSDPSetNumber(desc, eMSDP_WIL_PERM, GET_WILL_BASE(desc->character));
        MSDPSetNumber(desc, eMSDP_DEX_PERM, GET_DEX_BASE(desc->character));
        MSDPSetNumber(desc, eMSDP_CON_PERM, GET_CON_BASE(desc->character));
        MSDPSetNumber(desc, eMSDP_LEA_PERM, GET_LEA_BASE(desc->character));
        MSDPSetNumber(desc, eMSDP_WIMPY, WIMP_LEVEL(desc->character));
        MSDPSetNumber(desc, eMSDP_PRACTICE, SPELLS_TO_LEARN(desc->character));
        const std::array<char, MSDP_CLASS_VALUE_SIZE> class_value
            = msdp_class_value(*desc->character);
        MSDPSetString(desc, eMSDP_CLASS, class_value.data());
        MSDPSetNumber(desc, eMSDP_SPELL_SAVE, GET_SAVE(desc->character));

        player_spec::battle_mage_handler battle_mage_handler(desc->character);
        MSDPSetNumber(
            desc, eMSDP_SPELL_PEN,
            battle_mage_handler.get_bonus_spell_pen(desc->character->points.get_spell_pen()));
        MSDPSetNumber(
            desc, eMSDP_SPELL_POWER,
            battle_mage_handler.get_bonus_spell_power(desc->character->points.get_spell_power()));

        MSDPSetNumber(desc, eMSDP_ARMOUR_ABS, get_percent_absorb(desc->character));
        MSDPSetNumber(desc, eMSDP_OFFENSIVE_BONUS, get_real_OB(desc->character));
        MSDPSetNumber(desc, eMSDP_PARRY, get_real_parry(desc->character));
        MSDPSetNumber(desc, eMSDP_DODGE, get_real_dodge(desc->character));
        MSDPSetNumber(desc, eMSDP_ATTACK_SPEED, utils::get_energy_regen(*desc->character) / 5);

        extern char* tactics[];
        MSDPSetString(desc, eMSDP_TACTIC, tactics[GET_TACTICS(desc->character) - 1]);

        extern const char* specialize_name[];
        game_types::player_specs spec = utils::get_specialization(*desc->character);
        MSDPSetString(desc, eMSDP_SPECIALIZATION,
            (spec >= game_types::PS_None && spec < game_types::PS_Count) ? specialize_name[spec]
                                                                         : "nothing");

        MSDPSetNumber(desc, eMSDP_PERCEPTION, GET_PERCEPTION(desc->character));
        MSDPSetNumber(desc, eMSDP_WILLPOWER, GET_WILLPOWER(desc->character));
        MSDPSetNumber(desc, eMSDP_SKILL_ENCUMBRANCE, utils::get_encumbrance(*desc->character));
        MSDPSetNumber(desc, eMSDP_MOVEMENT_ENCUMBRANCE,
            utils::get_leg_encumbrance(*desc->character));
        MSDPSetNumber(desc, eMSDP_CARRIED_WEIGHT, IS_CARRYING_W(desc->character));

        MSDPSetNumber(desc, eMSDP_WARRIOR_LEVEL, GET_PROF_LEVEL(PROF_WARRIOR, desc->character));
        MSDPSetNumber(
            desc, eMSDP_WARRIOR_LEVEL_MAX, max_profession_level(PROF_WARRIOR, *desc->character));
        MSDPSetNumber(desc, eMSDP_RANGER_LEVEL, GET_PROF_LEVEL(PROF_RANGER, desc->character));
        MSDPSetNumber(desc, eMSDP_RANGER_LEVEL_MAX, max_profession_level(PROF_RANGER, *desc->character));
        MSDPSetNumber(desc, eMSDP_MYSTIC_LEVEL, GET_PROF_LEVEL(PROF_CLERIC, desc->character));
        MSDPSetNumber(desc, eMSDP_MYSTIC_LEVEL_MAX, max_profession_level(PROF_CLERIC, *desc->character));
        MSDPSetNumber(desc, eMSDP_MAGE_LEVEL, GET_PROF_LEVEL(PROF_MAGE, desc->character));
        MSDPSetNumber(desc, eMSDP_MAGE_LEVEL_MAX, max_profession_level(PROF_MAGE, *desc->character));
        MSDPSetNumber(desc, eMSDP_HEALTH_REGENERATION, (int)hit_gain(desc->character));
        MSDPSetNumber(desc, eMSDP_STAMINA_REGENERATION, (int)mana_gain(desc->character));
        MSDPSetNumber(desc, eMSDP_MOVEMENT_REGENERATION, (int)move_gain(desc->character));

        MSDPSetString(desc, eMSDP_WEATHER, msdp_weather_value(desc->character));
        MSDPSetString(desc, eMSDP_WORLD_TIME, game_time_text::hour_text().c_str());

        auto opponent = desc->character->specials.fighting;
        if (opponent) {
            MSDPSetNumber(desc, eMSDP_OPPONENT_HEALTH, get_health_percent(opponent));
            MSDPSetNumber(desc, eMSDP_OPPONENT_HEALTH_MAX, OPPONENT_HEALTH_MAX_IN_FIGHT);
            if (utils::is_npc(*opponent)) {
                MSDPSetString(desc, eMSDP_OPPONENT_NAME, GET_NAME(opponent));
                MSDPSetString(desc, eMSDP_OPPONENT_LEVEL,
                              std::to_string(GET_LEVEL(opponent)).c_str());
                const std::array<char, MOB_AGE_MESSAGE_SIZE> age_message
                    = mob_age_message(opponent);
                MSDPSetString(desc, eMSDP_OPPONENT_AGE, age_message.data());
            } else {
                MSDPSetString(desc, eMSDP_OPPONENT_NAME, pc_star_types[utils::get_race(*opponent)]);
                MSDPSetString(desc, eMSDP_OPPONENT_LEVEL, "???");
                MSDPSetString(desc, eMSDP_OPPONENT_AGE, "");
            }
        } else {
            MSDPSetNumber(desc, eMSDP_OPPONENT_HEALTH, 0);
            MSDPSetNumber(desc, eMSDP_OPPONENT_HEALTH_MAX, 0);
            MSDPSetString(desc, eMSDP_OPPONENT_NAME, "");
            MSDPSetString(desc, eMSDP_OPPONENT_LEVEL, "");
            MSDPSetString(desc, eMSDP_OPPONENT_AGE, "");
        }

        MSDPSetNumber(desc, eMSDP_SPIRIT, GET_SPIRIT(desc->character));
        build_group_msdp_table(group_payload, desc->character->group);
        MSDPSetTable(desc, eMSDP_GROUP, group_payload);

        MSDPNoteInGamePulse(desc);
        MSDPUpdate(desc);
    }
}

// Closes connections outside the game that have sent nothing for 15 minutes. Having a character does
// not mean being in the game: a connection gets one with its first line at the login prompt.
void check_pre_login_idle()
{
    constexpr int PRE_LOGIN_IDLE_MINUTES = 15;
    const std::string notice = "\n\rNo input for " + std::to_string(PRE_LOGIN_IDLE_MINUTES)
        + " minutes. Closing the connection.\n\r";
    descriptor_data *point, *next_point;

    for (point = descriptor_list; point; point = next_point) {
        next_point = point->next;

        if (point->connected == CON_PLYNG || point->connected == CON_LINKLS) {
            continue; // check_idling() covers players in the game.
        }

        if (time(0) - point->last_input_time > PRE_LOGIN_IDLE_MINUTES * 60) {
            // Tried once: a connection that cannot take it is closed all the same.
            write_to_descriptor(point->descriptor, notice.c_str());
            close_socket(point);
        }
    }
}

/*
** Close connections whose current state carried an absolute deadline. Distinct from
** check_pre_login_idle(), which measures idleness from last input -- a deadline here is fixed when
** the state is entered, so typing at a prompt cannot extend it.
*/
void check_state_deadlines(time_t now)
{
    descriptor_data *point, *next_point;

    for (point = descriptor_list; point; point = next_point) {
        next_point = point->next;

        if (point->state_deadline == 0 || now < point->state_deadline)
            continue;

        point->state_deadline = 0;

        // The three forgot-password states are all bounded by the code's own expiry, so name the
        // real reason rather than a generic timeout.
        if (point->connected == CON_ACCTFORGOTCODE || point->connected == CON_ACCTFORGOTNEW
            || point->connected == CON_ACCTFORGOTCNF) {
            // account_character_name carries the plaintext reset code through these states and
            // account_password the new one being typed. Every nanny() exit scrubs both; a close
            // fired from here has to as well, or the secrets outlive the flow on the descriptor.
            *point->account_character_name = '\0';
            *point->account_password = '\0';
            SEND_TO_Q("\n\rThat reset code has expired.\n\r", point);
        } else
            SEND_TO_Q("\n\rTimed out.\n\r", point);

        STATE(point) = CON_CLOSE;
    }
}

/* Sets how many connections the game may hold, from the listening socket <s> and the
 * system's limit. */
static void set_connection_limits(SocketType s)
{
    maxdesc = s;

#if defined(OPEN_MAX)
    avail_descs = OPEN_MAX - 8;
#elif defined(USE_TABLE_SIZE)
    {
        char buf[100];
        int retval;

        retval = setdtablesize(64);
        if (retval == -1)
            log("SYSERR: unable to set table size");
        else {
            sprintf(buf, "%s %d\n", "dtablesize set to: ", retval);
            log(buf);
        }
        avail_descs = getdtablesize() - 8;
    }
#else
    avail_descs = MAX_DESCRIPTORS_AVAILABLE;
#endif

    avail_descs = std::min(avail_descs, MAX_PLAYERS);
}

/* Fills the three sets with the connections that can be read, can be written, or have failed
 * (<s> is in <input_set> when someone is connecting), then sleeps out the rest of the pulse that
 * began at <pulse_start> and moves <pulse_start> to the start of the next one. Returns false if
 * the connections could not be checked, which ends the game loop. */
static bool wait_for_next_pulse(SocketType s, int signal_mask,
    std::chrono::steady_clock::time_point& pulse_start, fd_set& input_set, fd_set& output_set,
    fd_set& exception_set)
{
    // The real time each pass of the loop is given.
    constexpr std::chrono::microseconds PULSE_LENGTH(OPT_USEC);
    struct timeval null_time;
    struct descriptor_data* point;

    null_time.tv_sec = 0;
    null_time.tv_usec = 0;

    FD_ZERO(&input_set);
    FD_ZERO(&output_set);
    FD_ZERO(&exception_set);
    FD_SET(s, &input_set);
    for (point = descriptor_list; point; point = point->next)
        if (point->descriptor) {
            FD_SET(point->descriptor, &input_set);
            FD_SET(point->descriptor, &exception_set);
            FD_SET(point->descriptor, &output_set);
        }

    /* check out the time: sleep off whatever this pass's work left of its budget */
    const std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
    const std::chrono::steady_clock::duration time_spent = now - pulse_start;
    std::chrono::steady_clock::duration time_left = PULSE_LENGTH - time_spent;
    if (time_left < std::chrono::steady_clock::duration::zero()) {
        time_left = std::chrono::steady_clock::duration::zero();
    }
    pulse_start = now + time_left;

    sigsetmask(signal_mask);

    if (select(maxdesc + 1, &input_set, &output_set, &exception_set, &null_time) < 0) {
        const int select_error = rots_net::last_error();
        if (!rots_net::error_is_interrupted(select_error)) {
            write_error_to_server_log("Select poll");
            return false;
        }
    }

    // Cut short, within STOP_POLL_INTERVAL, only by a stop that reaches the process during
    // the wait: SIGINT, which the mask lets through, or any stop that another thread receives,
    // the harness's input thread or the background log's. With neither, the mask holds SIGTERM and
    // SIGHUP back through the wait, and those are acted on below, within one pulse.
    sleep_unless_stop_requested(time_left);

    // Delivers the signals the mask held back, then acts on every signal recorded since the
    // last pass, while no connection is half-processed.
    sigsetmask(0);
    perform_signal_requests(game_signal_steps());

    return true;
}

/* Accepts a new connection on the listening socket <s>, if someone is connecting. */
static void accept_new_connection(SocketType s, const fd_set& input_set)
{
    if (FD_ISSET(s, &input_set)) {
        if (pnew_descriptor(s) == 0)
        {
            write_error_to_server_log("Pnew connection");
        }
    }
}

/* Closes every connection the system reports has failed, and takes it out of <input_set> and
 * <output_set>. */
static void close_failed_connections(fd_set& input_set, fd_set& output_set,
    const fd_set& exception_set)
{
    struct descriptor_data *point, *next_point;

    for (point = descriptor_list; point; point = next_point) {
        next_point = point->next;
        if (point->descriptor) {
            if (FD_ISSET(point->descriptor, &exception_set)) {
                FD_CLR(point->descriptor, &input_set);
                FD_CLR(point->descriptor, &output_set);
                close_socket(point, FALSE);
            }
        }
    }
}

/* Reads what each player has sent into their input queue. Nothing they typed runs yet. */
static void read_typed_input(const fd_set& input_set)
{
    struct descriptor_data *point, *next_point;

    for (point = descriptor_list; point; point = next_point) {
        next_point = point->next;
        if (point->descriptor) {
            if (FD_ISSET(point->descriptor, &input_set)) {
                if (process_input(point) < 0) {
                    close_socket(point, FALSE);
                }
            }
        }
    }
}

// Whether the lines typed on connection go to a text its character is writing. An immortal inside a
// mob has only the text itself to tell: the number of PLR_WRITING is MOB_NOBASH on a mob.
static bool is_writing(const descriptor_data& connection)
{
    if (IS_NPC(connection.character)) {
        return connection.str != nullptr;
    }
    return PLR_FLAGGED(connection.character, PLR_WRITING);
}

/* Runs one typed line per connection: a command in the game, or an answer to the login menus.
 * A character still waiting on a delayed action keeps their input queued. A line typed at the
 * account email prompt is offered to <entry_policy> before the login menus read it. */
static void run_typed_commands(ConnectionEntryPolicy& entry_policy)
{
    char comm[MAX_INPUT_LENGTH];
    struct descriptor_data* point;
    char tmpflag;

    for (point = descriptor_list; point; point = next_to_process) {
        next_to_process = point->next;
        if (point->descriptor) {
            stop_ignoring_input_after_burst(*point);
            if (point->character)
                tmpflag = (!IS_AFFECTED(point->character, AFF_WAITING));
            else
                tmpflag = 1;

            if (tmpflag && (get_from_q(&point->input, comm))) {
                perf_begin_command();
                if (point->character && !IS_NPC(point->character) && point->connected == CON_PLYNG && point->character->specials.was_in_room != NOWHERE) {
                    if (point->character->in_room != NOWHERE) {
                        char_from_room(point->character);
                    }

                    char_to_room(point->character, point->character->specials.was_in_room);
                    point->character->specials.was_in_room = NOWHERE;
                    act("$n has returned.", TRUE, point->character, 0, 0, TO_ROOM);
                    point->character->specials.timer = 0;
                }
                if (point->character && IS_AFFECTED(point->character, AFF_WAITWHEEL)) {
                    point->character->delay.wait_value = 1;
                    point->character->specials.timer = 0;
                }
                if (point->character && is_writing(*point)) {
                    // PLR_WRITING is saved with a player; after a fresh load no text is being
                    // edited, so clear it.
                    if (!point->str)
                        REMOVE_BIT(PLR_FLAGS(point->character), PLR_MAILING | PLR_WRITING);
                    else
                        string_add(point, comm);
                }

                point->prompt_mode = 1;
                if (!point->connected) {
                    if (point->showstr_point) {
                        show_string(point, comm);
                    } else {
                        if (!is_writing(*point)) {
                            replace_aliases(point->character, comm);
                            command_interpreter(point->character, comm, 0);
                        }
                    }
                } else {
                    bool entered_directly = false;
                    if (STATE(point) == CON_NME) {
                        entered_directly = entry_policy.try_enter(*point, comm);
                    }
                    if (!entered_directly) {
                        nanny(point, comm);
                    }
                }
                // The line may have freed its character or closed its connection.
                perf_end_command();
            }
        }
    }
}

/* Sends each connection the output buffered for it this pulse. */
static void send_buffered_output(const fd_set& output_set)
{
    struct descriptor_data *point, *next_point;

    for (point = descriptor_list; point; point = next_point) {
        next_point = point->next;
        if (point->descriptor) {
            if (*(point->output)) {
                if (FD_ISSET(point->descriptor, &output_set)) {
                    int output_result = process_output(point);
                    if (output_result < 0) {
                        close_socket(point, FALSE);
                    } else if (output_result > 0) {
                        point->prompt_mode = 1;
                    } else {
                        // EAGAIN left output buffered: clear prompt_mode so the unbuffered
                        // prompt cannot overtake it.
                        point->prompt_mode = 0;
                    }
                } else {
                    // Socket not writable and output is still buffered: clear prompt_mode so
                    // the unbuffered prompt cannot overtake it.
                    point->prompt_mode = 0;
                }
            }
        }
    }
}

/* Closes the connections that are finished, such as a player who quit. */
static void close_finished_connections()
{
    struct descriptor_data* point;

    for (point = descriptor_list; point; point = next_to_process) {
        next_to_process = point->next;
        if (point->descriptor) {
            if (STATE(point) == CON_CLOSE) {
                close_socket(point, FALSE);
            }
        }
    }
}

// Room for the longest prompt send_prompts() builds, its end-of-prompt marker and a terminating
// NUL: the prompt buffer holds MAX_INPUT_LENGTH bytes, its own NUL included.
constexpr std::size_t PROMPT_BYTES_CAPACITY = MAX_INPUT_LENGTH + PROMPT_END_MARKER_MAX_LENGTH;

// Writes a prompt and the client's end-of-prompt marker in one write, using out_prompt_bytes as
// the buffer. A prompt too long for it goes out without its marker. Returns
// write_to_descriptor()'s result for the whole write.
static int write_prompt_with_marker(const descriptor_data* connection,
    char (&out_prompt_bytes)[PROMPT_BYTES_CAPACITY], const char* prompt_text)
{
    std::string_view marker;
    // Only a descriptor a unit fixture built by hand has no protocol.
    const protocol_t* protocol = connection->pProtocol;
    if (protocol != nullptr) {
        EorAgreement eor = EorAgreement::Refused;
        if (protocol->eor_enabled) {
            eor = EorAgreement::Agreed;
        }

        GoAhead go_ahead = GoAhead::Sent;
        if (protocol->sga_enabled) {
            go_ahead = GoAhead::Suppressed;
        }

        marker = prompt_end_marker(eor, go_ahead);
    }

    const std::string_view prompt_view(prompt_text);
    const bool composed = compose_prompt_with_marker(
        prompt_view, marker, out_prompt_bytes, sizeof(out_prompt_bytes));
    if (!composed) {
        vmudlog(NRM,
            "%s: descriptor %d: a %zu-byte prompt overflows its %zu-byte buffer; sent unmarked.",
            __func__, connection->descriptor, prompt_view.size(), sizeof(out_prompt_bytes));
        return write_to_descriptor(connection->descriptor, prompt_text);
    }

    return write_to_descriptor(connection->descriptor, out_prompt_bytes);
}

/* Sends a prompt to each connection that has been sent something this pulse. */
static void send_prompts()
{
    char prompt[MAX_INPUT_LENGTH];
    char* pptr;
    struct descriptor_data* point;
    int tmp;
    char disp, tmpflag;
    // The prompt and its marker for the write in progress, reused across descriptors.
    char prompt_bytes[PROMPT_BYTES_CAPACITY];

    for (point = descriptor_list; point; point = point->next)
        if (point->prompt_mode && point->descriptor) {
            if (point->character) {
                tmp = is_writing(*point);
            } else {
                tmp = !(point->connected);
            }
            if (tmp) {
                /* write_to_descriptor() returns 0 on a full successful
                   write, -2 on EAGAIN (nothing written), -1 fatal --
                   only a real 0 leaves a bare prompt dangling on the
                   wire that later needs its leading break. */
                if (write_prompt_with_marker(point, prompt_bytes, "] ") == 0) {
                    point->bare_prompt_pending = true;
                }
            } else if (!point->connected) {
                if (point->showstr_point) {
                    if (write_prompt_with_marker(point, prompt_bytes,
                            "*** Press return to continue, q to quit ***")
                        == 0) {
                        point->bare_prompt_pending = true;
                    }
                } else {
                    struct char_data* opponent;
                    struct char_data* tank;

                    pptr = prompt;

                    // Bug: sprintf(prompt, "%s ...", prompt, ...) below passes overlapping
                    // source and destination buffers (undefined behavior).
                    if (GET_INVIS_LEV(point->character)) {
                        sprintf(prompt, "i%d", GET_INVIS_LEV(point->character));
                        disp = FALSE;
                    } else
                        prompt[0] = 0;

                    if (IS_RIDING(point->character))
                        sprintf(prompt, "%s R", prompt);

                    if (PRF_FLAGGED(point->character, PRF_ADVANCED_PROMPT)) {
                        sprintf(prompt, "%s [", prompt);
                        add_prompt(prompt, point->character, PROMPT_ADVANCED);
                        /* what is being shaped, as the normal prompt shows it */
                        if (PRF_FLAGGED(point->character, PRF_DISPTEXT)) {
                            strcat(prompt, " ");
                            add_prompt(prompt, point->character, PRF_DISPTEXT);
                        }
                    } else if (((GET_HIT(point->character) < GET_MAX_HIT(point->character)) || point->character->specials.fighting) && PRF_FLAGGED(point->character, PRF_PROMPT)) {
                        sprintf(prompt, "%s HP:", prompt);
                    }

                    opponent = point->character->specials.fighting;

                    if (!PRF_FLAGGED(point->character, PRF_ADVANCED_PROMPT)) {
                        add_prompt(prompt, point->character,
                            PRF_FLAGGED(point->character, PRF_DISPTEXT)      ? PRF_DISPTEXT
                                : !PRF_FLAGGED(point->character, PRF_PROMPT) ? 0
                                                                             : PROMPT_ALL);
                    }

                    if (opponent && IS_MENTAL(opponent)) {
                        sprintf(prompt, "%s Mind:", prompt);
                        add_prompt(prompt, point->character, PROMPT_STAT);
                    }

                    if (IS_RIDING(point->character))
                        add_prompt(prompt, point->character->mount_data.mount, PROMPT_MOVE);

                    if (GET_RACE(point->character) == RACE_BEORNING) {
                        affected_type* maul_buff = affected_by_spell(point->character, SKILL_MAUL);
                        if (maul_buff && maul_buff->location == APPLY_MAUL) {
                            sprintf(prompt, "%s Maul:", prompt);
                            add_prompt(prompt, point->character, PROMPT_MAUL);
                        }
                    }

                    const obj_data* quiver = point->character->equipment[WEAR_BACK];
                    if (quiver && quiver->is_quiver()) {
                        sprintf(prompt, "%s A:(", prompt);
                        add_prompt(prompt, point->character, PROMPT_ARROWS);
                    }

                    if (point->character->specials.position == POSITION_FIGHTING) {
                        if (opponent) {
                            if (opponent->specials.fighting != point->character) {
                                tank = opponent->specials.fighting;
                                if (tank) {
                                    sprintf(prompt, "%s, %s:", prompt,
                                        PERS(tank, point->character, FALSE, FALSE));
                                    add_prompt(prompt, tank,
                                        (IS_MENTAL(opponent)) ? PROMPT_STAT
                                                              : PROMPT_HIT);
                                }
                            }
                            sprintf(prompt, "%s, %s:", prompt,
                                PERS(opponent, point->character, FALSE, FALSE));

                            add_prompt(prompt, opponent,
                                (IS_MENTAL(point->character))
                                    ? PROMPT_STAT
                                    : (IS_SHADOW(opponent) ? PROMPT_STAT : PROMPT_HIT));
                        }
                    }

                    pptr = trim_prompt_blanks(prompt);

                    disp = TRUE;
                    if (point->character->specials.position == POSITION_SHAPING)
                        strcat(prompt, "]");
                    else
                        strcat(prompt, ">");

                    if (point->character)
                        tmpflag = !IS_AFFECTED(point->character, AFF_WAITWHEEL);
                    else
                        tmpflag = 1;
                    if (tmpflag) {
                        if (write_prompt_with_marker(point, prompt_bytes, pptr) == 0) {
                            point->bare_prompt_pending = true;
                        }
                    }
                }
            }
            point->prompt_mode = 0;
        }
}

/* Saves every player in the game before a shutdown or reboot. */
static void save_players_before_shutdown()
{
    struct char_data* ch;

    for (ch = character_list; ch; ch = ch->next) {
        if (!IS_NPC(ch) && ch->desc) {
            save_char(ch, NOWHERE, 0);
            Crash_crashsave(ch);
        }
    }
    bank_vaults_write_behind(); /* a vault file a failed write left behind */
}

void game_loop(SocketType s, const GameRunSettings& settings)
{
    // The heartbeat only observes the schedule; settings keeps it alive for the loop.
    GameHeartbeat heartbeat(settings.schedule);
    fd_set input_set, output_set, exception_set;
    // The earliest instant the next pass may start: each pass moves it to the end of its sleep.
    std::chrono::steady_clock::time_point pulse_start = std::chrono::steady_clock::now();

    set_connection_limits(s);

    const int signal_mask = sigmask(SIGUSR1) | sigmask(SIGUSR2) | sigmask(SIGALRM) | sigmask(SIGTERM) | sigmask(SIGURG) | sigmask(SIGXCPU) | sigmask(SIGHUP) | sigmask(SIGSEGV) | sigmask(SIGBUS);

    /* Main loop: one pass is one pulse, and each step runs for everyone before the next. */
    while (!circle_shutdown) {
        if (!wait_for_next_pulse(s, signal_mask, pulse_start, input_set, output_set, exception_set)) {
            return;
        }
        perf_note_wake(pulse_start);
        perf_begin_pulse();
        perf_enter_step(PerfStep::Connections);
        accept_new_connection(s, input_set);
        close_failed_connections(input_set, output_set, exception_set);
        perf_end_step(PerfStep::Connections);
        perf_enter_step(PerfStep::Input);
        read_typed_input(input_set);
        perf_end_step(PerfStep::Input);
        /* Delayed actions that finish this pulse run before anything typed this pulse. */
        perf_enter_step(PerfStep::Delayed);
        process_waiting_list();
        perf_end_step(PerfStep::Delayed);
        perf_enter_step(PerfStep::Commands);
        run_typed_commands(settings.entry_policy);
        perf_end_step(PerfStep::Commands);
        perf_enter_step(PerfStep::Output);
        send_buffered_output(output_set);
        perf_end_step(PerfStep::Output);
        perf_enter_step(PerfStep::Connections);
        close_finished_connections();
        perf_end_step(PerfStep::Connections);
        perf_enter_step(PerfStep::Prompts);
        send_prompts();
        perf_end_step(PerfStep::Prompts);
        heartbeat.run_pass();
        report_background_log();
        perf_end_pulse();

        tics++; /* tics since last checkpoint signal */

        if (circle_shutdown || circle_reboot) {
            save_players_before_shutdown();
            perf_finish(); // After the saves, so nothing here can cost one.
        }
    }
}

/* ******************************************************************
 *  general utility stuff (for local use)			    *
 ****************************************************************** */

// Pops the head line from queue into dest and returns its txt_block to the pool.
// Returns 1 if a line was dequeued, 0 if the queue was empty.
int get_from_q(struct txt_q* queue, char* dest)
{
    struct txt_block* tmp;

    /* Q empty? */
    if (!queue->head)
        return (0);

    tmp = queue->head;
    strcpy(dest, queue->head->text);
    queue->head = queue->head->next;
    --queue->line_count;

    //   RELEASE(tmp->text);
    //   RELEASE(tmp);
    put_to_txt_block_pool(tmp);
    return (1);
}

void write_to_output(const char* txt, struct descriptor_data* t)
{
    int size;

    size = strlen(txt);

    /* if we're in the overflow state already, ignore this */
    if (t->bufptr < 0)
        return;

    /* if we have enough space, just write to buffer and that's it! */
    if (t->bufspace >= size) {
        strcpy(t->output + t->bufptr, txt);
        t->bufspace -= size;
        t->bufptr += size;
    } else {
        // Bug: uses > instead of >=, so the large buffer can be filled to exactly LARGE_BUFSIZE
        // characters, one more than its nominal capacity. CREATE's extra byte per element hides
        // the overflow today; bufspace becomes -1.
        if (t->large_outbuf || ((size + strlen(t->output)) > LARGE_BUFSIZE)) {
            /* we're already using large buffer, or even the large buffer
            in't big enough -- switch to overflow state */
            t->bufptr = -1;
            buf_overflows++;
            return;
        }

        buf_switches++;
        /* if the pool has a buffer in it, grab it */
        if (bufpool) {
            t->large_outbuf = bufpool;
            bufpool = bufpool->next;
        } else { /* else create one */
            CREATE(t->large_outbuf, struct txt_block, 1);
            CREATE(t->large_outbuf->text, char, LARGE_BUFSIZE);
            buf_largecount++;
        }

        strcpy(t->large_outbuf->text, t->output);
        t->output = t->large_outbuf->text;
        strcpy(t->output + strlen(t->output), txt);
        t->bufspace = LARGE_BUFSIZE - 1 - strlen(t->output);
        t->bufptr = strlen(t->output);
    }
}

/* How many more characters write_to_output will take this pulse before it
   switches to the overflow state. */
int output_space_left(const struct descriptor_data* t)
{
    if (t->bufptr < 0)
        return 0;
    if (t->large_outbuf)
        return t->bufspace;
    return LARGE_BUFSIZE - 1 - strlen(t->output);
}

/* Put the output into the overflow state now: the rest of this pulse's
   output is dropped and "**OVERFLOW**" is shown, as when the buffer fills. */
void output_mark_overflow(struct descriptor_data* t)
{
    if (t->bufptr < 0)
        return;
    t->bufptr = -1;
    buf_overflows++;
}

struct txt_block* get_from_txt_block_pool(const char* line)
{
    struct txt_block* pnew;
    int tmp;

    if (txt_block_pool) {
        pnew = txt_block_pool;
        txt_block_pool = pnew->next;
    } else {
        CREATE(pnew, struct txt_block, 1);
        CREATE(pnew->text, char, MAX_INPUT_LENGTH /*strlen(txt) + 1*/);
        txt_block_counter++;
    }
    if (line) {
        tmp = strlen(line);
        if (tmp > MAX_INPUT_LENGTH - 1)
            tmp = MAX_INPUT_LENGTH - 1;
        strncpy(pnew->text, line, tmp);
        pnew->text[tmp] = 0;
    }
    return pnew;
}
void put_to_txt_block_pool(struct txt_block* pold)
{

    pold->next = txt_block_pool;
    txt_block_pool = pold;
}

void write_to_q(char* txt, struct txt_q* queue)
{
    struct txt_block* pnew;

    pnew = get_from_txt_block_pool();

    if (strlen(txt) > 255)
        txt[255] = 0;
    strcpy(pnew->text, txt);

    /* Q empty? */
    if (!queue->head) {
        pnew->next = NULL;
        queue->head = queue->tail = pnew;
    } else {
        queue->tail->next = pnew;
        queue->tail = pnew;
        pnew->next = NULL;
    }
    ++queue->line_count;
}

void clear_queue_after(txt_q& queue, int lines_to_keep)
{
    txt_block** link = &queue.head;
    queue.tail = nullptr;
    for (int line = 0; line < lines_to_keep && *link != nullptr; ++line) {
        queue.tail = *link;
        link = &(*link)->next;
    }
    while (*link != nullptr) {
        txt_block* removed_line = *link;
        *link = removed_line->next;
        put_to_txt_block_pool(removed_line);
        --queue.line_count;
    }
}

void stop_ignoring_input_after_burst(descriptor_data& connection)
{
    if (connection.burst_lines_last_pulse + connection.burst_lines_this_pulse < BURST_LINES_IN_TWO_PULSES) {
        connection.ignoring_burst = false;
    }
    connection.burst_lines_last_pulse = connection.burst_lines_this_pulse;
    connection.burst_lines_this_pulse = 0;
}

// Returns any large_outbuf to bufpool and drains d->input before closing a connection.
void flush_queues(struct descriptor_data* d)
{
    if (d->large_outbuf) {
        d->large_outbuf->next = bufpool;
        bufpool = d->large_outbuf;
        d->large_outbuf = 0;
    }

    while (get_from_q(&d->input, buf2))
        ;
}

/* ******************************************************************
 *  socket handling						    *
 ****************************************************************** */

// Creates, binds, and listens on a non-blocking TCP listening socket for port;
// exits the process on failure.
SocketType init_socket(sh_int port)
{
    SocketType s;
    int opt = 1;
    char hostname[MAX_HOSTNAME + 1];
    struct sockaddr_in sa;
    struct sockaddr* saddr;

    saddr = (struct sockaddr*)&sa;
    memset(saddr, 0, sizeof(struct sockaddr_in));
    if (gethostname(hostname, MAX_HOSTNAME)) {
        perror("gethostname");
        exit(1);
    }

    sa.sin_port = htons(port);
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = 0;

    s = socket(AF_INET, SOCK_STREAM, 0);
    if (!rots_net::is_valid_socket(s)) {
        perror("Init-socket");
        exit(1);
    }

    if (setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (char*)&opt, sizeof(opt)) < 0) {
        perror("setsockopt REUSEADDR");
        exit(1);
    }

    /* #ifdef USE_LINGER */
    {
        struct linger ld;

        ld.l_onoff = 0; // FINGOLFIN changed from 1 on 24th April 2001
        ld.l_linger = 0;
        if (setsockopt(s, SOL_SOCKET, SO_LINGER, (char*)&ld, sizeof(ld)) < 0) {
            perror("setsockopt LINGER");
            exit(1);
        }
    }
    /* #endif */

    if (bind(s, saddr, sizeof(struct sockaddr)) != 0) {
        perror("bind");
        rots_net::close_socket(s);
        system("touch ../.killscript");
        exit(1);
    }

    // set_nonblocking handles its own problems
    rots_net::set_nonblocking(s);

    listen(s, 3);

    return (s);
}

// Accepts a client socket from listening socket s and sets TCP_NODELAY and SO_KEEPALIVE.
// Returns the accepted socket, or 0 on failure.
SocketType pnew_connection(SocketType s)
{
    struct sockaddr_in isa;
    socklen_t i;
    SocketType t;

    i = sizeof(isa);
    t = accept(s, (struct sockaddr*)(&isa), &i);
    if (!rots_net::is_valid_socket(t)) {
        write_error_to_server_log("Accept");
        return (0);
    }

    if (!rots_net::set_tcp_nodelay(t)) {
        write_error_to_server_log("setsockopt TCP_NODELAY");
    }

    if (!rots_net::set_keepalive(t)) {
        write_error_to_server_log("setsockopt KEEPALIVE");
    }

    // SocketType is a 64-bit unsigned handle on 64-bit Windows, so it is widened to print.
    sprintf(buf, "Socket %lld connected.", static_cast<long long>(t));
    mudlog(buf, NRM, LEVEL_IMPL, TRUE);

    return (t);
}

// Accepts a connection on s, checks avail_descs and BAN_ALL, initializes a new
// descriptor_data, and sends the login greeting unless awaiting a proxy header.
// Returns 1 on success, 0 on failure or rejection.
SocketType pnew_descriptor(SocketType s)
{
    SocketType desc;
    struct descriptor_data *pnewd, *point, *next_point;
    socklen_t size;
    int sockets_connected, sockets_playing, i;
    struct sockaddr_in sock;
    extern char* GREETINGS;

    if ((desc = pnew_connection(s)) == 0)
        return (0);

    sockets_connected = sockets_playing = 0;

    for (point = descriptor_list; point; point = next_point) {
        next_point = point->next;
        if (point->descriptor) {
            sockets_connected++;
            if (!point->connected)
                sockets_playing++;
        }
    }

    /*	if ((maxdesc + 1) >= avail_descs) */
    if (sockets_connected >= avail_descs) {
        write_to_descriptor(desc, "Sorry, RotS is full right now... try again later!  :-)\n\r");
        rots_net::close_socket(desc);
        return (0);
    } else if (desc > maxdesc)
        maxdesc = desc;

    CREATE(pnewd, struct descriptor_data, 1);

    /* find info */
    size = sizeof(sock);

    int err = 0;

    rots_net::set_nonblocking(desc);

    // The game is running behind a proxy; defer proxy-header intake to the normal
    // descriptor input path so a short header cannot block the whole server loop.
    if (!has_proxy) {
        err = getpeername(desc, (struct sockaddr*)&sock, &size);

        if (err < 0)
            write_error_to_server_log("getpeername");
    }

    if (err < 0) {
        *pnewd->host = '\0';
    } else if (!has_proxy) {
        populate_descriptor_host(pnewd, sock.sin_addr.s_addr);
    }

    if (!has_proxy && reject_banned_descriptor_host(pnewd)) {
        rots_net::close_socket(desc);
        RELEASE(pnewd);
        return (0);
    }

    /*  Uncomment this if you want pnew connections logged.  It's usually not
    necessary, and just adds a lot of unnecessary bulk to the logs.

   sprintf(buf2, "Pnew connection from [%s]", pnewd->host);
   log(buf2);
*/

    /* init desc data */
    pnewd->descriptor = desc;
    pnewd->connected = CON_NME;
    pnewd->bad_pws = 0;
    pnewd->state_deadline = 0;
    pnewd->proxy_peer_address = 0;
    pnewd->proxy_peer_bytes_read = 0;
    pnewd->waiting_for_proxy_header = has_proxy ? true : false;
    *pnewd->account_name = '\0';
    *pnewd->account_email = '\0';
    *pnewd->account_password = '\0';
    *pnewd->account_character_name = '\0';
    pnewd->roster_sort = 0;
    pnewd->roster_filter = 0;
    pnewd->roster_sort_dirty = false;
    pnewd->pos = -1;
    //   pnewd->wait = 1;
    pnewd->prompt_mode = 0;
    pnewd->bare_prompt_pending = false;
    *pnewd->buf = '\0';
    pnewd->skipping_long_line = false;
    pnewd->str = 0;
    pnewd->str_limit = 0;
    pnewd->showstr_head = 0;
    pnewd->showstr_point = 0;
    *pnewd->last_input = '\0';
    pnewd->output = pnewd->small_outbuf;
    *(pnewd->output) = '\0';
    pnewd->bufspace = SMALL_BUFSIZE - 1;
    pnewd->large_outbuf = NULL;
    pnewd->input.head = NULL;
    pnewd->input.line_count = 0;
    pnewd->ignoring_burst = false;
    pnewd->burst_lines_this_pulse = 0;
    pnewd->burst_lines_last_pulse = 0;
    pnewd->next = descriptor_list;
    pnewd->character = 0;
    pnewd->original = 0;
    pnewd->snoop.snooping = 0;
    pnewd->snoop.snoop_by = 0;
    pnewd->login_time = time(0);
    pnewd->dflags = 0;
    pnewd->last_input_time = pnewd->login_time;
    pnewd->pProtocol = ProtocolCreate();

    if (++last_desc == 1000)
        last_desc = 1;
    //   pnewd->desc_num = last_desc;
    pnewd->desc_num = int(desc);

    /* prepend to list */

    descriptor_data* cur_list = descriptor_list;
    descriptor_list = pnewd;

    if (!pnewd->waiting_for_proxy_header && send_initial_login_output(pnewd) < 0) {
        close_socket(pnewd, FALSE);
        return (0);
    }

    return (1);
}

extern sh_int screen_width; /* config.cpp */

/* Copies source to target, breaking lines longer than screen_width. Writes at most `space` bytes,
   the terminating NUL included, and returns false if all of source did not fit. */
bool append_lines(char* target, const char* source, int* len, size_t space)
{
    register sh_int i, tmp;
    int sourcelen;
    const char* const last = target + space - 1; /* reserved for the NUL */
    bool fitted = true;

    tmp = *len;
    sourcelen = strlen(source);

    for (i = 0; i < sourcelen; i++) {
        if (target >= last) {
            fitted = false;
            break;
        }
        *(target++) = source[i];
        tmp++;
        if (source[i] == '\r')
            tmp = 0;
        if (source[i] == '\n')
            tmp--;
        if (tmp > screen_width) {
            if (last - target < 2) {
                fitted = false;
                break;
            }
            *(target++) = '\n';
            *(target++) = '\r';
            tmp = 0;
        }
    }
    *len = tmp;
    *target = 0;
    return fitted;
}

/* How many characters append_lines adds when it wraps text, for text that
   starts at the beginning of a line. */
int wrap_added_length(const char* text)
{
    int col = 0, added = 0;

    for (; *text; text++) {
        col++;
        if (*text == '\r')
            col = 0;
        if (*text == '\n')
            col--;
        if (col > screen_width) {
            added += 2;
            col = 0;
        }
    }
    return added;
}

char process_output_buffer[LARGE_BUFSIZE + 20];

// Formats and flushes t->output (bare-prompt break, wrapping, Latin-1 unaccenting,
// overflow marker, compact newline, and snoop forwarding).
// Returns 1 when flushed, 0 on EAGAIN deferral, or -1 on fatal write error.
int process_output(struct descriptor_data* t)
{
    char *i = process_output_buffer, *c;
    int wid_count, i_shift;
    // Leave 2 leading bytes to prepend "% " when forwarding to a snooper.
    wid_count = 0;
    // Emit a leading break only when a prior bare prompt is still dangling on the wire
    // (prompt_mode is already 1 for the upcoming prompt and cannot track this).
    if (t->bare_prompt_pending) {
        strcpy(i + 2, "\n\r");
        i_shift = 2;
        t->bare_prompt_pending = false;
    } else
        i_shift = 0;
    bool wrap_cut_short = false;
    if ((t->character) && (IS_SET(PRF_FLAGS(t->character), PRF_WRAP))) {
        /* The wrap breaks make the text longer than the queue it came from; keep it inside the
           buffer, leaving room for the "**OVERFLOW**" and "\n\r" added below. */
        const size_t space = sizeof(process_output_buffer) - (2 + i_shift) - strlen("**OVERFLOW**") - strlen("\n\r");
        wrap_cut_short = !append_lines(i + 2 + i_shift, t->output, &wid_count, space);
    } else
        strcpy(i + 2 + i_shift, t->output);

    /* they don't have latin-1 set. unaccent all of our latin-1 chars */
    if (t->character)
        if (!PRF_FLAGGED(t->character, PRF_LATIN1))
            for (c = i + 2; *c; ++c)
                *c = unaccent(*c);

    if (t->bufptr < 0 || wrap_cut_short)
        strcat(i + 2, "**OVERFLOW**");

    if (!t->connected && !(t->character && !IS_NPC(t->character) && PRF_FLAGGED(t->character, PRF_COMPACT)))
        strcat(i + 2, "\n\r");

    int wtd_result = write_to_descriptor(t->descriptor, i + 2);
    if (wtd_result == -1)
        return -1;
    if (wtd_result == -2) {
        // EAGAIN before any byte went out: leave t->output intact and restore
        // bare_prompt_pending if consumed above so the next pulse retries the whole write.
        if (i_shift == 2)
            t->bare_prompt_pending = true;
        return 0;
    }

    if (t->snoop.snoop_by) {
        i[0] = '%';
        i[1] = ' ';
        SEND_TO_Q(i, t->snoop.snoop_by->desc);
    }

    /* if we were using a large buffer, put the large buffer on the buffer
      pool and switch back to the small one */
    if (t->large_outbuf) {
        t->large_outbuf->next = bufpool;
        bufpool = t->large_outbuf;
        t->large_outbuf = NULL;
        t->output = t->small_outbuf;
    }

    /* reset total bufspace back to that of a small buffer */
    t->bufspace = SMALL_BUFSIZE - 1;
    t->bufptr = 0;
    *(t->output) = '\0';

    return 1;
}

int write_to_descriptor(SocketType desc, const char* txt)
{
    return write_to_descriptor(desc, txt, strlen(txt));
}

int write_to_descriptor(SocketType desc, const char* text, std::size_t length)
{
    std::size_t sofar = 0;
    const std::size_t total = length;
    rots_net::ssize_type thisround;

    // 0 is a closed connection's descriptor (close_socket clears it) and would be stdin.
    if (desc == 0 || !rots_net::is_valid_socket(desc)) {
        return 0;
    }

    try {
        do {
            thisround = rots_net::write_socket(desc, text + sofar, total - sofar);
            if (thisround < 0) {
                const int write_error = rots_net::last_error();
                if (rots_net::error_is_would_block(write_error) && sofar == 0) {
                    // Send buffer full before any byte went out: return -2 so process_output
                    // retries next pulse. Mid-write EAGAIN (sofar > 0) falls through to -1.
                    return -2;
                }
                write_error_to_server_log("Write to socket");
                return (-1);
            }
            sofar += static_cast<std::size_t>(thisround);
        } while (sofar < total);
    } catch (...) {
        vmudlog(NRM, "Exception in write_to_descriptor");
        return -1;
    }

    return (0);
}

void break_spell(struct char_data* ch)
{
    //  if(IS_AFFECTED(ch, AFF_WAITWHEEL)){
    //        printf("breaking spell for %s\n", ch->player.name);
    //    REMOVE_BIT(ch->specials.affected_by, AFF_WAITWHEEL);
    //    REMOVE_BIT(ch->specials.affected_by, AFF_WAITING);
    //    if(ch->desc)
    //      write_to_descriptor(ch->desc->descriptor,"\r");
    ch->delay.wait_value = 0;
    ch->delay.subcmd = -1;

    //     if((ch->delay.cmd == -1) && IS_NPC(ch)){
    //       if(IS_NPC(ch) && mob_index[ch->nr].func){
    //		printf("calling special-return\n");
    // 	(*mob_index[ch->nr].func)
    // 	  (ch, 0, -1, "", 0, &(ch->delay));
    //       }
    //     }
    //     else if(ch->delay.cmd > 0){
    //       //	      printf("gonna interpret, name=%s, delay=%p\n",wait_ch->player.name,
    //       &(wait_ch->delay)); command_interpreter(ch, "", &(ch->delay));
    //     }
    //  }
    //  else{
    // no problem - just couldn't break it
    // send_to_char("Minor problem in break_spell. Please notify imps. :)\n\r",
    //		 ch);
    //  }
}

namespace {

// The longest line that is kept; the rest of a longer one is dropped.
constexpr std::size_t LONGEST_KEPT_LINE = MAX_INPUT_LENGTH - 2;

constexpr std::string_view LINE_ENDINGS = "\r\n";

// The line last_cmds keeps of something typed. A switched immortal's name is the mob's, of any length.
std::string last_command_line(SocketType connection, const char* name, const char* typed)
{
    constexpr int CONNECTION_WIDTH = 3;
    constexpr int NAME_WIDTH = 16;
    std::ostringstream line;
    line << std::setw(CONNECTION_WIDTH) << connection << ' ' << std::left << std::setw(NAME_WIDTH)
         << (name != nullptr ? name : "(null)") << ": " << typed << '\n';
    return line.str();
}

char process_input_tmp[MAX_INPUT_LENGTH + 2];
char process_input_buffer[MAX_INPUT_LENGTH + 60];

// Copies typed to line, which holds MAX_INPUT_LENGTH + 2 characters, as the game keeps it:
// backspaces applied, characters that cannot be shown left out and '$' doubled for act(). Returns
// true when typed is too long and its rest was dropped.
bool copy_typed_line(std::string_view typed, char* line)
{
    std::size_t length = 0;
    for (const char character : typed) {
        if (length >= LONGEST_KEPT_LINE) {
            line[length] = '\0';
            return true;
        }
        if (character == '\b' || static_cast<unsigned char>(character) == 177) {
            if (length > 0 && line[--length] == '$') {
                --length;
            }
        } else if (isascii(unaccent(character)) && isprint(unaccent(character))) {
            line[length] = character;
            if (character == '$') {
                line[++length] = '$';
            }
            ++length;
        }
    }
    line[length] = '\0';
    return false;
}

// Acts on too many lines waiting in t->input. In the game all but the next few are cleared, the
// player is told, and the rest of the burst is ignored. Before the game the connection has to
// close: returns false after telling the player so.
bool limit_waiting_lines(descriptor_data* t)
{
    if (t->connected != CON_PLYNG && t->input.line_count >= MAX_LINES_WAITING_BEFORE_GAME) {
        log(("Too many lines waiting before the game, closing the connection from "
            + std::string(t->host))
                .c_str());
        write_to_descriptor(t->descriptor, "Too many lines waiting. Closing the connection.\n\r");
        return false;
    }
    if (t->input.line_count > MAX_LINES_WAITING_IN_GAME) {
        clear_queue_after(t->input, LINES_KEPT_WHEN_CLEARED);
        t->ignoring_burst = true;
        // The pulse that clears counts as part of the burst, however it was split.
        t->burst_lines_this_pulse = BURST_LINES_IN_TWO_PULSES;
        const std::string notice = "More than " + std::to_string(MAX_LINES_WAITING_IN_GAME)
            + " commands waiting: most cleared. Pause before typing more.\n\r";
        SEND_TO_Q(notice.c_str(), t);
    }
    return true;
}

// Queues typed, one line without its Enter, into t->input with !/^ history in the game, command
// logging and snooping. was_cut says the line filled the buffer before its Enter arrived. Returns
// false when the caller must close the connection: a write error, or too many lines waiting
// before the game.
bool take_typed_line(descriptor_data* t, std::string_view typed, bool was_cut)
{
    char* tmp = process_input_tmp;
    char* buffer = process_input_buffer;
    const bool is_too_long = copy_typed_line(typed, tmp) || was_cut;

    /* is this a blank line? are they casting? end the cast if so */
    if ((*tmp == 0) && (STATE(t) == CON_PLYNG) && IS_AFFECTED(t->character, AFF_WAITWHEEL))
        break_spell(t->character);

    /* they entered a command, no? so we update their last_input_time */
    t->last_input_time = time(0);

    const bool secret_input = is_secret_input_state(t->connected);
    // After too many waiting lines were cleared, the rest of them must not run: a character
    // on a long route is no longer where those steps expect them to be.
    const bool ignored = t->ignoring_burst;
    if (ignored) {
        ++t->burst_lines_this_pulse;
    }
    // Outside the game a line may be a password, even at a prompt that does not ask for one
    // when a client sends its whole login at once.
    const bool uses_history = t->connected == CON_PLYNG && !ignored;
    bool correction_refused = false;

    /* if they input !, then we repeat the last input */
    if (uses_history && *tmp == '!')
        strcpy(tmp, t->last_input);
    else if (uses_history && *tmp == '^') {
        correction_refused = perform_subst(t, t->last_input, tmp) != 0;
        if (!correction_refused) {
            strcpy(t->last_input, tmp);
        }
    } else if (uses_history && *tmp > ' ')
        strcpy(t->last_input, tmp);

    // COMMAND LOG
    if (iCommands == 200) {
        start_last_commands_over();
        iCommands = 0;
    }

    if ((t->connected == CON_PLYNG) && (t->character) && !ignored) {
        write_last_command(last_command_line(t->descriptor, GET_NAME(t->character), tmp));
    }

    if (!ignored) {
        iCommands++;
    }

    if (!correction_refused && !ignored) {
        write_to_q(tmp, &t->input);
        if (!limit_waiting_lines(t)) {
            return false;
        }
    }

    if (t->snoop.snoop_by && !secret_input && !ignored) {
        SEND_TO_Q("% ", t->snoop.snoop_by->desc);
        SEND_TO_Q(tmp, t->snoop.snoop_by->desc);
        SEND_TO_Q("\n\r", t->snoop.snoop_by->desc);
    }

    if (is_too_long) {
        if (t->connected == CON_PLYNG) {
            sprintf(buffer, "Line too long.  Truncated to:\n\r%s\n\r", tmp);
        } else {
            // The line may be a password: do not show it.
            strcpy(buffer, "Line too long.\n\r");
        }
        int trunc_wtd_result = ignored ? 0 : write_to_descriptor(t->descriptor, buffer);
        if (trunc_wtd_result == -1)
            return false;
        /* trunc_wtd_result == -2: momentary EAGAIN on this one-off notice.
           Nothing buffered to preserve here (unlike process_output()'s
           t->output), so just drop the notice and keep processing --
           EAGAIN must not disconnect the player. */
    }
    return true;
}

// Takes text that has just been read: queues each line it finishes, in order, and keeps the
// unfinished one at its end in t->buf. A line too long for t->buf is cut, and dropped up to its
// Enter however much later that arrives. Sets took_line when a line arrived. Returns false when
// the caller must close the connection.
bool take_typed_text(descriptor_data* t, std::string_view text, bool& took_line)
{
    while (!text.empty()) {
        const std::size_t line_end = text.find_first_of(LINE_ENDINGS);
        const bool has_end = line_end != std::string_view::npos;
        if (t->skipping_long_line) {
            if (!has_end) {
                return true;
            }
            t->skipping_long_line = false;
        } else {
            const std::string_view arrived = text.substr(0, line_end);
            const std::size_t waiting_length = strlen(t->buf);
            const std::size_t added_length = std::min(arrived.size(), sizeof(t->buf) - 1 - waiting_length);
            const bool was_cut = added_length < arrived.size();
            memcpy(t->buf + waiting_length, arrived.data(), added_length);
            t->buf[waiting_length + added_length] = '\0';
            if (!has_end && !was_cut) {
                return true;
            }

            took_line = true;
            if (!take_typed_line(t, t->buf, was_cut)) {
                return false;
            }
            t->buf[0] = '\0';
            if (!has_end) {
                t->skipping_long_line = true;
                return true;
            }
        }
        // Blank lines right behind a line go with it.
        text.remove_prefix(std::min(text.find_first_not_of(LINE_ENDINGS, line_end), text.size()));
    }
    return true;
}

} // namespace

// Reads up to 8 chunks from t->descriptor, filters telnet/MSDP negotiation, and queues each
// complete line into t->input as it arrives (take_typed_line()).
// Returns 1 if a line arrived, even one that was refused or ignored, 0 if none was finished yet, and
// -1 on EOF, read error or too many lines waiting before the game, when the caller closes the
// connection.
int process_input(struct descriptor_data* t)
{
    if (!t->descriptor)
        return (0);

    const int proxy_header_result = finish_proxy_header_if_ready(t);
    if (proxy_header_result <= 0)
        return proxy_header_result;

    // ~16KB a call at 2048 bytes a read: caps how long one connection can monopolize a single pulse
    // when it keeps sending data with no newline.
    constexpr int MAX_READS_PER_CALL = 8;
    bool took_line = false;
    for (int read_count = 0; read_count < MAX_READS_PER_CALL; ++read_count) {
        char inbuf[MAX_PROTOCOL_BUFFER];
        const int bytes_read = rots_net::read_socket(t->descriptor, inbuf, sizeof(inbuf));
        if (bytes_read < 0) {
            if (!rots_net::error_is_would_block(rots_net::last_error())) {
                write_error_to_server_log("Read1 - ERROR");
                return (-1);
            }
            break;
        }
        if (bytes_read == 0) {
            log("EOF encountered on socket read.");
            return (-1);
        }

        // Filter out telnet/MSDP negotiation if protocol is active; without it, take the raw bytes.
        const std::string_view read_bytes(inbuf, static_cast<std::size_t>(bytes_read));
        std::string_view typed = read_bytes.substr(0, read_bytes.find('\0'));
        char filtered[MAX_STRING_LENGTH];
        if (t->pProtocol) {
            filtered[0] = '\0';
            ProtocolInput(t, read_bytes, filtered);
            typed = filtered;
        }

        if (!take_typed_text(t, typed, took_line)) {
            return -1;
        }
        if (ends_with_newline(typed)) {
            break;
        }
    }

    if (t->character)
        t->character->specials.timer = 0;

    return took_line ? 1 : 0;
}

// Applies the ^old^new correction in subst to orig, the previous line, and writes the corrected
// line back into subst. Returns 0 on success. Returns 1, after telling the player why, when the
// correction has no second '^', orig does not hold the old text, or the corrected line would not
// fit descriptor_data::last_input, where the caller stores it.
int perform_subst(struct descriptor_data* t, char* orig, char* subst)
{
    const std::string_view previous_line(orig);
    const std::string_view correction = std::string_view(subst).substr(1);

    const std::size_t separator_position = correction.find('^');
    if (separator_position == std::string_view::npos) {
        SEND_TO_Q("Invalid substitution.\n\r", t);
        return 1;
    }

    const std::string_view old_text = correction.substr(0, separator_position);
    const std::string_view new_text = correction.substr(separator_position + 1);

    const std::size_t match_position = previous_line.find(old_text);
    if (match_position == std::string_view::npos) {
        SEND_TO_Q("Invalid substitution.\n\r", t);
        return 1;
    }

    std::string corrected_line(previous_line);
    corrected_line.replace(match_position, old_text.size(), new_text);
    if (corrected_line.size() >= sizeof(t->last_input)) {
        SEND_TO_Q("That would make the line too long.\n\r", t);
        return 1;
    }

    strcpy(subst, corrected_line.c_str());
    return 0;
}

// Closes every active descriptor in descriptor_list and then closes listening socket s.
void close_sockets(SocketType s)
{
    log("Closing all sockets.");
    while (descriptor_list) {
        // close_socket() frees the character of a connection it finds link-dead, and this one is
        // still in a room with others.
        if (descriptor_list->connected == CON_LINKLS && descriptor_list->character != nullptr) {
            descriptor_list->character->desc = nullptr;
            descriptor_list->character = nullptr;
        }
        close_socket(descriptor_list);
    }

    rots_net::close_socket(s);
}

void end_snoops(descriptor_data& connection)
{
    const char_data* snooped = connection.snoop.snooping;
    if (snooped != nullptr && snooped->desc != nullptr && snooped->desc->snoop.snoop_by == connection.character) {
        snooped->desc->snoop.snoop_by = nullptr;
    }
    connection.snoop.snooping = nullptr;

    char_data* snooper = connection.snoop.snoop_by;
    if (snooper != nullptr && snooper->desc != nullptr && snooper->desc->snoop.snooping == connection.character) {
        send_to_char("Your victim is no longer among us.\n\r", snooper);
        snooper->desc->snoop.snooping = nullptr;
    }
    connection.snoop.snoop_by = nullptr;
}

void close_socket(descriptor_data* conn_descriptor, int drop_all)
{
    descriptor_data* tmp;
    char buf[100];

    clear_account_backed_object_bytes_for_character(conn_descriptor->character);

    // Alert Big Brother that the character is leaving.
    char_data* character = conn_descriptor->character;
    if (character && utils::is_pc(*character)) {
        game_rules::big_brother& bb_instance = game_rules::big_brother::instance();
        bb_instance.on_character_disconnected(character);
    }

    if (conn_descriptor->descriptor) {
        sprintf(buf, "Closing socket %lld.", static_cast<long long>(conn_descriptor->descriptor));
        mudlog(buf, NRM, LEVEL_IMPL, TRUE);

        rots_net::close_socket(conn_descriptor->descriptor);
        conn_descriptor->descriptor = 0;
        conn_descriptor->desc_num = -1;
    }

    flush_queues(conn_descriptor);
    if (conn_descriptor->pProtocol) {
        ProtocolDestroy(conn_descriptor->pProtocol);
        conn_descriptor->pProtocol = nullptr;
    }
    // Bug: conn_descriptor->descriptor was already zeroed above, so this never matches maxdesc.
    if (conn_descriptor->descriptor == maxdesc) {
        --maxdesc;
    }

    end_snoops(*conn_descriptor);

    if (conn_descriptor->character) {
        if (conn_descriptor->connected == CON_PLYNG) {
            save_char(conn_descriptor->character, NOWHERE, 0);
            act("$n has lost $s link.", TRUE, conn_descriptor->character, 0, 0, TO_ROOM);
            sprintf(buf, "Closing link to: %s [%s].", GET_NAME(conn_descriptor->character),
                conn_descriptor->host);
            mudlog(buf, NRM, std::max(LEVEL_IMMORT, GET_INVIS_LEV(conn_descriptor->character)),
                TRUE);
            //	 d->character->desc = 0;
            // The player was just flushed by save_char() above, and Crash_save_all() excludes
            // link-dead players via CON_PLYNG rather than a null character->desc; revisit if
            // the commented-out desc = 0 above is re-enabled.
            conn_descriptor->connected = CON_LINKLS;
        } else {
            if (conn_descriptor->character->player.name) {
                sprintf(buf, "Losing player: %s [%s].", GET_NAME(conn_descriptor->character),
                    conn_descriptor->host);
            } else {
                sprintf(buf, "Losing Unnamed player [%s].", conn_descriptor->host);
            }
            mudlog(buf, NRM, std::max(LEVEL_IMMORT, GET_INVIS_LEV(conn_descriptor->character)),
                TRUE);
            free_char(conn_descriptor->character);
            conn_descriptor->character = nullptr;
            drop_all = 1;
        }
    } else {
        mudlog("Losing descriptor without char.", NRM, LEVEL_IMMORT, TRUE);
        drop_all = 1;
    }

    if ((conn_descriptor->connected != CON_LINKLS) || drop_all) {
        // A character who stays in the game must not go on using the freed connection.
        if (conn_descriptor->character && conn_descriptor->character->desc == conn_descriptor) {
            conn_descriptor->character->desc = nullptr;
        }
        //    mudlog("Detaching descriptor.", NRM, LEVEL_IMPL, TRUE);
        if (next_to_process == conn_descriptor) /* to avoid crashing the process loop */
            next_to_process = next_to_process->next;
        if (conn_descriptor == descriptor_list) /* this is the head of the list */
            descriptor_list = descriptor_list->next;
        else { /* This is somewhere inside the list */
            // Bug: checks tmp->next before tmp, dereferencing null if conn_descriptor is
            // absent from descriptor_list.
            for (tmp = descriptor_list; (tmp->next != conn_descriptor) && tmp; tmp = tmp->next)
                ;
            if (tmp) {
                tmp->next = conn_descriptor->next;
            }
        }
        RELEASE(conn_descriptor->showstr_head);
        finish_writing_note(*conn_descriptor);
        RELEASE(conn_descriptor);
    }
}

/* ****************************************************************
 *	Public routines for system-to-player-communication	  *
 *******************************************************************/
void send_to_char(const char* message, const char_data* character)
{
    // Early out if we have no message or character.
    if (message == nullptr || message[0] == 0 || character == nullptr) {
        return;
    }

    // Early out if the character isn't connected.
    if (character->desc == nullptr || character->desc->connected != CON_PLYNG) {
        return;
    }

    SEND_TO_Q(message, character->desc);
}

void send_to_char(const char* message, int character_id)
{
    if (message && message[0] != 0) {
        for (descriptor_data* connection = descriptor_list; connection;
             connection = connection->next) {
            char_data* character = connection->character;
            if (character && character->abs_number == character_id && connection->connected == CON_PLYNG) {
                SEND_TO_Q(message, connection);
                break;
            }
        }
    }
}

const char* get_char_name(int character_id)
{
    char_data* character = get_character(character_id);
    if (character) {
        return character->player.name;
    }
    return nullptr;
}

char_data* get_character(int character_id)
{
    for (descriptor_data* connection = descriptor_list; connection; connection = connection->next) {
        char_data* character = connection->character;
        if (character && character->abs_number == character_id && connection->connected == CON_PLYNG) {
            return character;
        }
    }

    return NULL;
}

void vsend_to_char(const char_data* character, const char* format, ...)
{
#define BUFSIZE 2048
    char buf[BUFSIZE];
    va_list ap;

    va_start(ap, format);
    vsnprintf(buf, BUFSIZE - 1, format, ap);
    buf[BUFSIZE - 1] = '\0';
    va_end(ap);

    send_to_char(buf, character);
}

void send_to_all(const char* message)
{
    if (message) {
        for (descriptor_data* i = descriptor_list; i; i = i->next) {
            if (i->connected == CON_PLYNG) {
                SEND_TO_Q(message, i);
            }
        }
    }
}

void send_to_outdoor(const char* messg, int mode)
{
    struct descriptor_data* i;

    if (messg)
        for (i = descriptor_list; i; i = i->next)
            // Bug: dereferences i->character without checking for null.
            if (!i->connected && (i->character->in_room != NOWHERE))
                if ((OUTSIDE(i->character) && ((mode != OUTDOORS_LIGHT) || !IS_SET(world[i->character->in_room].room_flags, DARK))) && (i->character->specials.position > POSITION_SLEEPING) && (!PLR_FLAGGED(i->character, PLR_WRITING)))
                    SEND_TO_Q(messg, i);
}

//  For weather messages - sends to outdoor sector
void send_to_sector(const char* messg, int sector_type)
{
    struct descriptor_data* i;

    if (sector_type > 12 || sector_type < 0)
        return;
    if (messg)
        for (i = descriptor_list; i; i = i->next)
            // Bug: dereferences i->character without checking for null.
            if (!i->connected && (i->character->in_room != NOWHERE))
                if ((world[i->character->in_room].sector_type == sector_type) && (i->character->specials.position > POSITION_SLEEPING) && (!PLR_FLAGGED(i->character, PLR_WRITING)) && OUTSIDE(i->character))
                    SEND_TO_Q(messg, i);
}

void send_to_room(const char* messg, int room)
{
    struct char_data* i;

    if (messg)
        // Bug: indexes world[room] without checking room bounds.
        for (i = world[room].people; i; i = i->next_in_room)
            if (i->desc)
                SEND_TO_Q(messg, i->desc);
}

void send_to_room_except(const char* messg, int room, const struct char_data* ch)
{
    struct char_data* i;

    if (messg)
        for (i = world[room].people; i; i = i->next_in_room)
            if (i != ch && i->desc)
                SEND_TO_Q(messg, i->desc);
}

void send_to_room_except_two(const char* messg, int room, const struct char_data* ch1,
    const struct char_data* ch2)
{
    struct char_data* i;

    if (messg)
        for (i = world[room].people; i; i = i->next_in_room)
            if (i != ch1 && i != ch2 && i->desc)
                SEND_TO_Q(messg, i->desc);
}

// Expands act() $-tokens and $C color codes for recipient to into buf (MAX_STRING_LENGTH
// bytes) and capitalizes the first visible letter.
// PERS() (capitalized from its macro origin) embeds its own enemy color and resets to normal,
// which clobbers any active line color (e.g., <HIT>...<ENMY>*an Uruk*<NORM><HIT>'s X!<NORM>);
// cases 'n'/'N' set clobbered_color so the active line color is re-emitted without doubling
// <NORM> on normal lines.
// History: history/comm.md#convert-string-pers-color-clobbering
void convert_string(const char* str, int hide_invisible, struct char_data* ch, const struct obj_data* obj,
    void* vict_obj, struct char_data* to, const char* buf)
{
    int clobbered_color;
    char* used_color;
    char *strp, *point;
    const char* i;
    char* const output = (char*)buf;
    const char* const normal_color = CC_NORM(to);
    /* buf holds MAX_STRING_LENGTH bytes, as act_buffer does. The text stops where "\n\r", the
       terminator and the closing color still fit; a longer message is cut there. */
    const char* const text_end = output + MAX_STRING_LENGTH - (3 + strlen(normal_color));
    auto append = [&point, text_end](const char* text) -> void {
        while (*text != '\0' && point < text_end) {
            *point++ = *text++;
        }
    };

    i = NULL;
    used_color = NULL;
    clobbered_color = FALSE;

    for (strp = (char*)str, point = output;;)
        if (*strp == '$') {
            i = ""; /* an unrecognized code adds nothing */
            switch (*(++strp)) {
            case 'C': /* This is a two-letter color code */
                switch (*(++strp)) {
                case 'N': /* Narrate */
                    i = CC_USE(to, COLOR_NARR);
                    break;
                case 'C': /* Chat */
                    i = CC_USE(to, COLOR_CHAT);
                    break;
                case 'Y': /* Yell */
                    i = CC_USE(to, COLOR_YELL);
                    break;
                case 'T': /* Tell */
                    i = CC_USE(to, COLOR_TELL);
                    break;
                case 'S': /* Say */
                    i = CC_USE(to, COLOR_SAY);
                    break;
                case 'R': /* Room name */
                    i = CC_USE(to, COLOR_ROOM);
                    break;
                case 'H': /* Hit */
                    i = CC_USE(to, COLOR_HIT);
                    break;
                case 'D': /* Damage */
                    i = CC_USE(to, COLOR_DAMG);
                    break;
                case 'K': /* Character */
                    i = CC_USE(to, COLOR_CHAR);
                    break;
                case 'O': /* Object */
                    i = CC_USE(to, COLOR_OBJ);
                    break;
                case 'E': /* Description */
                    i = CC_USE(to, COLOR_DESC);
                    break;
                case 'G': /* Group Tell */
                    i = CC_USE(to, COLOR_GTELL);
                    break;
                default:
                    vmudlog(NRM, "ERROR: Unrecognized color code '%c'.", *strp);
                }
                used_color = (char*)i;
                break;
            case 'K': /* PERS, but force_visible */
                i = PERS((struct char_data*)vict_obj, to, FALSE, TRUE);
                break;
            case 'n': /* See note at top of function on PERS and color */
                i = PERS(ch, to, FALSE, FALSE);
                clobbered_color = TRUE;
                break;
            case 'N': /* See note at top of function on PERS and color */
                i = PERS((struct char_data*)vict_obj, to, FALSE, FALSE);
                clobbered_color = TRUE;
                break;
            case 'm':
                i = HMHR(ch);
                break;
            case 'M':
                i = HMHR((struct char_data*)vict_obj);
                break;
            case 's':
                i = HSHR(ch);
                break;
            case 'S':
                i = HSHR((struct char_data*)vict_obj);
                break;
            case 'e':
                i = HSSH(ch);
                break;
            case 'E':
                i = HSSH((struct char_data*)vict_obj);
                break;
            case 'o':
                i = OBJN(obj, to);
                break;
            case 'O':
                i = OBJN((struct obj_data*)vict_obj, to);
                break;
            case 'p':
                i = OBJS(obj, to);
                break;
            case 'P':
                i = OBJS((struct obj_data*)vict_obj, to);
                break;
            case 'a':
                i = SANA(obj);
                break;
            case 'A':
                i = SANA((struct obj_data*)vict_obj);
                break;
            case 'T':
                i = (char*)vict_obj;
                break;
            case 'F':
                i = fname((char*)vict_obj);
                break;
            case 'b':
                i = GET_CURRPART(ch);
                break;
            case 'B':
                i = GET_CURRPART((struct char_data*)vict_obj);
                break;
            case '$':
                i = "$";
                break;
            default:
                log("SYSERR: Illegal $-code to act():");
                snprintf(buf1, sizeof(buf1), "SYSERR: %s", str);
                log(buf1);
                break;
            }
            if (i) {
                append(i);
            }

            /* A '$' or "$C" ending the string leaves strp on its terminator. */
            if (*strp != '\0') {
                ++strp;
            }

            if (clobbered_color && used_color != NULL) {
                append(used_color);
                clobbered_color = 0;
            }
        } else if (*strp == '\0') {
            break;
        } else {
            if (point < text_end) {
                *point++ = *strp;
            }
            ++strp;
        }

    *point++ = '\n';
    *point++ = '\r';
    *point = '\0';

    if (used_color) {
        strcpy(point, normal_color);
    }

    /* Find the first character in the string, ignoring ANSI colors */
    for (strp = output; *strp == '\x1B';) {
        while (*strp != '\0' && *strp != 'm') {
            ++strp;
        }

        if (*strp != '\0') {
            ++strp;
        }
    }

    if (isalpha(*strp))
        CAP(strp);
}

char act_buffer[MAX_STRING_LENGTH];
void act(const char* str, int hide_invisible, struct char_data* ch, const struct obj_data* obj,
    void* vict_obj, int type, char spam_only)
{
    struct char_data* to;
    char* buf = act_buffer;

    if (!str)
        return;
    if (!*str)
        return;

    to = 0;

    if (type == TO_VICT)
        to = (struct char_data*)vict_obj;
    else {
        if (type == TO_CHAR)
            to = ch;
        else if (ch && ch->in_room != NOWHERE)
            to = world[ch->in_room].people;
        else if (obj && obj->in_room != NOWHERE)
            to = world[obj->in_room].people;
    }

    if (!to)
        return;
    //   printf("act(%s) called, to=%p\n",str, to);
    for (; to; to = to->next_in_room) {
        if (to->desc && (to != ch || type == TO_CHAR) && (CAN_SEE(to, ch) || !hide_invisible) && (AWAKE(to) || type == TO_VICT) && !PLR_FLAGGED(to, PLR_WRITING) && !(type == TO_NOTVICT && to == (struct char_data*)vict_obj) && (!spam_only || PRF_FLAGGED(to, PRF_SPAM))) {
            convert_string(str, hide_invisible, ch, obj, vict_obj, to, buf);
            if (*buf != '\0')
                SEND_TO_Q(buf, to->desc);
        }
        if ((type == TO_VICT) || (type == TO_CHAR))
            return;
    }
}

void complete_delay(struct char_data* ch)
{
    SPECIAL(*tmpfunc);

    ch->delay.wait_value = 0;
    REMOVE_BIT(ch->specials.affected_by, AFF_WAITWHEEL);
    REMOVE_BIT(ch->specials.affected_by, AFF_WAITING);

    if (ch->delay.cmd == CMD_SCRIPT) {
        /* A forced completion (subcmd -1: another action replacing the pause, or a death) runs
         * the rest of the script here and now, as an ordinary one does; it can free ch, which
         * the forcer then must not touch (WAIT_STATE's and raw_kill's watches). */
        continue_char_script(ch);
        return;
    }

    if (ch->delay.cmd == -1 && IS_NPC(ch)) {
        /* Here calls special procedure */
        if (mob_index[ch->nr].func)
            (*mob_index[ch->nr].func)(ch, 0, -1, "", SPECIAL_NONE, &(ch->delay));
        else if (ch->specials.store_prog_number) {
            tmpfunc = (SPECIAL(*))virt_program_number(ch->specials.store_prog_number);
            tmpfunc(ch, 0, ch->delay.cmd, "", SPECIAL_DELAY, &(ch->delay));
        } else if (ch->specials.union1.prog_number)
            intelligent(ch, 0, -1, "", SPECIAL_DELAY, &(ch->delay));
    } else if (ch->delay.cmd > 0)
        command_interpreter(ch, "", &(ch->delay));
}

namespace {

/* How starting a delay found the one <character> was already waiting out. */
enum class current_delay_outcome {
    none_left, /* there was none, or it was completed and the character waits for nothing */
    kept, /* it outranks the new one, or completing it started another: a double delay */
    character_freed, /* completing it freed the character */
};

/* Completes the delay <character> is waiting out if <priority> is at least its priority, telling
 * it of a double delay otherwise. <log_double_delay> picks how the unforced double delay is noted,
 * as the two WAIT_STATE macros always did. */
current_delay_outcome end_current_delay(char_data* character, int priority, bool log_double_delay)
{
    if (character->delay.wait_value == 0) {
        return current_delay_outcome::none_left;
    }
    if (priority < character->delay.priority) {
        send_to_char("Possible bug - double delay. Please notify Imps.\n", character);
        if (log_double_delay) {
            log("double delay?\n");
        } else {
            printf("double delay?\n");
        }
        return current_delay_outcome::kept;
    }

    character->delay.subcmd = -1;
    freed_watch waiter_watch(character);
    complete_delay(character);
    if (waiter_watch.freed()) {
        return current_delay_outcome::character_freed;
    }
    if (character->delay.wait_value != 0) {
        /* complete_delay() reentrantly queued a new delay (e.g. a follow-up recovery action)
           while running the just-finished command -- don't silently clobber it with this
           action. */
        send_to_char("Possible bug - double delay. Please notify Imps.\n", character);
        log("double delay (reentrant queue during complete_delay)?\n");
        return current_delay_outcome::kept;
    }
    abort_delay(character);
    return current_delay_outcome::none_left;
}

/* Puts <character> at the end of the waiting list, taking it out of wherever it was in it. */
void append_to_waiting_list(char_data* character)
{
    char_data* listed = waiting_list;
    if (listed == character)
        listed = waiting_list = character->delay.next;
    if (!listed)
        waiting_list = character;
    else {
        while (listed->delay.next) {
            if (listed->delay.next == character)
                listed->delay.next = character->delay.next;
            else
                listed = listed->delay.next;
        }
        if (listed != character)
            listed->delay.next = character;
    }
    character->delay.next = 0;
}

} // namespace

bool start_wait_state_full(char_data* character, int cycle, int command, int subcommand,
    int priority, int flag, int target_number, void* argument, long new_flag, int target_type)
{
    const current_delay_outcome outcome = end_current_delay(character, priority, false);
    if (outcome != current_delay_outcome::none_left && target_type == TARGET_TEXT && argument) {
        /* No delay holds the text: the caller took it from the pool for this one. */
        put_to_txt_block_pool(static_cast<txt_block*>(argument));
    }
    if (outcome == current_delay_outcome::character_freed) {
        return false;
    }
    if (outcome == current_delay_outcome::kept) {
        return true;
    }
    character->delay.wait_value = cycle;
    character->delay.cmd = command;
    character->delay.subcmd = subcommand;
    character->delay.targ1.ptr.other = argument;
    character->delay.priority = priority;
    character->delay.flg = flag;
    character->delay.targ1.ch_num = target_number;
    character->delay.targ1.type = target_type;
    character->delay.targ2.type = TARGET_IGNORE;
    SET_BIT(character->specials.affected_by, new_flag);
    append_to_waiting_list(character);
    return true;
}

bool start_wait_state_brief(char_data* character, int cycle, int command, int subcommand,
    int priority, long new_flag)
{
    const current_delay_outcome outcome = end_current_delay(character, priority, true);
    if (outcome == current_delay_outcome::character_freed) {
        return false;
    }
    if (outcome == current_delay_outcome::kept) {
        return true;
    }
    character->delay.wait_value = cycle;
    character->delay.cmd = command;
    character->delay.targ1.type = character->delay.targ2.type = TARGET_IGNORE;
    character->delay.subcmd = subcommand;
    character->delay.priority = priority;
    SET_BIT(character->specials.affected_by, new_flag);
    append_to_waiting_list(character);
    return true;
}

int in_waiting_list(const char_data* ch)
{
    if (waiting_list == NULL || ch == NULL)
        return 0;

    for (char_data* iter = waiting_list; iter; iter = iter->delay.next)
        if (iter == ch)
            return 1;

    return 0;
}

void abort_delay(char_data* wait_ch)
{
    char_data* wait_tmp2;
    REMOVE_BIT(wait_ch->specials.affected_by, AFF_WAITWHEEL);
    REMOVE_BIT(wait_ch->specials.affected_by, AFF_WAITING);

    if (wait_ch == waiting_list) {
        waiting_list = wait_ch->delay.next;
    } else {
        for (wait_tmp2 = waiting_list; wait_tmp2; wait_tmp2 = wait_tmp2->delay.next)
            if (wait_tmp2->delay.next == wait_ch)
                break;
        if (wait_tmp2)
            wait_tmp2->delay.next = wait_ch->delay.next;
    }
    wait_ch->delay.next = 0;
    wait_ch->delay.wait_value = 0;
    wait_ch->delay.priority = 0;

    if (in_waiting_list(wait_ch)) {
        log("SYSERR: abort_delay, character remaining in waiting_list");
        abort_delay(wait_ch);
    }
}

void process_waiting_list()
{
    char_data* next_waiter;
    for (char_data* waiter = waiting_list; waiter; waiter = next_waiter) {
        waiting_type& delay = waiter->delay;
        if (delay.wait_value > 0) {
            delay.wait_value--;
        }

        if (delay.wait_value > 0) {
            if (!IS_NPC(waiter) && IS_AFFECTED(waiter, AFF_WAITWHEEL)) {
                if (PRF_FLAGGED(waiter, PRF_SPINNER)) {
                    // Bug: dereferences waiter->desc without checking for null.
                    write_to_descriptor(waiter->desc->descriptor,
                        wait_wheel[delay.wait_value % 8]);
                }
            }

            next_waiter = delay.next;
        } else if (delay.wait_value == 0) {
            /* Completing the delay can free the waiter (a resumed script that removes its mob), and
             * with it any other waiter, so the waiter after it is saved and only compared until
             * it is found still waiting. */
            char_data* following = delay.next;
            freed_watch waiter_watch(waiter);
            /* here is the block calling actual procedures */
            {
                const bool is_mob = IS_NPC(waiter) && waiter->nr >= 0 && waiter->nr <= top_of_mobt;
                const PerfActionScope timed_action = PerfActionScope::for_mob(is_mob ? mob_index[waiter->nr].virt : -1);
                complete_delay(waiter);
            }
            if (waiter_watch.freed()) {
                // extract_char took the waiter off the list and freed it, delay included. A waiter
                // that was last ends the pass; if the one after it went too, the rest of the list
                // waits for the next pulse.
                if (following == nullptr || in_waiting_list(following)) {
                    next_waiter = following;
                } else {
                    vmudlog(NRM,
                        "SYSERR: %s: the next waiter was freed; the rest wait for the next pulse.",
                        __func__);
                    next_waiter = nullptr;
                }
                continue;
            }
            next_waiter = delay.next;

            if (delay.wait_value == 0)
                /* look out for the similar code in raw_kill() */
                abort_delay(waiter);
        } else {
            next_waiter = delay.next;
        }
    }
}

// Updates per-tick online player counters (mortals, immortals, race sides, and legends).
void stat_update()
{
    stat_ticks_passed++;

    for (descriptor_data* point = descriptor_list; point; point = point->next) {
        if (point->character && (STATE(point) == CON_PLYNG)) {
            if (GET_LEVEL(point->character) < LEVEL_IMMORT) {
                stat_mortals_counter++;
                if (GET_RACE(point->character) < 10 && GET_RACE(point->character) != 0) {
                    stat_whitie_counter++;
                    if (GET_LEVEL(point->character) >= 30) {
                        stat_whitie_legend_counter++;
                    }
                }
                if (GET_RACE(point->character) >= 10) {
                    stat_darkie_counter++;
                    if (GET_LEVEL(point->character) >= 30) {
                        stat_darkie_legend_counter++;
                    }
                }

            } else {
                stat_immortals_counter++;
            }
        }
    }
}
