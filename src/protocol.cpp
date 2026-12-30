// Protocol snippet by KaVir.  Released into the public domain in February 2011.
//
// In case this is not legally possible:
//
// The copyright holder grants any entity the right to use this work for any
// purpose, without any conditions, unless such conditions are required by law.

#include <arpa/telnet.h>

#include <algorithm>
#include <array>
#include <bitset>
#include <cassert>
#include <charconv>
#include <cstdarg>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

#include "protocol.h"

#include "ascii.h"
#include "msdp_mode.h"

// Telnet command bytes from <arpa/telnet.h>, cast to char for buffer operations.
constexpr char TELNET_IAC = static_cast<char>(IAC);
constexpr char TELNET_SB = static_cast<char>(SB);
constexpr char TELNET_SE = static_cast<char>(SE);
constexpr char TELNET_WILL = static_cast<char>(WILL);
constexpr char TELNET_WONT = static_cast<char>(WONT);
constexpr char TELNET_DO = static_cast<char>(DO);
constexpr char TELNET_DONT = static_cast<char>(DONT);

// ESC byte starting ANSI escape sequences and MXP line tags.
constexpr char ANSI_ESCAPE = '\033';

// Stack buffer size for MXP tags and the max tag length accepted (leaving room for framing).
constexpr int MXP_BUFFER_SIZE = 1024;
constexpr int MAX_MXP_TAG_LENGTH = 1000;

// Bytes reserved for telnet + MSDP/ATCP framing around a variable's name and value.
constexpr std::size_t MSDP_FRAMING_LENGTH = 12;

// Length of an RGB colour code like "F500": foreground/background letter plus 3 digits.
constexpr int RGB_COLOUR_CODE_LENGTH = 4;

// Printable ASCII bounds accepted in client-supplied names and values.
constexpr unsigned char FIRST_PRINTABLE_ASCII = 0x20;
constexpr unsigned char LAST_PRINTABLE_ASCII = 0x7e;

#include "comm.h"

// Writes `bytes` to `descriptor`'s socket, bumping a positive `write_oob` to 2.
// `descriptor` and `descriptor->pProtocol` must not be null. Returns true if the full write
// succeeded (or if the descriptor has no socket).
static bool send_to_client(const descriptor_t* descriptor, std::string_view bytes)
{
    assert(descriptor != nullptr);
    assert(descriptor->pProtocol != nullptr);
    if (descriptor->pProtocol->write_oob > 0) {
        descriptor->pProtocol->write_oob = 2;
    }
    return write_to_descriptor(descriptor->descriptor, bytes.data(), bytes.size()) == 0;
}

// Logs `text` literally to the server log (never interpreted as a printf format string).
static void report_bug(const char* text) { vmudlog(NRM, "%s", text); }

// Sends `text` to `descriptor` prefixed with "[INFO] ".
static void send_info_message(const descriptor_t* descriptor, const char* text)
{
    send_to_client(descriptor, "[INFO] ");
    send_to_client(descriptor, text);
}

// Returns `descriptor->pProtocol`, or nullptr if `descriptor` is null.
static protocol_t* protocol_of(const descriptor_t* descriptor)
{
    if (descriptor == nullptr) {
        return nullptr;
    }
    return descriptor->pProtocol;
}

// Default MSDP array payloads for generic client GUI buttons and gauges.
// Buttons: [label, command]. Gauges: [label, colour, value_var, max_var].
constexpr std::string_view GUI_BUTTON_1 = "\005\002Help\002help\006";
constexpr std::string_view GUI_BUTTON_2 = "\005\002Look\002look\006";
constexpr std::string_view GUI_BUTTON_3 = "\005\002Score\002score\006";
constexpr std::string_view GUI_BUTTON_4 = "\005\002Equipment\002equipment\006";
constexpr std::string_view GUI_BUTTON_5 = "\005\002Inventory\002inventory\006";

constexpr std::string_view GUI_GAUGE_1 = "\005\002Health\002red\002HEALTH\002HEALTH_MAX\006";
constexpr std::string_view GUI_GAUGE_2 = "\005\002Mana\002blue\002MANA\002MANA_MAX\006";
constexpr std::string_view GUI_GAUGE_3
    = "\005\002Movement\002green\002MOVEMENT\002MOVEMENT_MAX\006";
constexpr std::string_view GUI_GAUGE_4
    = "\005\002Exp TNL\002yellow\002EXPERIENCE_TNL\002EXPERIENCE_TNL_MAX\006";
constexpr std::string_view GUI_GAUGE_5
    = "\005\002Opponent\002darkred\002OPPONENT_HEALTH\002OPPONENT_HEALTH_MAX\006";

// Shorthand row constructors for VARIABLE_NAME_TABLE.
#define NUMBER_READ_ONLY(variable, name) \
    { name, std::nullopt, variable, 0, -1, 0, false, false, false, false, false }
#define NUMBER_READ_ONLY_SET_TO(variable, name, default_value) \
    { name, std::nullopt, variable, 0, -1, default_value, false, false, false, false, false }
#define STRING_READ_ONLY(variable, name) \
    { name, std::nullopt, variable, 0, -1, 0, true, false, false, false, false }
#define STRING_NEEDING_NO_CHARACTER(variable, name) \
    { name, std::nullopt, variable, 0, -1, 0, true, false, false, false, true }
#define NUMBER_NEEDING_NO_CHARACTER_SET_TO(variable, name, default_value) \
    { name, std::nullopt, variable, 0, -1, default_value, false, false, false, false, true }
#define BOOLEAN_SET_TO(variable, name, default_value) \
    { name, std::nullopt, variable, 0, 1, default_value, false, true, false, false, true }
#define STRING_WITH_LENGTH_OF(variable, name, min_length, max_length) \
    { name, std::nullopt, variable, min_length, max_length, 0, true, true, false, false, true }
#define STRING_WRITE_ONCE(variable, name, min_length, max_length) \
    { name, std::nullopt, variable, min_length, max_length, 0, true, true, true, false, true }
#define STRING_GUI(variable, name, default_text) \
    { name, default_text, variable, 0, -1, 0, true, false, false, true, true }

// Metadata table indexed by variable_t. ProtocolCreate() verifies the ordering once at startup.
static constexpr variable_name_t VARIABLE_NAME_TABLE[eMSDP_MAX + 1] = {
    // General
    STRING_READ_ONLY(eMSDP_CHARACTER_NAME, "CHARACTER_NAME"),
    STRING_NEEDING_NO_CHARACTER(eMSDP_SERVER_ID, "SERVER_ID"),
    STRING_READ_ONLY(eMSDP_SERVER_TIME, "SERVER_TIME"),
    NUMBER_NEEDING_NO_CHARACTER_SET_TO(eMSDP_SNIPPET_VERSION, "SNIPPET_VERSION", SNIPPET_VERSION),

    // Character
    NUMBER_READ_ONLY(eMSDP_ALIGNMENT, "ALIGNMENT"),
    NUMBER_READ_ONLY(eMSDP_EXPERIENCE, "EXPERIENCE"),
    NUMBER_READ_ONLY(eMSDP_EXPERIENCE_MAX, "EXPERIENCE_MAX"),
    NUMBER_READ_ONLY(eMSDP_EXPERIENCE_TNL, "EXPERIENCE_TNL"),
    NUMBER_READ_ONLY(eMSDP_EXPERIENCE_TNL_MAX, "EXPERIENCE_TNL_MAX"),
    NUMBER_READ_ONLY(eMSDP_HEALTH, "HEALTH"),
    NUMBER_READ_ONLY(eMSDP_HEALTH_MAX, "HEALTH_MAX"),
    NUMBER_READ_ONLY(eMSDP_LEVEL, "LEVEL"),
    STRING_READ_ONLY(eMSDP_RACE, "RACE"),
    STRING_READ_ONLY(eMSDP_CLASS, "CLASS"),
    NUMBER_READ_ONLY(eMSDP_MANA, "MANA"),
    NUMBER_READ_ONLY(eMSDP_MANA_MAX, "MANA_MAX"),
    NUMBER_READ_ONLY(eMSDP_WIMPY, "WIMPY"),
    NUMBER_READ_ONLY(eMSDP_PRACTICE, "PRACTICE"),
    NUMBER_READ_ONLY(eMSDP_MONEY, "MONEY"),
    NUMBER_READ_ONLY(eMSDP_MOVEMENT, "MOVEMENT"),
    NUMBER_READ_ONLY(eMSDP_MOVEMENT_MAX, "MOVEMENT_MAX"),
    NUMBER_READ_ONLY(eMSDP_SPIRIT, "SPIRIT"),
    NUMBER_READ_ONLY(eMSDP_STR, "STR"),
    NUMBER_READ_ONLY(eMSDP_INT, "INT"),
    NUMBER_READ_ONLY(eMSDP_WILL, "WILL"),
    NUMBER_READ_ONLY(eMSDP_DEX, "DEX"),
    NUMBER_READ_ONLY(eMSDP_CON, "CON"),
    NUMBER_READ_ONLY(eMSDP_LEA, "LEA"),
    NUMBER_READ_ONLY(eMSDP_STR_PERM, "STR_PERM"),
    NUMBER_READ_ONLY(eMSDP_INT_PERM, "INT_PERM"),
    NUMBER_READ_ONLY(eMSDP_WIL_PERM, "WIL_PERM"),
    NUMBER_READ_ONLY(eMSDP_DEX_PERM, "DEX_PERM"),
    NUMBER_READ_ONLY(eMSDP_CON_PERM, "CON_PERM"),
    NUMBER_READ_ONLY(eMSDP_LEA_PERM, "LEA_PERM"),
    NUMBER_READ_ONLY(eMSDP_SPELL_SAVE, "SPELL_SAVE"),
    NUMBER_READ_ONLY(eMSDP_SPELL_PEN, "SPELL_PEN"),
    NUMBER_READ_ONLY(eMSDP_SPELL_POWER, "SPELL_POWER"),
    NUMBER_READ_ONLY(eMSDP_ARMOUR_ABS, "ARMOUR_ABS"),
    NUMBER_READ_ONLY(eMSDP_OFFENSIVE_BONUS, "OFFENSIVE_BONUS"),
    NUMBER_READ_ONLY(eMSDP_PARRY, "PARRY"),
    NUMBER_READ_ONLY(eMSDP_DODGE, "DODGE"),
    NUMBER_READ_ONLY(eMSDP_ATTACK_SPEED, "ATTACK_SPEED"),
    STRING_READ_ONLY(eMSDP_TACTIC, "TACTIC"),
    STRING_READ_ONLY(eMSDP_SPECIALIZATION, "SPECIALIZATION"),
    NUMBER_READ_ONLY(eMSDP_PERCEPTION, "PERCEPTION"),
    NUMBER_READ_ONLY(eMSDP_WILLPOWER, "WILLPOWER"),
    NUMBER_READ_ONLY(eMSDP_SKILL_ENCUMBRANCE, "SKILL_ENCUMBRANCE"),
    NUMBER_READ_ONLY(eMSDP_MOVEMENT_ENCUMBRANCE, "MOVEMENT_ENCUMBRANCE"),
    NUMBER_READ_ONLY(eMSDP_CARRIED_WEIGHT, "CARRIED_WEIGHT"),
    NUMBER_READ_ONLY(eMSDP_WARRIOR_LEVEL, "WARRIOR_LEVEL"),
    NUMBER_READ_ONLY(eMSDP_WARRIOR_LEVEL_MAX, "WARRIOR_LEVEL_MAX"),
    NUMBER_READ_ONLY(eMSDP_RANGER_LEVEL, "RANGER_LEVEL"),
    NUMBER_READ_ONLY(eMSDP_RANGER_LEVEL_MAX, "RANGER_LEVEL_MAX"),
    NUMBER_READ_ONLY(eMSDP_MYSTIC_LEVEL, "MYSTIC_LEVEL"),
    NUMBER_READ_ONLY(eMSDP_MYSTIC_LEVEL_MAX, "MYSTIC_LEVEL_MAX"),
    NUMBER_READ_ONLY(eMSDP_MAGE_LEVEL, "MAGE_LEVEL"),
    NUMBER_READ_ONLY(eMSDP_MAGE_LEVEL_MAX, "MAGE_LEVEL_MAX"),
    NUMBER_READ_ONLY(eMSDP_HEALTH_REGENERATION, "HEALTH_REGENERATION"),
    NUMBER_READ_ONLY(eMSDP_STAMINA_REGENERATION, "STAMINA_REGENERATION"),
    NUMBER_READ_ONLY(eMSDP_MOVEMENT_REGENERATION, "MOVEMENT_REGENERATION"),

    // Combat
    NUMBER_READ_ONLY(eMSDP_OPPONENT_HEALTH, "OPPONENT_HEALTH"),
    NUMBER_READ_ONLY(eMSDP_OPPONENT_HEALTH_MAX, "OPPONENT_HEALTH_MAX"),
    STRING_READ_ONLY(eMSDP_OPPONENT_LEVEL, "OPPONENT_LEVEL"),
    STRING_READ_ONLY(eMSDP_OPPONENT_NAME, "OPPONENT_NAME"),
    STRING_READ_ONLY(eMSDP_OPPONENT_AGE, "OPPONENT_AGE"),

    // World
    STRING_READ_ONLY(eMSDP_ROOM, "ROOM"),
    STRING_READ_ONLY(eMSDP_ROOM_EXITS, "ROOM_EXITS"),
    STRING_READ_ONLY(eMSDP_ROOM_NAME, "ROOM_NAME"),
    NUMBER_READ_ONLY(eMSDP_ROOM_VNUM, "ROOM_VNUM"),
    STRING_READ_ONLY(eMSDP_WORLD_TIME, "WORLD_TIME"),
    STRING_READ_ONLY(eMSDP_WEATHER, "WEATHER"),

    // Configurable variables
    STRING_WRITE_ONCE(eMSDP_CLIENT_NAME, "CLIENT_NAME", 1, 40),
    STRING_WRITE_ONCE(eMSDP_CLIENT_VERSION, "CLIENT_VERSION", 1, 40),
    STRING_WITH_LENGTH_OF(eMSDP_PLUGIN_ID, "PLUGIN_ID", 1, 40),
    BOOLEAN_SET_TO(eMSDP_ANSI_COLORS, "ANSI_COLORS", 1),
    BOOLEAN_SET_TO(eMSDP_XTERM_256_COLORS, "XTERM_256_COLORS", 0),
    BOOLEAN_SET_TO(eMSDP_UTF_8, "UTF_8", 0),
    BOOLEAN_SET_TO(eMSDP_SOUND, "SOUND", 0),
    BOOLEAN_SET_TO(eMSDP_MXP, "MXP", 0),

    // GUI variables
    STRING_GUI(eMSDP_BUTTON_1, "BUTTON_1", GUI_BUTTON_1),
    STRING_GUI(eMSDP_BUTTON_2, "BUTTON_2", GUI_BUTTON_2),
    STRING_GUI(eMSDP_BUTTON_3, "BUTTON_3", GUI_BUTTON_3),
    STRING_GUI(eMSDP_BUTTON_4, "BUTTON_4", GUI_BUTTON_4),
    STRING_GUI(eMSDP_BUTTON_5, "BUTTON_5", GUI_BUTTON_5),
    STRING_GUI(eMSDP_GAUGE_1, "GAUGE_1", GUI_GAUGE_1),
    STRING_GUI(eMSDP_GAUGE_2, "GAUGE_2", GUI_GAUGE_2),
    STRING_GUI(eMSDP_GAUGE_3, "GAUGE_3", GUI_GAUGE_3),
    STRING_GUI(eMSDP_GAUGE_4, "GAUGE_4", GUI_GAUGE_4),
    STRING_GUI(eMSDP_GAUGE_5, "GAUGE_5", GUI_GAUGE_5),

    // Group information
    STRING_READ_ONLY(eMSDP_GROUP, "GROUP"),

    // Sentinel entry at eMSDP_MAX.
    NUMBER_READ_ONLY(eMSDP_MAX, "")
};

// Verifies at compile time that `needs_no_character` is set on exactly the configurable, GUI,
// SERVER_ID, and SNIPPET_VERSION entries in VARIABLE_NAME_TABLE.
static constexpr bool only_connection_variables_need_no_character()
{
    for (int variable_index = eMSDP_NONE + 1; variable_index < eMSDP_MAX; ++variable_index) {
        const variable_name_t& description = VARIABLE_NAME_TABLE[variable_index];
        const bool describes_server = description.variable == eMSDP_SERVER_ID
            || description.variable == eMSDP_SNIPPET_VERSION;
        const bool should_need_no_character
            = description.configurable || description.gui || describes_server;
        if (description.needs_no_character != should_need_no_character) {
            return false;
        }
    }
    return true;
}

static_assert(only_connection_variables_need_no_character(),
    "A VARIABLE_NAME_TABLE entry's needs_no_character does not match its kind.");

// Max length allowed for any client-configurable string variable.
constexpr int MAX_CONFIGURABLE_STRING_LENGTH = 40;

// Returns the largest `maximum` among configurable string variables in VARIABLE_NAME_TABLE.
static constexpr int longest_configurable_string()
{
    int longest = 0;
    for (const variable_name_t& entry : VARIABLE_NAME_TABLE) {
        if (entry.configurable && entry.is_string && entry.maximum > longest) {
            longest = entry.maximum;
        }
    }
    return longest;
}

static_assert(longest_configurable_string() <= MAX_CONFIGURABLE_STRING_LENGTH,
    "A configurable string variable is longer than set_configurable_text's buffer.");

// Returns the total byte length of all variable names joined by spaces, plus a trailing NUL.
static constexpr std::size_t all_variable_names_length()
{
    std::size_t length = 0;
    for (int index = eMSDP_NONE + 1; index < eMSDP_MAX; ++index) {
        length += VARIABLE_NAME_TABLE[index].name.size() + 1;
    }
    return length;
}

// Variable-list names supported by MSDP LIST.
constexpr std::string_view SENDABLE_VARIABLES_LIST = "SENDABLE_VARIABLES";
constexpr std::string_view REPORTABLE_VARIABLES_LIST = "REPORTABLE_VARIABLES";
constexpr std::string_view REPORTED_VARIABLES_LIST = "REPORTED_VARIABLES";
constexpr std::string_view CONFIGURABLE_VARIABLES_LIST = "CONFIGURABLE_VARIABLES";
constexpr std::string_view GUI_VARIABLES_LIST = "GUI_VARIABLES";
constexpr std::array<std::string_view, 5> VARIABLE_LIST_NAMES = { SENDABLE_VARIABLES_LIST,
    REPORTABLE_VARIABLES_LIST, REPORTED_VARIABLES_LIST, CONFIGURABLE_VARIABLES_LIST,
    GUI_VARIABLES_LIST };

// Returns the length of the longest name in VARIABLE_LIST_NAMES.
static constexpr std::size_t longest_variable_list_name_length()
{
    std::size_t longest = 0;
    for (const std::string_view list_name : VARIABLE_LIST_NAMES) {
        longest = std::max(longest, list_name.size());
    }
    return longest;
}

static_assert(longest_variable_list_name_length() + all_variable_names_length()
            + MSDP_FRAMING_LENGTH
        < static_cast<std::size_t>(MAX_VARIABLE_LENGTH),
    "send_variable_list's variable lists are too long for MSDPSendList's MAX_VARIABLE_LENGTH.");

// Appends `name` (with a leading space if `list_length > 0`) to `out_list` without NUL-terminating
// it, and returns the new length. Caller must ensure `out_list` has enough room.
static std::size_t append_list_name(char* out_list, std::size_t list_length, std::string_view name)
{
    assert(out_list != nullptr);
    if (list_length != 0) {
        out_list[list_length] = ' ';
        ++list_length;
    }
    std::memcpy(out_list + list_length, name.data(), name.size());
    return list_length + name.size();
}

// Returns `text.size()` clamped to INT_MAX for safe use as a printf `%.*s` precision.
static int printf_precision(std::string_view text)
{
    constexpr std::size_t largest_precision = std::numeric_limits<int>::max();
    return static_cast<int>(std::min(text.size(), largest_precision));
}

// Public API functions that participate in once-per-process caller-bug logging.
enum class caller_function {
    set_number,
    set_string,
    set_table,
    set_array,
    flush,
    send,
    send_pair,
    send_list,
    mxp_send_tag,
    count,
};

// Display names matching `caller_function`, used in caller-bug log messages.
constexpr const char* CALLER_FUNCTION_NAMES[] = { "MSDPSetNumber", "MSDPSetString",
    "MSDPSetTable", "MSDPSetArray", "MSDPFlush", "MSDPSend", "MSDPSendPair", "MSDPSendList",
    "MXPSendTag" };

static_assert(std::size(CALLER_FUNCTION_NAMES) == static_cast<std::size_t>(caller_function::count),
    "CALLER_FUNCTION_NAMES does not name every caller_function.");

// Categories of invalid-argument bugs logged by public MSDP/MXP functions.
enum class caller_bug {
    invalid_variable, // variable_t outside (eMSDP_NONE, eMSDP_MAX).
    wrong_kind, // String variable passed to a number setter, or vice versa.
    null_text, // Null C-string pointer where text is required.
    too_long, // Input exceeds the function's length limit.
    count,
};

// Shared bitset slot for bugs not tied to a valid variable_t.
constexpr int SHARED_BUG_SLOT = eMSDP_MAX;

// Tracking slots per (caller_function, caller_bug): one per variable plus SHARED_BUG_SLOT.
constexpr std::size_t BUG_SLOTS = SHARED_BUG_SLOT + 1;

// Bitset tracking which (function, bug, slot) errors have already been logged.
static std::bitset<static_cast<std::size_t>(caller_function::count)
    * static_cast<std::size_t>(caller_bug::count) * BUG_SLOTS>
    logged_caller_bugs;

void ProtocolClearLoggedCallerBugs() { logged_caller_bugs.reset(); }

// Marks `(function, bug, slot)` as logged and returns true on the first occurrence.
static bool is_first_caller_bug(caller_function function, caller_bug bug, int slot)
{
    const std::size_t bug_index = static_cast<std::size_t>(function)
            * static_cast<std::size_t>(caller_bug::count)
        + static_cast<std::size_t>(bug);
    const std::size_t record_index = bug_index * BUG_SLOTS + static_cast<std::size_t>(slot);
    // Use operator[] rather than test()/set() to avoid exceptions; record_index is in bounds.
    if (logged_caller_bugs[record_index]) {
        return false;
    }
    logged_caller_bugs[record_index] = true;
    return true;
}

// Logs `bug` once per `(function, bug, variable)`. Invalid variables share SHARED_BUG_SLOT.
static void report_variable_bug_once(caller_function function, caller_bug bug, variable_t variable)
{
    const bool is_valid = variable > eMSDP_NONE && variable < eMSDP_MAX;
    int slot = SHARED_BUG_SLOT;
    if (is_valid) {
        slot = variable;
    }
    if (!is_first_caller_bug(function, bug, slot)) {
        return;
    }

    const char* problem = "was given a null value.";
    if (bug == caller_bug::invalid_variable) {
        problem = "is not an MSDP variable.";
    } else if (bug == caller_bug::wrong_kind && VARIABLE_NAME_TABLE[variable].is_string) {
        problem = "holds text, not a number.";
    } else if (bug == caller_bug::wrong_kind) {
        problem = "holds a number, not text.";
    }

    const char* function_name = CALLER_FUNCTION_NAMES[static_cast<int>(function)];
    char bug_text[128];
    if (is_valid) {
        const std::string_view name = VARIABLE_NAME_TABLE[variable].name;
        std::snprintf(bug_text, sizeof(bug_text), "%s: %.*s (%d) %s", function_name,
            printf_precision(name), name.data(), static_cast<int>(variable), problem);
    } else {
        std::snprintf(bug_text, sizeof(bug_text), "%s: variable %d %s", function_name,
            static_cast<int>(variable), problem);
    }
    report_bug(bug_text);
}

// Returns true if `variable` is in range; otherwise logs an invalid-variable bug once.
static bool is_valid_variable_for(caller_function function, variable_t variable)
{
    if (variable > eMSDP_NONE && variable < eMSDP_MAX) {
        return true;
    }
    report_variable_bug_once(function, caller_bug::invalid_variable, variable);
    return false;
}

// Validates that `variable` is in range and matches `wants_text` (string vs. integer).
// Logs a caller bug once on failure.
static bool is_settable_variable(caller_function function, variable_t variable, bool wants_text)
{
    if (!is_valid_variable_for(function, variable)) {
        return false;
    }

    if (VARIABLE_NAME_TABLE[variable].is_string != wants_text) {
        report_variable_bug_once(function, caller_bug::wrong_kind, variable);
        return false;
    }
    return true;
}

// Logs `text` once for the given `(function, bug)` pair.
static void report_call_bug_once(caller_function function, caller_bug bug, const char* text)
{
    if (is_first_caller_bug(function, bug, SHARED_BUG_SLOT)) {
        report_bug(text);
    }
}

static void negotiate(const descriptor_t* descriptor);
static void perform_handshake(const descriptor_t* descriptor, char command, char option);
static void perform_subnegotiation(
    const descriptor_t* descriptor, char option, const char* data, int size);
static void send_negotiation_sequence(const descriptor_t* descriptor, char command, char option);
static bool confirm_negotiation(
    const descriptor_t* descriptor, negotiated_t option, bool will_do, bool send_reply);

// Lists supported by the MSDP LIST command.
enum class msdp_list {
    commands, // COMMANDS: supported MSDP commands.
    lists, // LISTS: supported LIST names.
    sendable_variables, // SENDABLE_VARIABLES: all non-GUI variables.
    reportable_variables, // REPORTABLE_VARIABLES: same set as SENDABLE_VARIABLES.
    reported_variables, // REPORTED_VARIABLES: variables currently reported by this client.
    configurable_variables, // CONFIGURABLE_VARIABLES: client-writable variables.
    gui_variables, // GUI_VARIABLES: generic GUI layout variables.
    count, // Sentinel count of list kinds.
};

// Total number of supported MSDP LIST kinds.
constexpr std::size_t MSDP_LIST_COUNT = static_cast<std::size_t>(msdp_list::count);

// Tracks deduplicated requests collected from one MSDP or ATCP message.
// Requested variables are flushed once after parsing; each LIST is answered at most once.
struct msdp_message_requests {
    std::bitset<eMSDP_MAX> sends; // Variables requested via SEND.
    std::bitset<eMSDP_MAX> reports; // Non-character variables requested via REPORT.
    std::bitset<MSDP_LIST_COUNT> lists_answered; // LIST replies already sent, indexed by msdp_list.
    int commands = 0; // Commands processed so far in this message.
};

static void parse_msdp(const descriptor_t* descriptor, std::string_view payload);
static void execute_msdp_pair(const descriptor_t* descriptor, std::string_view name,
    std::string_view value, msdp_message_requests& requests);

static void parse_atcp(const descriptor_t* descriptor, std::string_view payload);

static void send_mssp(const descriptor_t* descriptor);

static char* find_mxp_tag_value(const char* tag, const char* text);

static const char* get_ansi_colour(bool background, int red, int green, int blue);
static const char* get_xterm_colour(bool background, int red, int green, int blue);
static bool is_valid_colour(std::string_view rgb_code);

static bool is_all_digits(std::string_view text);
static std::size_t msdp_sanitized_length(std::string_view value);
static char* msdp_write_sanitized(std::string_view value, char* out_text);
static void msdp_set_sanitized(
    msdp_variables_t& variables, variable_t variable, std::string_view value);

// Resets all ANSI text attributes.
static const char ANSI_CLEAR[] = "\033[0;00m";

// Normal-intensity ANSI foreground colours.
static const char ANSI_DARK_BLACK[] = "\033[0;30m";
static const char ANSI_DARK_RED[] = "\033[0;31m";
static const char ANSI_DARK_GREEN[] = "\033[0;32m";
static const char ANSI_DARK_YELLOW[] = "\033[0;33m";
static const char ANSI_DARK_BLUE[] = "\033[0;34m";
static const char ANSI_DARK_MAGENTA[] = "\033[0;35m";
static const char ANSI_DARK_CYAN[] = "\033[0;36m";
static const char ANSI_DARK_WHITE[] = "\033[0;37m";

// Bold/bright ANSI foreground colours (bold black renders as dark grey).
static const char ANSI_BOLD_BLACK[] = "\033[1;30m";
static const char ANSI_BOLD_RED[] = "\033[1;31m";
static const char ANSI_BOLD_GREEN[] = "\033[1;32m";
static const char ANSI_BOLD_YELLOW[] = "\033[1;33m";
static const char ANSI_BOLD_BLUE[] = "\033[1;34m";
static const char ANSI_BOLD_MAGENTA[] = "\033[1;35m";
static const char ANSI_BOLD_CYAN[] = "\033[1;36m";
static const char ANSI_BOLD_WHITE[] = "\033[1;37m";

// ANSI background colours (also enable bold foreground).
static const char ANSI_BACKGROUND_BLACK[] = "\033[1;40m";
static const char ANSI_BACKGROUND_RED[] = "\033[1;41m";
static const char ANSI_BACKGROUND_GREEN[] = "\033[1;42m";
static const char ANSI_BACKGROUND_YELLOW[] = "\033[1;43m";
static const char ANSI_BACKGROUND_BLUE[] = "\033[1;44m";
static const char ANSI_BACKGROUND_MAGENTA[] = "\033[1;45m";
static const char ANSI_BACKGROUND_CYAN[] = "\033[1;46m";
static const char ANSI_BACKGROUND_WHITE[] = "\033[1;47m";

protocol_t* ProtocolCreate()
{
    protocol_t* protocol;

    static bool table_checked = false;
    if (!table_checked) {
        table_checked = true;
        for (int variable_index = eMSDP_NONE + 1; variable_index < eMSDP_MAX; ++variable_index) {
            if (VARIABLE_NAME_TABLE[variable_index].variable != variable_index) {
                report_bug("MSDP: Variable table does not match the enums in the header.");
                break;
            }
        }
    }

    protocol = new protocol_t;
    protocol->write_oob = 0;
    protocol->option_states.fill(false);
    protocol->discarded_input_length = 0;
    protocol->read_mode = input_mode::text;
    protocol->reply_wait = mxp_reply_wait::none;
    protocol->input_overflow_logged = false;
    protocol->negotiated = false;
    protocol->mxp_blocked = false;
    protocol->pending_input_length = 0;
    protocol->pending_input.fill('\0');
    protocol->subnegotiation_input_length = 0;
    protocol->subnegotiation_input.fill('\0');
    protocol->ttype_enabled = false;
    protocol->echo_enabled = false;
    protocol->naws_enabled = false;
    protocol->charset_enabled = false;
    protocol->msdp_enabled = false;
    protocol->mssp_enabled = false;
    protocol->atcp_enabled = false;
    protocol->msp_enabled = false;
    protocol->mxp_enabled = false;
    protocol->mccp_enabled = false;
    protocol->eor_enabled = false;
    protocol->sga_enabled = false;
    protocol->xterm_256_support = eUNKNOWN;
    protocol->screen_width = 0;
    protocol->screen_height = 0;
    protocol->mxp_version = "Unknown";
    protocol->last_ttype = std::nullopt;
    // Populate SERVER_ID immediately so SEND/REPORT can answer it before login.
    protocol->variables.stored_text(eMSDP_SERVER_ID).assign(MUD_NAME);

    return protocol;
}

void ProtocolDestroy(protocol_t* protocol) { delete protocol; }

// Rounds `members_size` up to a multiple of `alignment`; used in static_asserts to ensure
// internal structs stay packed without unintended padding between fields.
static constexpr std::size_t unpadded_size(std::size_t members_size, std::size_t alignment)
{
    return (members_size + alignment - 1) / alignment * alignment;
}

msdp_variables_t::msdp_variables_t()
{
    // Here rather than after the class, since it reads the private fields.
    static_assert(sizeof(msdp_variables_t)
            == unpadded_size(sizeof(m_values) + sizeof(m_reported) + sizeof(m_dirty),
                alignof(msdp_variables_t)),
        "msdp_variables_t has padding between its fields.");

    m_reported.reset();
    // Start server variables dirty so defaults send (clients treat unsent stats as unsupported).
    m_dirty.reset();
    mark_server_variables_dirty();
    for (int variable_index = eMSDP_NONE + 1; variable_index < eMSDP_MAX; ++variable_index) {
        const variable_name_t& description = VARIABLE_NAME_TABLE[variable_index];
        msdp_value_t& value = m_values[variable_index];
        if (description.is_string) {
            std::string_view initial_text = "";
            if (description.default_text.has_value()) {
                initial_text = *description.default_text;
            } else if (description.configurable) {
                initial_text = "Unknown";
            }
            value.emplace<std::string>(initial_text);
        } else {
            value.emplace<int>(description.default_number);
        }
    }
}

const msdp_value_t& msdp_variables_t::value(variable_t variable) const
{
    return m_values[variable];
}

const std::string& msdp_variables_t::text(variable_t variable) const
{
    return std::get<std::string>(m_values[variable]);
}

int msdp_variables_t::number(variable_t variable) const
{
    return std::get<int>(m_values[variable]);
}

void msdp_variables_t::set_number(variable_t variable, int value)
{
    int& stored = stored_number(variable);
    if (stored != value) {
        stored = value;
        m_dirty[variable] = true;
    }
}

std::string& msdp_variables_t::text_to_change(variable_t variable)
{
    m_dirty[variable] = true;
    return stored_text(variable);
}

int& msdp_variables_t::stored_number(variable_t variable)
{
    return std::get<int>(m_values[variable]);
}

std::string& msdp_variables_t::stored_text(variable_t variable)
{
    return std::get<std::string>(m_values[variable]);
}

bool msdp_variables_t::is_reported(variable_t variable) const { return m_reported[variable]; }

bool msdp_variables_t::is_dirty(variable_t variable) const { return m_dirty[variable]; }

void msdp_variables_t::set_reported(variable_t variable, bool reported)
{
    m_reported[variable] = reported;
}

void msdp_variables_t::mark_dirty(variable_t variable) { m_dirty[variable] = true; }

void msdp_variables_t::mark_clean(variable_t variable) { m_dirty[variable] = false; }

void msdp_variables_t::report(variable_t variable)
{
    // Mark dirty even at default value so the client receives an initial value.
    m_reported[variable] = true;
    m_dirty[variable] = true;
}

void msdp_variables_t::unreport(variable_t variable)
{
    m_reported[variable] = false;
    m_dirty[variable] = false;
}

void msdp_variables_t::unreport_all()
{
    m_dirty &= ~m_reported;
    m_reported.reset();
}

void msdp_variables_t::mark_reported_dirty() { m_dirty |= m_reported; }

void msdp_variables_t::mark_server_variables_dirty()
{
    for (int variable_index = eMSDP_NONE + 1; variable_index < eMSDP_MAX; ++variable_index) {
        const variable_name_t& description = VARIABLE_NAME_TABLE[variable_index];
        if (!description.configurable && !description.gui) {
            m_dirty[variable_index] = true;
        }
    }
}

// What one step of ProtocolInput's scan tells its loop to do next.
enum class input_step {
    next_byte, // Continue to the next byte.
    stop, // Stop scanning; trailing incomplete sequence bytes are buffered for the next read.
    abandon, // Plain-text buffer filled with input remaining; discard this read's text and rest.
};

// Working state for a single ProtocolInput() call.
struct input_scan {
    const descriptor_t* descriptor; // Connection whose input is being parsed.
    protocol_t* protocol; // Non-null protocol state for `descriptor`.
    const char* data; // Combined buffer: previously buffered bytes followed by this read.
    char* command_text; // Plain-text output buffer (MAX_PROTOCOL_BUFFER + 1 bytes).
    char* subnegotiation; // Pointer to protocol->subnegotiation_input.
    int size; // Valid byte count in `data`.
    int position; // Index of the byte currently being inspected.
    int command_length; // Bytes written to `command_text` so far.
    int subnegotiation_length; // Bytes accumulated in `subnegotiation` so far.
};

static_assert(sizeof(input_scan)
        == unpadded_size(sizeof(input_scan::descriptor) + sizeof(input_scan::protocol)
                + sizeof(input_scan::data) + sizeof(input_scan::command_text)
                + sizeof(input_scan::subnegotiation) + sizeof(input_scan::size)
                + sizeof(input_scan::position) + sizeof(input_scan::command_length)
                + sizeof(input_scan::subnegotiation_length),
            alignof(input_scan)),
    "input_scan has padding between its fields.");

// Returns true if at least `count` bytes follow `scan.position` in `scan.data`.
static bool has_bytes_after(const input_scan& scan, int count)
{
    return (scan.position + count) < scan.size;
}

// Saves `count` trailing bytes (<= PENDING_INPUT_CAPACITY) for the next read and stops scanning.
static input_step hold_for_next_read(input_scan& scan, int count)
{
    std::memcpy(scan.protocol->pending_input.data(), scan.data + scan.position, count);
    scan.protocol->pending_input_length = count;
    return input_step::stop;
}

// Which ProtocolInput() buffer limit was exceeded.
enum class input_overflow {
    whole_read, // Incoming read exceeded MAX_PROTOCOL_BUFFER bytes.
    text, // Plain-text buffer filled (MAX_PROTOCOL_BUFFER bytes) with more input remaining.
    subnegotiation, // Subnegotiation payload reached MAX_PROTOCOL_BUFFER bytes.
};

// Returns the human-readable phrase for `overflow` used in overflow log messages.
static const char* input_overflow_cause(input_overflow overflow)
{
    switch (overflow) {
    case input_overflow::whole_read:
        return "a read";
    case input_overflow::text:
        return "the text of a read";
    case input_overflow::subnegotiation:
        return "a subnegotiation";
    }
    return "input";
}

// Logs an input buffer overflow for `descriptor` at most once per connection.
static void report_input_overflow_once(const descriptor_t* descriptor, input_overflow overflow)
{
    protocol_t* protocol = descriptor->pProtocol;
    if (protocol->input_overflow_logged) {
        return;
    }

    protocol->input_overflow_logged = true;
    const char* cause = input_overflow_cause(overflow);
    constexpr int host_size = static_cast<int>(sizeof(descriptor->host));
    char bug_text[256];
    std::snprintf(bug_text, sizeof(bug_text),
        "ProtocolInput: %s from descriptor %d (%.*s) was too long for its buffer and dropped; "
        "later input too long on this connection is not logged.",
        cause, descriptor->descriptor, host_size, descriptor->host);
    report_bug(bug_text);
}

// Logs a plain-text buffer overflow (once) and signals the loop to abandon the rest of the read.
static input_step abandon_full_read(const input_scan& scan)
{
    report_input_overflow_once(scan.descriptor, input_overflow::text);
    return input_step::abandon;
}

// Drops an oversized subnegotiation, logs the overflow once, and enters discard mode until it ends.
static void abandon_full_subnegotiation(input_scan& scan)
{
    report_input_overflow_once(scan.descriptor, input_overflow::subnegotiation);
    scan.protocol->read_mode = input_mode::discarding;
    scan.protocol->discarded_input_length = 0;
    scan.subnegotiation_length = 0;
    scan.protocol->subnegotiation_input_length = 0;
    scan.protocol->subnegotiation_input[0] = '\0';
}

// Returns true for the bytes that end a typed line.
static bool is_line_end(char input_byte) { return input_byte == '\r' || input_byte == '\n'; }

// Steps `protocol->reply_wait` past one typed byte and returns false if the byte is a line end
// to drop. Clients wrap their <VERSION> reply in line ends (Mudlet sends "\n<reply>\n"), and a
// blank line at the login prompt disconnects the player, so those line ends must not reach the
// game.
static bool passes_mxp_reply_wait(protocol_t* protocol, char input_byte)
{
    assert(protocol != nullptr);
    const bool line_end = is_line_end(input_byte);
    switch (protocol->reply_wait) {
    case mxp_reply_wait::none:
        return true;
    case mxp_reply_wait::awaiting_reply:
        if (!line_end) {
            protocol->reply_wait = mxp_reply_wait::awaiting_reply_in_line;
        }
        return !line_end;
    case mxp_reply_wait::awaiting_reply_in_line:
        if (line_end) {
            protocol->reply_wait = mxp_reply_wait::dropping_line_ends;
        }
        return true;
    case mxp_reply_wait::dropping_line_ends:
        if (!line_end) {
            protocol->reply_wait = mxp_reply_wait::none;
        }
        return !line_end;
    }
    return true;
}

// Returns true if `scan.position` starts an escaped literal 0xFF (`IAC IAC`).
static bool is_doubled_iac_at(const input_scan& scan)
{
    return scan.data[scan.position] == TELNET_IAC && has_bytes_after(scan, 1)
        && scan.data[scan.position + 1] == TELNET_IAC;
}

// Appends one literal 0xFF byte for `IAC IAC` to the active buffer and skips the second IAC.
static input_step append_literal_iac(input_scan& scan)
{
    if (scan.protocol->read_mode == input_mode::subnegotiation) {
        scan.subnegotiation[scan.subnegotiation_length++] = TELNET_IAC;
    } else if (passes_mxp_reply_wait(scan.protocol, TELNET_IAC)) {
        scan.command_text[scan.command_length++] = TELNET_IAC;
    }
    ++scan.position;
    return input_step::next_byte;
}

// Finishes a subnegotiation at `IAC SE`, dispatches it if it has an option byte plus payload,
// resets the subnegotiation buffer, and advances `scan.position` onto the SE byte.
static void end_subnegotiation(input_scan& scan)
{
    ++scan.position;
    scan.protocol->read_mode = input_mode::text;
    scan.subnegotiation[scan.subnegotiation_length] = '\0';
    if (scan.subnegotiation_length >= 2) {
        perform_subnegotiation(scan.descriptor, scan.subnegotiation[0], &scan.subnegotiation[1],
            scan.subnegotiation_length - 1);
    }
    scan.subnegotiation_length = 0;
    scan.protocol->subnegotiation_input_length = 0;
}

// Handles one byte while inside a subnegotiation: ends on `IAC SE`, buffers a trailing `IAC`
// (which may start `IAC SE` on the next read), and appends all other bytes to the payload.
static input_step read_subnegotiation_byte(input_scan& scan)
{
    if (scan.data[scan.position] == TELNET_IAC) {
        if (!has_bytes_after(scan, 1)) {
            return hold_for_next_read(scan, 1);
        }
        if (scan.data[scan.position + 1] == TELNET_SE) {
            end_subnegotiation(scan);
            return input_step::next_byte;
        }
    }
    scan.subnegotiation[scan.subnegotiation_length++] = scan.data[scan.position];
    return input_step::next_byte;
}

// Returns true if `scan.position` is an ESC with fewer than 3 bytes after it in this read.
static bool is_escape_in_last_three_bytes(const input_scan& scan)
{
    return scan.data[scan.position] == ANSI_ESCAPE && !has_bytes_after(scan, 3);
}

// Buffers a trailing ESC sequence that could be a split MXP line tag (`ESC [ <digit> z`);
// drops the ESC if the following bytes cannot form an MXP line tag.
static input_step read_escape_near_end(input_scan& scan)
{
    const char* escape = scan.data + scan.position;
    const int remaining = scan.size - scan.position;
    const bool may_start_mxp_line_tag = remaining == 1 || (remaining >= 2 && escape[1] == '[')
        || (remaining >= 3 && escape[1] == '[' && ascii::is_digit(escape[2]));
    if (may_start_mxp_line_tag) {
        return hold_for_next_read(scan, remaining);
    }
    return input_step::next_byte;
}

// Returns true if `data[position..]` begins with an MXP line tag (`ESC [ <digit> z`).
static bool is_mxp_line_tag_at(const char* data, int position, int size)
{
    const bool has_three_more = (position + 3) < size;
    return data[position] == ANSI_ESCAPE && has_three_more && data[position + 1] == '['
        && ascii::is_digit(data[position + 2]) && data[position + 3] == 'z';
}

// Client capability/identity variables populated automatically during telnet/MXP negotiation.
constexpr std::array<variable_t, 6> DETECTED_VARIABLES = { eMSDP_CLIENT_NAME, eMSDP_CLIENT_VERSION,
    eMSDP_ANSI_COLORS, eMSDP_XTERM_256_COLORS, eMSDP_UTF_8, eMSDP_MXP };

// Flushes any dirty, due variables in DETECTED_VARIABLES immediately so clients that reported
// them before detection finished receive the updated values right away.
static void flush_detected_variables(const descriptor_t* descriptor)
{
    for (const variable_t variable : DETECTED_VARIABLES) {
        MSDPFlush(descriptor, variable);
    }
}

// Marks the client as supporting xterm 256 colours.
static void enable_xterm_256(protocol_t* protocol)
{
    assert(protocol != nullptr);
    protocol->variables.set_number(eMSDP_XTERM_256_COLORS, 1);
    protocol->xterm_256_support = eYES;
}

// Sets 256-colour support by comparing `version` >= `first_version` as strings.
static void apply_minimum_256_colour_version(
    protocol_t* protocol, const char* version, const char* first_version)
{
    assert(protocol != nullptr);
    assert(version != nullptr);
    assert(first_version != nullptr);
    if (std::strcmp(version, first_version) >= 0) {
        enable_xterm_256(protocol);
    } else {
        protocol->xterm_256_support = eNO;
    }
}

// Parses an MXP `<VERSION ...>` reply: updates CLIENT_NAME, CLIENT_VERSION, MXP version, and
// 256-colour support, flushes detected variables, and prints the MXP version info line if known.
static void apply_mxp_version_reply(
    const descriptor_t* descriptor, protocol_t* protocol, const char* tag_text)
{
    assert(protocol != nullptr);
    char* tag_value = find_mxp_tag_value("CLIENT=", tag_text);
    if (tag_value != nullptr) {
        // Override any earlier client name because MXP <VERSION> replies are harder to spoof.
        msdp_set_sanitized(protocol->variables, eMSDP_CLIENT_NAME, tag_value);
    }

    tag_value = find_mxp_tag_value("VERSION=", tag_text);
    if (tag_value != nullptr) {
        const std::string& client_name = protocol->variables.text(eMSDP_CLIENT_NAME);

        msdp_set_sanitized(protocol->variables, eMSDP_CLIENT_VERSION, tag_value);

        if (ascii::equals_ignoring_case("MUSHCLIENT", client_name)) {
            apply_minimum_256_colour_version(protocol, tag_value, "4.02");
        } else if (ascii::equals_ignoring_case("CMUD", client_name)) {
            apply_minimum_256_colour_version(protocol, tag_value, "3.04");
        } else if (ascii::equals_ignoring_case("ATLANTIS", client_name)) {
            // All Atlantis versions that answer <VERSION> support 256 colours.
            enable_xterm_256(protocol);
        }
    }

    tag_value = find_mxp_tag_value("MXP=", tag_text);
    if (tag_value != nullptr) {
        protocol->mxp_version.assign(tag_value);
    }

    flush_detected_variables(descriptor);

    if (protocol->mxp_version != "Unknown") {
        char message[MXP_BUFFER_SIZE];
        send_to_client(descriptor, "\n");
        std::snprintf(message, sizeof(message), "MXP version %.*s detected and enabled.\r\n",
            printf_precision(protocol->mxp_version), protocol->mxp_version.data());
        send_info_message(descriptor, message);
    }
}

// Appends the typed byte at `scan.position` to the plain text, dropping NUL bytes (e.g., telnet
// CR NUL, so they do not truncate following input in this read) and line ends wrapped around
// the MXP <VERSION> reply.
static input_step append_typed_byte(input_scan& scan)
{
    const char input_byte = scan.data[scan.position];
    if (input_byte != '\0' && passes_mxp_reply_wait(scan.protocol, input_byte)) {
        scan.command_text[scan.command_length++] = input_byte;
    }
    return input_step::next_byte;
}

// Parses a telnet command starting at `IAC`: enters subnegotiation on `IAC SB`, dispatches
// `DO`/`DONT`/`WILL`/`WONT` handshakes, and ignores other 2-byte commands. Buffers incomplete
// sequences at the end of the read.
static input_step read_telnet_command(input_scan& scan)
{
    if (!has_bytes_after(scan, 1)) {
        return hold_for_next_read(scan, 1);
    }

    const char command = scan.data[scan.position + 1];
    switch (command) {
    case TELNET_SB:
        ++scan.position;
        scan.protocol->read_mode = input_mode::subnegotiation;
        return input_step::next_byte;

    case TELNET_DO:
    case TELNET_DONT:
    case TELNET_WILL:
    case TELNET_WONT:
        if (!has_bytes_after(scan, 2)) {
            return hold_for_next_read(scan, 2);
        }
        perform_handshake(scan.descriptor, command, scan.data[scan.position + 2]);
        scan.position += 2;
        return input_step::next_byte;

    default:
        ++scan.position;
        return input_step::next_byte;
    }
}

// Enters input_mode::mxp_line_tag at an MXP line tag (`ESC [ <digit> z`), leaving
// `scan.position` on the `z` so the caller's loop increment moves to the tag text.
static input_step start_mxp_line_tag(input_scan& scan)
{
    constexpr int line_tag_prefix_last = 3;
    scan.position += line_tag_prefix_last;
    scan.protocol->read_mode = input_mode::mxp_line_tag;
    scan.protocol->mxp_tag_input.clear();
    return input_step::next_byte;
}

// Parses the accumulated MXP line tag as a <VERSION> reply and returns to text mode. When the reply
// was awaited, the line ends that directly follow it are dropped.
static void finish_mxp_line_tag(const descriptor_t* descriptor, protocol_t* protocol)
{
    assert(protocol != nullptr);
    protocol->mxp_tag_input.push_back('>');
    protocol->read_mode = input_mode::text;
    if (protocol->reply_wait != mxp_reply_wait::none) {
        protocol->reply_wait = mxp_reply_wait::dropping_line_ends;
    }
    apply_mxp_version_reply(descriptor, protocol, protocol->mxp_tag_input.c_str());
    protocol->mxp_tag_input.clear();
}

// Drops a partial MXP line tag without reading it as a reply and returns to text mode.
static void abandon_mxp_line_tag(protocol_t* protocol)
{
    assert(protocol != nullptr);
    protocol->mxp_tag_input.clear();
    protocol->read_mode = input_mode::text;
}

// Reads an IAC inside an MXP line tag: `IAC IAC` adds one literal 0xFF to the tag; any other
// telnet command abandons the tag and is read as a telnet command. A trailing IAC is held for
// the next read.
static input_step read_mxp_line_tag_iac(input_scan& scan)
{
    if (!has_bytes_after(scan, 1)) {
        return hold_for_next_read(scan, 1);
    }

    if (is_doubled_iac_at(scan)) {
        ++scan.position;
        if (scan.protocol->mxp_tag_input.size() < static_cast<std::size_t>(MAX_MXP_TAG_LENGTH)) {
            scan.protocol->mxp_tag_input.push_back(TELNET_IAC);
        }
        return input_step::next_byte;
    }

    abandon_mxp_line_tag(scan.protocol);
    return read_telnet_command(scan);
}

// Reads one byte of an MXP line tag, across reads if need be. `>` ends the tag; a line end ends
// it too and is then a typed line end (dropped when the reply was awaited). A tag reaching
// MAX_MXP_TAG_LENGTH bytes ends at the next byte, which is dropped. An IAC is read by
// read_mxp_line_tag_iac().
static input_step read_mxp_line_tag_byte(input_scan& scan)
{
    protocol_t* protocol = scan.protocol;
    const char input_byte = scan.data[scan.position];
    if (input_byte == TELNET_IAC) {
        return read_mxp_line_tag_iac(scan);
    }

    if (is_line_end(input_byte)) {
        finish_mxp_line_tag(scan.descriptor, protocol);
        return append_typed_byte(scan);
    }

    const bool tag_has_room
        = protocol->mxp_tag_input.size() < static_cast<std::size_t>(MAX_MXP_TAG_LENGTH);
    if (input_byte != '>' && tag_has_room) {
        protocol->mxp_tag_input.push_back(input_byte);
        return input_step::next_byte;
    }

    finish_mxp_line_tag(scan.descriptor, protocol);
    return input_step::next_byte;
}

// Adds `count` to the discarded-byte total and returns to normal text mode once
// MAX_DISCARDED_INPUT_LENGTH bytes have been dropped.
static void count_discarded_bytes(protocol_t* protocol, int count)
{
    protocol->discarded_input_length += count;
    if (protocol->discarded_input_length >= MAX_DISCARDED_INPUT_LENGTH) {
        protocol->read_mode = input_mode::text;
    }
}

// Discards bytes after an oversized subnegotiation:
// - `IAC SE` ends discard mode.
// - `IAC IAC` is skipped as an escaped data byte (counts as 2 discarded bytes).
// - A trailing `IAC` is buffered for the next read.
// - Any other `IAC <cmd>` ends discard mode and is parsed as a normal telnet command.
static input_step read_discarded_byte(input_scan& scan)
{
    if (scan.data[scan.position] != TELNET_IAC) {
        count_discarded_bytes(scan.protocol, 1);
        return input_step::next_byte;
    }

    if (!has_bytes_after(scan, 1)) {
        return hold_for_next_read(scan, 1);
    }

    const char command = scan.data[scan.position + 1];
    if (command == TELNET_SE) {
        scan.protocol->read_mode = input_mode::text;
        ++scan.position;
        return input_step::next_byte;
    }

    if (command == TELNET_IAC) {
        ++scan.position;
        count_discarded_bytes(scan.protocol, 2);
        return input_step::next_byte;
    }

    scan.protocol->read_mode = input_mode::text;
    return read_telnet_command(scan);
}

// Dispatches the byte (or multi-byte sequence) at `scan.position`, advancing `scan.position` to
// the last consumed byte. Overflow guards run before any write, and discard mode runs before
// `IAC IAC` so discarded escaped bytes are dropped rather than buffered.
static input_step read_input_byte(input_scan& scan)
{
    if (scan.subnegotiation_length >= MAX_PROTOCOL_BUFFER) {
        abandon_full_subnegotiation(scan);
    }

    if (scan.command_length >= MAX_PROTOCOL_BUFFER) {
        return abandon_full_read(scan);
    }

    const protocol_t* protocol = scan.protocol;
    if (protocol->read_mode == input_mode::discarding) {
        return read_discarded_byte(scan);
    }

    if (protocol->read_mode == input_mode::mxp_line_tag) {
        return read_mxp_line_tag_byte(scan);
    }

    if (is_doubled_iac_at(scan)) {
        return append_literal_iac(scan);
    }

    if (protocol->read_mode == input_mode::subnegotiation) {
        return read_subnegotiation_byte(scan);
    }

    if (protocol->mxp_enabled && is_escape_in_last_three_bytes(scan)) {
        return read_escape_near_end(scan);
    }

    if (protocol->mxp_enabled && is_mxp_line_tag_at(scan.data, scan.position, scan.size)) {
        return start_mxp_line_tag(scan);
    }

    if (scan.data[scan.position] == TELNET_IAC) {
        return read_telnet_command(scan);
    }

    return append_typed_byte(scan);
}

// NUL-terminates both buffers, persists any open subnegotiation length, and appends the parsed
// plain text to `out_text`.
static void finish_input_scan(const input_scan& scan, char* out_text)
{
    assert(out_text != nullptr);
    scan.subnegotiation[scan.subnegotiation_length] = '\0';
    scan.command_text[scan.command_length] = '\0';
    if (scan.protocol->read_mode == input_mode::subnegotiation) {
        scan.protocol->subnegotiation_input_length = scan.subnegotiation_length;
    } else {
        scan.protocol->subnegotiation_input_length = 0;
    }

    std::strcat(out_text, scan.command_text);
}

void ProtocolInput(const descriptor_t* descriptor, const char* data, int size, char* out_text)
{
    if (data != nullptr && size > 0) {
        ProtocolInput(descriptor, std::string_view(data, static_cast<std::size_t>(size)), out_text);
    }
}

void ProtocolInput(const descriptor_t* descriptor, std::string_view input, char* out_text)
{
    static char command_text[MAX_PROTOCOL_BUFFER + 1];

    protocol_t* protocol = protocol_of(descriptor);
    if (protocol == nullptr || input.empty() || out_text == nullptr) {
        return;
    }
    if (input.size() > static_cast<std::size_t>(MAX_PROTOCOL_BUFFER)) {
        report_input_overflow_once(descriptor, input_overflow::whole_read);
        return;
    }

    input_scan scan { };
    scan.descriptor = descriptor;
    scan.protocol = protocol;
    scan.data = input.data();
    scan.size = static_cast<int>(input.size());
    scan.command_text = command_text;
    scan.subnegotiation = protocol->subnegotiation_input.data();
    if (protocol->read_mode == input_mode::subnegotiation) {
        scan.subnegotiation_length = protocol->subnegotiation_input_length;
    }

    // `input.size() <= MAX_PROTOCOL_BUFFER` above guarantees both fit in `combined`.
    char combined[MAX_PROTOCOL_BUFFER + PENDING_INPUT_CAPACITY];
    if (protocol->pending_input_length > 0) {
        std::memcpy(combined, protocol->pending_input.data(), protocol->pending_input_length);
        std::memcpy(combined + protocol->pending_input_length, scan.data, scan.size);
        scan.data = combined;
        scan.size += protocol->pending_input_length;
        protocol->pending_input_length = 0;
    }

    for (scan.position = 0; scan.position < scan.size; ++scan.position) {
        const input_step step = read_input_byte(scan);
        if (step == input_step::abandon) {
            return;
        }
        if (step == input_step::stop) {
            break;
        }
    }

    finish_input_scan(scan, out_text);
}

// Returns true if MXP may be sent: the client agreed to MXP and MSDP's MXP is on. Input reads
// <VERSION> replies on `mxp_enabled` alone, on purpose, so a client that turned MXP output off
// over MSDP is still understood.
static bool sends_mxp(const protocol_t* protocol)
{
    assert(protocol != nullptr);
    return protocol->mxp_enabled && protocol->variables.number(eMSDP_MXP) != 0;
}

// Output expansions for `\t` formatting codes.
constexpr std::string_view TAB_TEXT = "\t";
constexpr std::string_view MSP_TRIGGER = "!!";
constexpr std::string_view MSP_SOUND_PREFIX = "SOUND(";
constexpr std::string_view MXP_TAG_START = "\033[1z<";
constexpr std::string_view MXP_TAG_END = ">\033[7z";
constexpr std::string_view LINK_START = "\033[1z<send>\033[7z";
constexpr std::string_view LINK_END = "\033[1z</send>\033[7z";

// Max payload length stored from a `\t[...]` code (e.g., a Unicode fallback string).
constexpr int MAX_BRACKET_TEXT_LENGTH = 7;

static_assert(RGB_COLOUR_CODE_LENGTH <= MAX_BRACKET_TEXT_LENGTH,
    "An RGB colour code does not fit a \\t[...] code's text.");

// Maps a single-letter `\t<letter>` shorthand to its 4-character ColourRGB() code.
struct colour_letter {
    char letter; // Shorthand letter following `\t`.
    std::string_view rgb_code; // Equivalent ColourRGB() code (e.g. "F200").
};

static_assert(sizeof(colour_letter)
        == unpadded_size(sizeof(colour_letter::letter) + sizeof(colour_letter::rgb_code),
            alignof(colour_letter)),
    "colour_letter has padding between its fields.");

constexpr colour_letter COLOUR_LETTERS[] = {
    { 'r', "F200" },
    { 'R', "F500" },
    { 'g', "F020" },
    { 'G', "F050" },
    { 'y', "F220" },
    { 'Y', "F550" },
    { 'b', "F002" },
    { 'B', "F005" },
    { 'm', "F202" },
    { 'M', "F505" },
    { 'c', "F022" },
    { 'C', "F055" },
    { 'w', "F222" },
    { 'W', "F555" },
    { 'a', "F014" },
    { 'A', "F025" },
    { 'j', "F031" },
    { 'J', "F052" },
    { 'l', "F140" },
    { 'L', "F250" },
    { 'o', "F520" },
    { 'O', "F530" },
    { 'p', "F301" },
    { 'P', "F502" },
    { 't', "F210" },
    { 'T', "F321" },
    { 'v', "F104" },
    { 'V', "F205" },
};

// Working state for a single ProtocolOutput() expansion pass.
struct output_scan {
    const descriptor_t* descriptor; // Target connection.
    protocol_t* protocol; // Non-null protocol state for `descriptor`.
    const char* text; // Input text being expanded.
    std::size_t text_size; // Length of `text`.
    std::size_t position; // Current read index in `text`.
    char* result; // Output buffer (MAX_OUTPUT_BUFFER + 1 bytes).
    int result_length; // Bytes written to `result` so far.
    bool in_mxp_tag; // True after emitting MXP_TAG_START until the matching `>`.
    bool reached_end; // True once a code hits end-of-input or NUL, halting the loop.

    // Returns `text[text_position]`, or `'\0'` if past `text_size`.
    char at(std::size_t text_position) const
    {
        if (text_position < text_size) {
            return text[text_position];
        }
        return '\0';
    }

    // Returns the character at `position`, or `'\0'` at end-of-input.
    char current() const
    {
        return at(position);
    }

    // Returns the current character and advances `position` by 1.
    char take()
    {
        const char character = current();
        ++position;
        return character;
    }

    // Returns up to `count` characters starting at `position` (clamped to `text_size`) and
    // advances `position` by `count`. Callers must verify bounds via `at()` beforehand.
    std::string_view take_many(std::size_t count)
    {
        std::string_view taken;
        if (position < text_size) {
            taken = std::string_view(text + position, std::min(count, text_size - position));
        }
        position += count;
        return taken;
    }
};

static_assert(sizeof(output_scan)
        == unpadded_size(sizeof(output_scan::descriptor) + sizeof(output_scan::protocol)
                + sizeof(output_scan::text) + sizeof(output_scan::text_size)
                + sizeof(output_scan::position) + sizeof(output_scan::result)
                + sizeof(output_scan::result_length) + sizeof(output_scan::in_mxp_tag)
                + sizeof(output_scan::reached_end),
            alignof(output_scan)),
    "output_scan has padding between its fields.");

// Policy for `\t[...]` characters that exceed the caller's destination buffer.
enum class bracket_overflow {
    skip, // Keep scanning until `]` without storing excess characters.
    stop, // Stop scanning immediately on the first character that does not fit.
};

// Result of reading the body of a `\t[...]` code.
struct bracket_text {
    bool closed; // True if a closing `]` was found.
    bool fits; // True if the entire body fit within the requested capacity.
};

static_assert(sizeof(bracket_text)
        == unpadded_size(sizeof(bracket_text::closed) + sizeof(bracket_text::fits),
            alignof(bracket_text)),
    "bracket_text has padding between its fields.");

// Appends `text` to `scan.result`, stopping if `result_length` reaches MAX_OUTPUT_BUFFER.
static void append_output(output_scan& scan, std::string_view text)
{
    for (std::size_t copy_index = 0;
        copy_index < text.size() && scan.result_length < MAX_OUTPUT_BUFFER; ++copy_index) {
        scan.result[scan.result_length++] = text[copy_index];
    }
}

// Formats a malformed-code error (up to 255 chars) and writes it to the server log.
static void report_code_bug(const char* format, ...)
{
    assert(format != nullptr);
    constexpr std::size_t bug_text_size = 256;
    char bug_text[bug_text_size];
    std::va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(bug_text, sizeof(bug_text), format, arguments);
    va_end(arguments);
    report_bug(bug_text);
}

static_assert(RGB_COLOUR_CODE_LENGTH > 1 && MAX_BRACKET_TEXT_LENGTH > 0,
    "read_bracket_text's capacities must be positive.");

// Reads a `\t[...]` payload up to `]` (or end-of-input, or overflow when `overflow == stop`),
// copying at most `capacity` bytes into caller-zeroed `out_text`.
static bracket_text read_bracket_text(
    output_scan& scan, char* out_text, std::size_t capacity, bracket_overflow overflow)
{
    assert(out_text != nullptr);
    // In `stop` mode, look at most one character past `capacity` to detect overflow.
    std::size_t length_limit = std::string_view::npos;
    if (overflow == bracket_overflow::stop) {
        length_limit = capacity + 1;
    }

    bracket_text read { false, true };
    std::size_t text_length = 0;
    while (text_length < length_limit) {
        const char character = scan.at(scan.position + text_length);
        if (character == ']') {
            read.closed = true;
            break;
        }

        if (character == '\0') {
            break;
        }
        ++text_length;
    }
    read.fits = text_length <= capacity;

    // `skip` consumes the full text up to `]`; `stop` consumes only what was stored.
    std::size_t taken_length = text_length;
    if (overflow == bracket_overflow::stop) {
        taken_length = std::min(text_length, capacity);
    }
    const std::string_view taken = scan.take_many(taken_length);
    taken.copy(out_text, capacity);
    return read;
}

// Expands `\t[U<code>/<fallback>]` (starting on `U`/`u`): emits UTF-8 if enabled, else fallback.
static void append_unicode_code(output_scan& scan)
{
    char fallback_text[MAX_BRACKET_TEXT_LENGTH + 1] = { '\0' };
    int code_point = 0;

    ++scan.position;
    while (ascii::is_digit(scan.current())) {
        code_point *= 10;
        code_point += scan.take() - '0';
    }

    if (scan.current() == '/') {
        ++scan.position;
    }

    const bracket_text read = read_bracket_text(
        scan, fallback_text, MAX_BRACKET_TEXT_LENGTH, bracket_overflow::skip);
    if (!read.closed) {
        report_code_bug(
            "BUG: Unicode substitute '%s' wasn't terminated with ']'.", fallback_text);
    } else if (!read.fits) {
        report_code_bug("BUG: Unicode substitute '%s' truncated.  Missing ']'?", fallback_text);
    } else if (scan.protocol->variables.number(eMSDP_UTF_8) != 0) {
        const std::string_view utf_8_text = UnicodeGet(code_point);
        append_output(scan, utf_8_text);
    } else {
        append_output(scan, fallback_text);
    }

    scan.reached_end = !read.closed;
}

// Expands `\t[F<rgb>]` or `\t[B<rgb>]` (starting on `F`/`B`), logging malformed codes.
static void append_rgb_code(output_scan& scan)
{
    char code_text[MAX_BRACKET_TEXT_LENGTH + 1] = { '\0' };

    code_text[0] = scan.take();
    const bracket_text read = read_bracket_text(
        scan, &code_text[1], RGB_COLOUR_CODE_LENGTH - 1, bracket_overflow::stop);

    const char* layer_name = "back";
    if (ascii::to_lower(code_text[0]) == 'f') {
        layer_name = "fore";
    }

    if (!read.closed || !read.fits) {
        report_code_bug("BUG: RGB %sground colour '%s' wasn't terminated with ']'.",
            layer_name, &code_text[1]);
        // Only halt the scan if we hit end-of-input (unclosed and within capacity).
        scan.reached_end = read.fits;
    } else if (!is_valid_colour(code_text)) {
        report_code_bug("BUG: RGB %sground colour '%s' invalid (each digit must be "
                        "in the range 0-5).",
            layer_name, &code_text[1]);
    } else {
        const std::string_view colour_text = ColourRGB(scan.descriptor, code_text);
        append_output(scan, colour_text);
    }
}

// Handles `\t[X<version>]` (starting on `X`): sets `mxp_blocked` unless the client's MXP version
// compares >= `<version>` as strings (cleared by append_mxp_code()).
static void apply_required_mxp_version(output_scan& scan)
{
    char version_text[MAX_BRACKET_TEXT_LENGTH + 1] = { '\0' };

    ++scan.position;
    const bracket_text read = read_bracket_text(
        scan, version_text, MAX_BRACKET_TEXT_LENGTH, bracket_overflow::skip);
    if (!read.closed) {
        report_code_bug(
            "BUG: Required MXP version '%s' wasn't terminated with ']'.", version_text);
    } else if (!read.fits) {
        report_code_bug("BUG: Required MXP version '%s' too long.  Missing ']'?", version_text);
    } else {
        const bool mxp_version_unknown = scan.protocol->mxp_version == "Unknown";
        const bool mxp_version_too_low
            = mxp_version_unknown || scan.protocol->mxp_version.compare(version_text) < 0;
        scan.protocol->mxp_blocked = mxp_version_too_low;
    }

    scan.reached_end = !read.closed;
}

// Dispatches a `\t[...]` bracket code (starting on `[`) by its type letter (`U`/`F`/`B`/`X`).
static void append_bracket_code(output_scan& scan)
{
    ++scan.position;
    const char code_letter = ascii::to_lower(scan.current());
    if (code_letter == 'u') {
        append_unicode_code(scan);
    } else if (code_letter == 'f' || code_letter == 'b') {
        append_rgb_code(scan);
    } else if (code_letter == 'x') {
        apply_required_mxp_version(scan);
    } else if (code_letter == '\0') {
        scan.reached_end = true;
    }
}

// Handles MXP `\t(`, `\t)`, and `\t<` codes. Emits MXP only when enabled and not blocked by
// `\t[X...]`; strips blocked/disabled `\t<...>` tags up to `>`. `\t)` and `\t<` clear the block.
static void append_mxp_code(output_scan& scan, char code)
{
    const bool mxp_allowed = !scan.protocol->mxp_blocked && sends_mxp(scan.protocol);
    if (code == '(') {
        if (mxp_allowed) {
            append_output(scan, LINK_START);
        }
        return;
    }

    if (code == ')') {
        if (mxp_allowed) {
            append_output(scan, LINK_END);
        }
    } else if (mxp_allowed) {
        append_output(scan, MXP_TAG_START);
        scan.in_mxp_tag = true;
    } else {
        while (scan.current() != '\0' && scan.current() != '>') {
            ++scan.position;
        }
        scan.reached_end = scan.current() == '\0';
    }
    scan.protocol->mxp_blocked = false;
}

// Expands a single-letter `\t<letter>` colour code; unrecognized letters produce no output.
static void append_colour_code(output_scan& scan, char letter)
{
    for (const colour_letter& colour : COLOUR_LETTERS) {
        if (colour.letter == letter) {
            const std::string_view colour_text = ColourRGB(scan.descriptor, colour.rgb_code);
            append_output(scan, colour_text);
            return;
        }
    }
}

// Dispatches the formatting code character immediately following `\t`; unknown codes are dropped.
static void append_output_code(output_scan& scan)
{
    const char code = scan.current();
    switch (code) {
    case '\t':
        append_output(scan, TAB_TEXT);
        break;
    case 'n':
        append_output(scan, ANSI_CLEAR);
        break;
    case '(':
    case ')':
    case '<':
        append_mxp_code(scan, code);
        break;
    case '[':
        append_bracket_code(scan);
        break;
    case '!':
        append_output(scan, MSP_TRIGGER);
        break;
    case '\0':
        scan.reached_end = true;
        break;
    default:
        append_colour_code(scan, code);
        break;
    }
}

// Returns true if `scan.position` is the second `!` of a literal "!!SOUND(" (case-insensitive)
// in plain text, so it can be defanged to "!?SOUND(".
static bool is_old_msp_trigger_at(const output_scan& scan)
{
    if (scan.position == 0 || scan.at(scan.position - 1) != '!' || scan.current() != '!') {
        return false;
    }
    for (std::size_t prefix_index = 0; prefix_index < MSP_SOUND_PREFIX.size(); ++prefix_index) {
        const char character = scan.at(scan.position + 1 + prefix_index);
        if (ascii::to_lower(character) != ascii::to_lower(MSP_SOUND_PREFIX[prefix_index])) {
            return false;
        }
    }
    return true;
}

// NUL-terminates `scan.result` and returns it; logs and returns "" if it hit MAX_OUTPUT_BUFFER.
static std::string_view finish_output(output_scan& scan)
{
    if (scan.result_length >= MAX_OUTPUT_BUFFER) {
        scan.result_length = 0;
        report_bug("ProtocolOutput: Too much outgoing data to store in the buffer.");
    }

    scan.result[scan.result_length] = '\0';
    return std::string_view(scan.result, static_cast<std::size_t>(scan.result_length));
}

// Implements ProtocolOutput() for a non-null `protocol`.
static std::string_view apply_output_codes(
    const descriptor_t* descriptor, protocol_t* protocol, std::string_view text)
{
    assert(protocol != nullptr);
    static char result[MAX_OUTPUT_BUFFER + 1];

    output_scan scan { };
    scan.descriptor = descriptor;
    scan.protocol = protocol;
    scan.text = text.data();
    scan.text_size = text.size();
    scan.result = result;

    const bool strips_msp_triggers
        = protocol->msp_enabled || protocol->variables.number(eMSDP_SOUND) != 0;

    // Check `reached_end` before `current()` so a truncated code stops without reading further.
    for (; scan.result_length < MAX_OUTPUT_BUFFER && !scan.reached_end && scan.current() != '\0';
        ++scan.position) {
        if (scan.current() == '\t') {
            ++scan.position;
            append_output_code(scan);
        } else if (scan.in_mxp_tag && scan.current() == '>') {
            append_output(scan, MXP_TAG_END);
            scan.in_mxp_tag = false;
        } else if (strips_msp_triggers && is_old_msp_trigger_at(scan)) {
            scan.result[scan.result_length++] = '?';
        } else {
            scan.result[scan.result_length++] = scan.current();
        }
    }

    return finish_output(scan);
}

std::string_view ProtocolOutput(const descriptor_t* descriptor, std::string_view text)
{
    protocol_t* protocol = protocol_of(descriptor);
    if (protocol == nullptr) {
        return text;
    }
    return apply_output_codes(descriptor, protocol, text);
}

// Offer TTYPE first: some broken clients (e.g. GMud) print raw telnet bytes instead of negotiating.
// TTYPE's option byte (24) is non-printable; the remaining options (some printable) are offered
// only after the client replies to TTYPE.
void ProtocolNegotiate(const descriptor_t* descriptor)
{
    confirm_negotiation(descriptor, eNEGOTIATED_TTYPE, true, true);
}

// Result of attempting to send a single MSDP variable.
enum class send_outcome {
    sent, // Full message written (or descriptor has no socket).
    // Not eligible to send: MSDP mode is `off`, variable requires an in-game character, or client
    // has neither MSDP nor ATCP enabled.
    not_ready,
    write_failed, // Socket write failed; client may have received none or only part of the frame.
    too_long, // Formatted message reached MAX_VARIABLE_LENGTH; logged and dropped.
};

// Returns true if `descriptor` has a character actively playing (`CON_PLYNG`).
// Login/account menus can attach a placeholder or loaded (unentered) character.
static bool is_in_game(const descriptor_t* descriptor)
{
    assert(descriptor != nullptr);
    return descriptor->character != nullptr && descriptor->connected == CON_PLYNG;
}

// Returns true if `descriptor` is in-game in `always` mode (send all dirty variables, even
// unreported ones).
static bool sends_every_variable(const descriptor_t* descriptor)
{
    assert(descriptor != nullptr);
    if (!is_in_game(descriptor)) {
        return false;
    }
    return msdp_mode_of(*descriptor->character) == msdp_mode::always;
}

// Formats and transmits `variable` per MSDPSend()'s rules; `variable` must be valid.
static send_outcome send_variable(const descriptor_t* descriptor, variable_t variable)
{
    char msdp_text[MAX_VARIABLE_LENGTH + 1] = { '\0' };
    protocol_t* protocol = protocol_of(descriptor);

    if (protocol == nullptr) {
        return send_outcome::not_ready;
    }
    const bool in_game = is_in_game(descriptor);
    if (!in_game && !VARIABLE_NAME_TABLE[variable].needs_no_character) {
        return send_outcome::not_ready;
    }

    if (in_game && msdp_mode_of(*descriptor->character) == msdp_mode::off) {
        return send_outcome::not_ready;
    }

    const std::string_view name = VARIABLE_NAME_TABLE[variable].name;
    const int name_precision = printf_precision(name);
    if (VARIABLE_NAME_TABLE[variable].is_string) {
        const std::string& value = protocol->variables.text(variable);
        const std::size_t required_length = name.size() + value.size() + MSDP_FRAMING_LENGTH;

        if (required_length >= static_cast<std::size_t>(MAX_VARIABLE_LENGTH)) {
            std::snprintf(msdp_text, sizeof(msdp_text),
                "MSDPSend: %.*s %zu bytes (exceeds MAX_VARIABLE_LENGTH of %d).",
                name_precision, name.data(), required_length, MAX_VARIABLE_LENGTH);
            report_bug(msdp_text);
            return send_outcome::too_long;
        }
        if (protocol->msdp_enabled) {
            std::snprintf(msdp_text, sizeof(msdp_text), "%c%c%c%c%.*s%c%.*s%c%c", IAC, SB,
                TELOPT_MSDP, MSDP_VAR, name_precision, name.data(), MSDP_VAL,
                printf_precision(value), value.data(), IAC, SE);
        } else if (protocol->atcp_enabled) {
            std::snprintf(msdp_text, sizeof(msdp_text), "%c%c%cMSDP.%.*s %.*s%c%c", IAC, SB,
                TELOPT_ATCP, name_precision, name.data(), printf_precision(value), value.data(),
                IAC, SE);
        }
    } else {
        const int value = protocol->variables.number(variable);
        if (protocol->msdp_enabled) {
            std::snprintf(msdp_text, sizeof(msdp_text), "%c%c%c%c%.*s%c%d%c%c", IAC, SB,
                TELOPT_MSDP, MSDP_VAR, name_precision, name.data(), MSDP_VAL, value, IAC, SE);
        } else if (protocol->atcp_enabled) {
            std::snprintf(msdp_text, sizeof(msdp_text), "%c%c%cMSDP.%.*s %d%c%c", IAC, SB,
                TELOPT_ATCP, name_precision, name.data(), value, IAC, SE);
        }
    }

    // Empty when the client has neither MSDP nor ATCP.
    if (msdp_text[0] == '\0') {
        return send_outcome::not_ready;
    }
    if (!send_to_client(descriptor, msdp_text)) {
        return send_outcome::write_failed;
    }
    return send_outcome::sent;
}

// Sends a dirty, due variable for MSDPUpdate()/MSDPFlush() and marks it clean on success or
// overflow. Returns false on socket write failure so MSDPUpdate() stops early.
static bool send_dirty_variable(
    const descriptor_t* descriptor, protocol_t* protocol, variable_t variable)
{
    assert(protocol != nullptr);
    const send_outcome outcome = send_variable(descriptor, variable);
    // Mark oversized values clean so they log once until modified again.
    if (outcome == send_outcome::sent || outcome == send_outcome::too_long) {
        protocol->variables.mark_clean(variable);
    }
    // Keep dirty on write failure; a partial socket write leaves the client mid-subnegotiation.
    return outcome != send_outcome::write_failed;
}

// Returns true if `variable` is dirty and either reported or covered by `sends_unreported`.
static bool is_due(const protocol_t* protocol, variable_t variable, bool sends_unreported)
{
    assert(protocol != nullptr);
    if (!protocol->variables.is_dirty(variable)) {
        return false;
    }

    return sends_unreported || protocol->variables.is_reported(variable);
}

// Updates `protocol->served_mode` for this in-game MSDPUpdate() pass and returns true if the
// character is in `always` mode. Transitions into `always` mark all server variables dirty for a
// full snapshot; the first in-game update does not, preserving initial dirty state and avoiding a
// duplicate room send. Leaves `served_mode` unchanged when neither MSDP nor ATCP is enabled.
static bool serve_current_mode(const descriptor_t* descriptor, protocol_t* protocol)
{
    assert(descriptor != nullptr);
    assert(protocol != nullptr);
    if (!protocol->msdp_enabled && !protocol->atcp_enabled) {
        return false;
    }

    if (!is_in_game(descriptor)) {
        return false;
    }

    const msdp_mode mode = msdp_mode_of(*descriptor->character);
    const bool is_always = mode == msdp_mode::always;
    const bool is_first_update = !protocol->served_mode.has_value();
    if (is_always && !is_first_update && *protocol->served_mode != msdp_mode::always) {
        protocol->variables.mark_server_variables_dirty();
    }
    protocol->served_mode = mode;
    return is_always;
}

void MSDPUpdate(const descriptor_t* descriptor)
{
    protocol_t* protocol = protocol_of(descriptor);
    if (protocol == nullptr) {
        return;
    }

    const bool sends_unreported = serve_current_mode(descriptor, protocol);
    for (int variable_index = eMSDP_NONE + 1; variable_index < eMSDP_MAX; ++variable_index) {
        const variable_t variable = static_cast<variable_t>(variable_index);
        if (is_due(protocol, variable, sends_unreported)) {
            const bool can_send_more = send_dirty_variable(descriptor, protocol, variable);
            if (!can_send_more) {
                return;
            }
        }
    }
}

void MSDPFlush(const descriptor_t* descriptor, variable_t variable)
{
    if (!is_valid_variable_for(caller_function::flush, variable)) {
        return;
    }

    protocol_t* protocol = protocol_of(descriptor);
    if (protocol == nullptr) {
        return;
    }

    const bool sends_unreported = sends_every_variable(descriptor);
    if (is_due(protocol, variable, sends_unreported)) {
        send_dirty_variable(descriptor, protocol, variable);
    }
}

// In-game pulses waited before checking whether to display the silent-client `standard` hint.
constexpr int NOTHING_REPORTED_HINT_PULSES = NOTHING_REPORTED_HINT_SECONDS * TICS_PER_SECOND;

// One-time hint shown to a `standard`-mode player whose MSDP/ATCP client requested no data.
constexpr char NOTHING_REPORTED_HINT[]
    = "Your MUD client supports MSDP but has not asked for any data. If its gauges or map stay "
      "empty, type 'set msdp always'; 'set msdp off' stops this message.\r\n";

bool MSDPCanSendCharacterValues(const descriptor_t* descriptor)
{
    const protocol_t* protocol = protocol_of(descriptor);
    if (protocol == nullptr || !is_in_game(descriptor)) {
        return false;
    }

    if (!protocol->msdp_enabled && !protocol->atcp_enabled) {
        return false;
    }
    return msdp_mode_of(*descriptor->character) != msdp_mode::off;
}

void MSDPNoteGameEntry(const descriptor_t* descriptor)
{
    protocol_t* protocol = protocol_of(descriptor);
    if (protocol != nullptr) {
        protocol->in_game_updates = 0;
        protocol->reply_wait = mxp_reply_wait::none;
    }
}

void MSDPNoteInGamePulse(const descriptor_t* descriptor)
{
    protocol_t* protocol = protocol_of(descriptor);
    if (protocol == nullptr || !is_in_game(descriptor) || IS_NPC(descriptor->character)) {
        return;
    }

    if (protocol->told_nothing_asked) {
        return;
    }

    // Restart the timer after switching into `standard` mode from another served mode.
    const bool is_standard = msdp_mode_of(*descriptor->character) == msdp_mode::standard;
    const bool was_served_standard = protocol->served_mode == msdp_mode::standard;
    if (is_standard && protocol->served_mode.has_value() && !was_served_standard) {
        protocol->in_game_updates = 0;
    }

    // Check only once per game entry or mode switch, on the pulse that hits the threshold.
    if (protocol->in_game_updates >= NOTHING_REPORTED_HINT_PULSES) {
        return;
    }

    ++protocol->in_game_updates;
    if (protocol->in_game_updates < NOTHING_REPORTED_HINT_PULSES) {
        return;
    }

    const bool carries_msdp = protocol->msdp_enabled || protocol->atcp_enabled;
    if (carries_msdp && is_standard && !protocol->client_asked_for_data) {
        protocol->told_nothing_asked = true;
        send_to_char(NOTHING_REPORTED_HINT, descriptor->character);
    }
}

bool MSDPSend(const descriptor_t* descriptor, variable_t variable)
{
    if (!is_valid_variable_for(caller_function::send, variable)) {
        return false;
    }
    return send_variable(descriptor, variable) == send_outcome::sent;
}

void MSDPSendPair(const descriptor_t* descriptor, const char* name, const char* value)
{
    if (name == nullptr || value == nullptr) {
        report_call_bug_once(
            caller_function::send_pair, caller_bug::null_text, "MSDPSendPair: null name or value.");
        return;
    }
    MSDPSendPair(descriptor, std::string_view(name), std::string_view(value));
}

void MSDPSendPair(const descriptor_t* descriptor, std::string_view name, std::string_view value)
{
    char msdp_text[MAX_VARIABLE_LENGTH + 1] = { '\0' };

    protocol_t* protocol = protocol_of(descriptor);
    if (protocol == nullptr) {
        return;
    }

    const std::size_t value_length = msdp_sanitized_length(value);

    constexpr std::size_t buffer_limit = MAX_VARIABLE_LENGTH;
    const std::size_t name_length = name.size();
    const std::size_t required_length = name_length + value_length + MSDP_FRAMING_LENGTH;

    if (required_length >= buffer_limit) {
        if (required_length - value_length < buffer_limit) {
            std::snprintf(msdp_text, sizeof(msdp_text),
                "MSDPSendPair: %.*s %zu bytes (exceeds MAX_VARIABLE_LENGTH of %d).",
                printf_precision(name), name.data(), required_length, MAX_VARIABLE_LENGTH);
        } else {
            std::snprintf(msdp_text, sizeof(msdp_text),
                "MSDPSendPair: Variable name has a length of %zu bytes (too long with "
                "its framing for MAX_VARIABLE_LENGTH of %d).",
                name_length, MAX_VARIABLE_LENGTH);
        }

        report_bug(msdp_text);
        msdp_text[0] = '\0';
    } else if (protocol->msdp_enabled) {
        const int prefix_length = std::snprintf(msdp_text, sizeof(msdp_text), "%c%c%c%c%.*s%c",
            IAC, SB, TELOPT_MSDP, MSDP_VAR, printf_precision(name), name.data(), MSDP_VAL);
        char* const value_end = msdp_write_sanitized(value, msdp_text + prefix_length);
        const std::size_t room_left
            = sizeof(msdp_text) - static_cast<std::size_t>(value_end - msdp_text);
        std::snprintf(value_end, room_left, "%c%c", IAC, SE);
    } else if (protocol->atcp_enabled) {
        const int prefix_length = std::snprintf(msdp_text, sizeof(msdp_text), "%c%c%cMSDP.%.*s ",
            IAC, SB, TELOPT_ATCP, printf_precision(name), name.data());
        char* const value_end = msdp_write_sanitized(value, msdp_text + prefix_length);
        const std::size_t room_left
            = sizeof(msdp_text) - static_cast<std::size_t>(value_end - msdp_text);
        std::snprintf(value_end, room_left, "%c%c", IAC, SE);
    }

    // Remains empty if the client supports neither MSDP nor ATCP, or if the message was too long.
    if (msdp_text[0] != '\0') {
        send_to_client(descriptor, msdp_text);
    }
}

void MSDPSendList(const descriptor_t* descriptor, const char* name, const char* value)
{
    if (name == nullptr || value == nullptr) {
        report_call_bug_once(
            caller_function::send_list, caller_bug::null_text, "MSDPSendList: null name or value.");
        return;
    }
    MSDPSendList(descriptor, std::string_view(name), std::string_view(value));
}

void MSDPSendList(const descriptor_t* descriptor, std::string_view name, std::string_view value)
{
    char msdp_text[MAX_VARIABLE_LENGTH + 1] = { '\0' };

    protocol_t* protocol = protocol_of(descriptor);
    if (protocol == nullptr) {
        return;
    }

    const std::size_t value_length = msdp_sanitized_length(value);

    constexpr std::size_t buffer_limit = MAX_VARIABLE_LENGTH;
    const std::size_t name_length = name.size();
    const std::size_t required_length = name_length + value_length + MSDP_FRAMING_LENGTH;

    if (required_length >= buffer_limit) {
        if (required_length - value_length < buffer_limit) {
            std::snprintf(msdp_text, sizeof(msdp_text),
                "MSDPSendList: %.*s %zu bytes (exceeds MAX_VARIABLE_LENGTH of %d).",
                printf_precision(name), name.data(), required_length, MAX_VARIABLE_LENGTH);
        } else {
            std::snprintf(msdp_text, sizeof(msdp_text),
                "MSDPSendList: Variable name has a length of %zu bytes (too long with "
                "its framing for MAX_VARIABLE_LENGTH of %d).",
                name_length, MAX_VARIABLE_LENGTH);
        }

        report_bug(msdp_text);
        msdp_text[0] = '\0';
    } else if (protocol->msdp_enabled) {
        int prefix_length = std::snprintf(msdp_text, sizeof(msdp_text), "%c%c%c%c%.*s%c%c", IAC,
            SB, TELOPT_MSDP, MSDP_VAR, printf_precision(name), name.data(), MSDP_VAL,
            MSDP_ARRAY_OPEN);
        // Emit no MSDP_VAL marker when empty so the client receives an empty array.
        if (value_length != 0) {
            msdp_text[prefix_length] = static_cast<char>(MSDP_VAL);
            ++prefix_length;
        }
        char* const value_end = msdp_write_sanitized(value, msdp_text + prefix_length);
        const std::size_t room_left
            = sizeof(msdp_text) - static_cast<std::size_t>(value_end - msdp_text);
        std::snprintf(value_end, room_left, "%c%c%c", MSDP_ARRAY_CLOSE, IAC, SE);

        // Replace item-separating spaces with MSDP_VAL array delimiters.
        for (int text_position = 0; msdp_text[text_position] != '\0'; ++text_position) {
            if (msdp_text[text_position] == ' ') {
                msdp_text[text_position] = MSDP_VAL;
            }
        }
    } else if (protocol->atcp_enabled) {
        const int prefix_length = std::snprintf(msdp_text, sizeof(msdp_text), "%c%c%cMSDP.%.*s ",
            IAC, SB, TELOPT_ATCP, printf_precision(name), name.data());
        char* const value_end = msdp_write_sanitized(value, msdp_text + prefix_length);
        const std::size_t room_left
            = sizeof(msdp_text) - static_cast<std::size_t>(value_end - msdp_text);
        std::snprintf(value_end, room_left, "%c%c", IAC, SE);
    }

    // Remains empty if the client supports neither MSDP nor ATCP, or if the message was too long.
    if (msdp_text[0] != '\0') {
        send_to_client(descriptor, msdp_text);
    }
}

void MSDPSetNumber(const descriptor_t* descriptor, variable_t variable, int value)
{
    if (!is_settable_variable(caller_function::set_number, variable, false)) {
        return;
    }

    protocol_t* protocol = protocol_of(descriptor);
    if (protocol != nullptr) {
        protocol->variables.set_number(variable, value);
    }
}

bool MSDPIsValidVariable(variable_t variable)
{
    return variable > eMSDP_NONE && variable < eMSDP_MAX;
}

// Returns true if `byte` is permitted in an MSDP value (see MSDPSanitizeValue()).
static constexpr bool is_allowed_in_msdp_value(unsigned char byte)
{
    const bool is_marker = byte >= MSDP_VAR && byte <= MSDP_ARRAY_CLOSE;
    return byte != '\0' && !is_marker && byte != IAC;
}

// Returns the length of the leading run of MSDP-safe bytes in `value`.
static std::size_t allowed_run_length(std::string_view value)
{
    const std::string_view::const_iterator forbidden
        = std::find_if(value.begin(), value.end(), [](char character) -> bool {
              return !is_allowed_in_msdp_value(static_cast<unsigned char>(character));
          });
    return static_cast<std::size_t>(forbidden - value.begin());
}

// Consumes and returns the leading run of MSDP-safe bytes from `remaining`, also dropping the
// forbidden byte immediately following it (if any).
static std::string_view take_allowed_run(std::string_view& remaining)
{
    const std::size_t run_length = allowed_run_length(remaining);
    const std::string_view run = remaining.substr(0, run_length);
    remaining.remove_prefix(std::min(run_length + 1, remaining.size()));
    return run;
}

// Returns the byte length `value` will have after MSDP sanitization.
static std::size_t msdp_sanitized_length(std::string_view value)
{
    std::size_t length = 0;
    while (!value.empty()) {
        length += take_allowed_run(value).size();
    }
    return length;
}

// Writes the sanitized form of `value` to non-null `out_text` (no trailing NUL) and returns the
// end pointer. Caller must provide at least `msdp_sanitized_length(value)` bytes.
static char* msdp_write_sanitized(std::string_view value, char* out_text)
{
    assert(out_text != nullptr);
    while (!value.empty()) {
        const std::string_view run = take_allowed_run(value);
        out_text = std::copy(run.begin(), run.end(), out_text);
    }
    return out_text;
}

// Returns true if `stored` equals the sanitized form of `value`, without allocating a temporary.
static bool equals_sanitized(std::string_view stored, std::string_view value)
{
    while (!value.empty()) {
        const std::string_view run = take_allowed_run(value);
        // If `stored` is shorter than `run`, substr() returns a shorter view and mismatches.
        if (stored.substr(0, run.size()) != run) {
            return false;
        }
        stored.remove_prefix(run.size());
    }
    return stored.empty();
}

// Two framing bytes added around a table or array payload: open marker + close marker.
constexpr std::size_t MSDP_WRAPPER_LENGTH = 2;

// Returns true if `stored` equals `[open_marker] + payload + [close_marker]`.
static bool equals_wrapped(
    std::string_view stored, char open_marker, std::string_view payload, char close_marker)
{
    if (stored.size() != payload.size() + MSDP_WRAPPER_LENGTH) {
        return false;
    }
    return stored.front() == open_marker && stored.substr(1, payload.size()) == payload
        && stored.back() == close_marker;
}

// Stores `[open_marker] + payload + [close_marker]` into `variable` and marks it dirty if changed.
// Returns true if updated. Reuses existing string capacity (`payload` must not alias it).
static bool msdp_set_wrapped(msdp_variables_t& variables, variable_t variable, char open_marker,
    std::string_view payload, char close_marker)
{
    if (equals_wrapped(variables.text(variable), open_marker, payload, close_marker)) {
        return false;
    }

    std::string& stored = variables.text_to_change(variable);
    stored.resize(payload.size() + MSDP_WRAPPER_LENGTH);
    stored.front() = open_marker;
    payload.copy(stored.data() + 1, payload.size());
    stored.back() = close_marker;
    return true;
}

// Stores sanitized `value` into `variable` and marks it dirty if changed, reusing the stored
// string's capacity (`value` must not alias it).
static void msdp_set_sanitized(
    msdp_variables_t& variables, variable_t variable, std::string_view value)
{
    const std::string& current_text = variables.text(variable);
    if (equals_sanitized(current_text, value)) {
        return;
    }

    const std::size_t sanitized_length = msdp_sanitized_length(value);
    std::string& stored = variables.text_to_change(variable);
    stored.resize(sanitized_length);
    msdp_write_sanitized(value, stored.data());
}

void MSDPAppendSanitized(std::string& out_text, const char* value)
{
    if (value != nullptr) {
        MSDPAppendSanitized(out_text, std::string_view(value));
    }
}

void MSDPAppendSanitized(std::string& out_text, std::string_view value)
{
    const std::size_t old_size = out_text.size();
    const std::size_t length = msdp_sanitized_length(value);
    out_text.resize(old_size + length);
    msdp_write_sanitized(value, out_text.data() + old_size);
}

std::string MSDPSanitizeValue(const char* value)
{
    std::string sanitized;
    MSDPAppendSanitized(sanitized, value);
    return sanitized;
}

std::string MSDPSanitizeValue(std::string_view value)
{
    std::string sanitized;
    MSDPAppendSanitized(sanitized, value);
    return sanitized;
}

void MSDPSetString(const descriptor_t* descriptor, variable_t variable, const char* value)
{
    if (value == nullptr) {
        report_variable_bug_once(caller_function::set_string, caller_bug::null_text, variable);
        return;
    }
    MSDPSetString(descriptor, variable, std::string_view(value));
}

void MSDPSetString(const descriptor_t* descriptor, variable_t variable, std::string_view value)
{
    if (!is_settable_variable(caller_function::set_string, variable, true)) {
        return;
    }

    protocol_t* protocol = protocol_of(descriptor);
    if (protocol != nullptr) {
        msdp_set_sanitized(protocol->variables, variable, value);
    }
}

void MSDPSetTable(const descriptor_t* descriptor, variable_t variable, const char* value)
{
    if (value == nullptr) {
        report_variable_bug_once(caller_function::set_table, caller_bug::null_text, variable);
        return;
    }
    MSDPSetTable(descriptor, variable, std::string_view(value));
}

void MSDPSetTable(const descriptor_t* descriptor, variable_t variable, std::string_view value)
{
    if (!is_settable_variable(caller_function::set_table, variable, true)) {
        return;
    }

    protocol_t* protocol = protocol_of(descriptor);
    if (protocol == nullptr) {
        return;
    }
    if (value.empty()) {
        // Store empty tables unwrapped so clients see an empty string rather than empty markers.
        MSDPSetString(descriptor, variable, value);
    } else {
        msdp_set_wrapped(protocol->variables, variable, static_cast<char>(MSDP_TABLE_OPEN), value,
            static_cast<char>(MSDP_TABLE_CLOSE));
    }
}

void MSDPSetArray(const descriptor_t* descriptor, variable_t variable, const char* value)
{
    if (value == nullptr) {
        report_variable_bug_once(caller_function::set_array, caller_bug::null_text, variable);
        return;
    }
    MSDPSetArray(descriptor, variable, std::string_view(value));
}

void MSDPSetArray(const descriptor_t* descriptor, variable_t variable, std::string_view value)
{
    if (!is_settable_variable(caller_function::set_array, variable, true)) {
        return;
    }

    protocol_t* protocol = protocol_of(descriptor);
    if (protocol == nullptr) {
        return;
    }
    // Wrap even empty arrays in MSDP_ARRAY_OPEN/CLOSE so clients receive an empty array.
    msdp_set_wrapped(protocol->variables, variable, static_cast<char>(MSDP_ARRAY_OPEN), value,
        static_cast<char>(MSDP_ARRAY_CLOSE));
}

void MXPSendTag(const descriptor_t* descriptor, const char* tag)
{
    if (tag == nullptr) {
        report_call_bug_once(caller_function::mxp_send_tag, caller_bug::null_text,
            "MXPSendTag: null tag.");
        return;
    }
    MXPSendTag(descriptor, std::string_view(tag));
}

void MXPSendTag(const descriptor_t* descriptor, std::string_view tag)
{
    if (tag.size() >= static_cast<std::size_t>(MAX_MXP_TAG_LENGTH)) {
        if (is_first_caller_bug(caller_function::mxp_send_tag, caller_bug::too_long,
                SHARED_BUG_SLOT)) {
            char bug_text[96];
            std::snprintf(bug_text, sizeof(bug_text),
                "MXPSendTag: tag of %zu characters (limit %d).", tag.size(),
                MAX_MXP_TAG_LENGTH - 1);
            report_bug(bug_text);
        }
        return;
    }

    const protocol_t* protocol = protocol_of(descriptor);
    if (protocol != nullptr && sends_mxp(protocol)) {
        char tag_text[MXP_BUFFER_SIZE];
        std::snprintf(tag_text, sizeof(tag_text), "\033[1z%.*s\033[7z\r\n",
            printf_precision(tag), tag.data());
        send_to_client(descriptor, tag_text);
    }
}

std::string_view ColourRGB(const descriptor_t* descriptor, const char* rgb_code)
{
    if (rgb_code == nullptr) {
        return ColourRGB(descriptor, std::string_view());
    }
    return ColourRGB(descriptor, std::string_view(rgb_code));
}

std::string_view ColourRGB(const descriptor_t* descriptor, std::string_view rgb_code)
{
    protocol_t* protocol = protocol_of(descriptor);

    const bool uses_ansi_colour
        = protocol != nullptr && protocol->variables.number(eMSDP_ANSI_COLORS) != 0;
    if (uses_ansi_colour) {
        if (is_valid_colour(rgb_code)) {
            const bool background = ascii::to_lower(rgb_code[0]) == 'b';
            int red = rgb_code[1] - '0';
            int green = rgb_code[2] - '0';
            int blue = rgb_code[3] - '0';

            if (protocol->variables.number(eMSDP_XTERM_256_COLORS) != 0) {
                return get_xterm_colour(background, red, green, blue);
            } else {
                return get_ansi_colour(background, red, green, blue);
            }
        } else {
            return ANSI_CLEAR;
        }
    } else {
        return "";
    }
}

std::string_view UnicodeGet(int code_point)
{
    static char utf8_text[8];
    char* cursor = utf8_text;

    UnicodeAdd(&cursor, code_point);
    *cursor = '\0';

    // Constructing from C-string stops at the first NUL, returning "" for NUL/out-of-range inputs.
    return std::string_view(utf8_text);
}

void UnicodeAdd(char** out_cursor, int code_point)
{
    assert(out_cursor != nullptr);
    assert(*out_cursor != nullptr);
    if (code_point < 0x80) {
        *(*out_cursor)++ = static_cast<char>(code_point);
    } else if (code_point < 0x800) {
        *(*out_cursor)++ = static_cast<char>(0xC0 | (code_point >> 6));
        *(*out_cursor)++ = static_cast<char>(0x80 | (code_point & 0x3F));
    } else if (code_point < 0x10000) {
        *(*out_cursor)++ = static_cast<char>(0xE0 | (code_point >> 12));
        *(*out_cursor)++ = static_cast<char>(0x80 | (code_point >> 6 & 0x3F));
        *(*out_cursor)++ = static_cast<char>(0x80 | (code_point & 0x3F));
    } else if (code_point < 0x200000) {
        *(*out_cursor)++ = static_cast<char>(0xF0 | (code_point >> 18));
        *(*out_cursor)++ = static_cast<char>(0x80 | (code_point >> 12 & 0x3F));
        *(*out_cursor)++ = static_cast<char>(0x80 | (code_point >> 6 & 0x3F));
        *(*out_cursor)++ = static_cast<char>(0x80 | (code_point & 0x3F));
    }
}

// Offers the remaining telnet options after the client responds to TTYPE, and requests the
// client's terminal type if TTYPE was accepted.
static void negotiate(const descriptor_t* descriptor)
{
    assert(descriptor != nullptr);
    assert(descriptor->pProtocol != nullptr);
    protocol_t* protocol = descriptor->pProtocol;

    if (protocol->negotiated) {
        static constexpr char ttype_request[]
            = { TELNET_IAC, TELNET_SB, TELOPT_TTYPE, SEND, TELNET_IAC, TELNET_SE, '\0' };

        if (protocol->ttype_enabled) {
            send_to_client(descriptor, ttype_request);
        }

        confirm_negotiation(descriptor, eNEGOTIATED_NAWS, true, true);
        confirm_negotiation(descriptor, eNEGOTIATED_CHARSET, true, true);
        confirm_negotiation(descriptor, eNEGOTIATED_MSDP, true, true);
        confirm_negotiation(descriptor, eNEGOTIATED_MSSP, true, true);
        confirm_negotiation(descriptor, eNEGOTIATED_ATCP, true, true);
        confirm_negotiation(descriptor, eNEGOTIATED_MSP, true, true);
        confirm_negotiation(descriptor, eNEGOTIATED_MXP, true, true);
        confirm_negotiation(descriptor, eNEGOTIATED_MCCP, true, true);
        confirm_negotiation(descriptor, eNEGOTIATED_EOR, true, true);
    }
}

// Which endpoint performs a telnet option.
enum class option_side {
    server, // Server-side option (client replies DO/DONT).
    client, // Client-side option (client replies WILL/WONT).
};

// Interpreted meaning of a client's telnet negotiation command for a given `option_side`.
enum class option_answer {
    accept, // Client accepted (DO for server option; WILL for client option).
    decline, // Client declined (DONT for server option; WONT for client option).
    refuse, // Client offered from the wrong side (WILL for server option; DO for client option).
    none, // No action needed (WONT for server option, DONT for client option, or other).
};

// Classifies a client's telnet `command` (`DO`/`DONT`/`WILL`/`WONT`) for an option owned by `side`.
static option_answer answer_of(char command, option_side side)
{
    char accept_command = TELNET_WILL;
    char decline_command = TELNET_WONT;
    char wrong_side_command = TELNET_DO;
    if (side == option_side::server) {
        accept_command = TELNET_DO;
        decline_command = TELNET_DONT;
        wrong_side_command = TELNET_WILL;
    }

    if (command == accept_command) {
        return option_answer::accept;
    }

    if (command == decline_command) {
        return option_answer::decline;
    }

    if (command == wrong_side_command) {
        return option_answer::refuse;
    }
    return option_answer::none;
}

// Handles a client's telnet negotiation `command` for `option`: confirms accepts, confirms
// declines and clears `enabled`, and refuses wrong-side offers with DONT/WONT.
// Callers set `enabled = true` on accept (so option-specific handlers can detect first activation).
static option_answer answer_option(const descriptor_t* descriptor, char command, char option,
    option_side side, negotiated_t negotiated, bool& enabled)
{
    const option_answer answer = answer_of(command, side);
    switch (answer) {
    case option_answer::accept:
        confirm_negotiation(descriptor, negotiated, true, true);
        break;
    case option_answer::decline:
        confirm_negotiation(descriptor, negotiated, false, enabled);
        enabled = false;
        break;
    case option_answer::refuse:
        if (side == option_side::server) {
            send_negotiation_sequence(descriptor, TELNET_DONT, option);
        } else {
            send_negotiation_sequence(descriptor, TELNET_WONT, option);
        }
        break;
    case option_answer::none:
        break;
    }
    return answer;
}

// Wrapper around answer_option() for options that only need `enabled = true` on accept.
static option_answer answer_plain_option(const descriptor_t* descriptor, char command, char option,
    option_side side, negotiated_t negotiated, bool& enabled)
{
    const option_answer answer
        = answer_option(descriptor, command, option, side, negotiated, enabled);
    if (answer == option_answer::accept) {
        enabled = true;
    }
    return answer;
}

// Triggers the second-stage option offers once, on the client's first TTYPE reply.
static void start_negotiation_once(const descriptor_t* descriptor)
{
    assert(descriptor != nullptr);
    assert(descriptor->pProtocol != nullptr);
    protocol_t* protocol = descriptor->pProtocol;
    if (!protocol->negotiated) {
        protocol->negotiated = true;
        negotiate(descriptor);
    }
}

// Handles client negotiation for TTYPE (client-side option).
static void answer_ttype(const descriptor_t* descriptor, char command, char option)
{
    assert(descriptor != nullptr);
    assert(descriptor->pProtocol != nullptr);
    protocol_t* protocol = descriptor->pProtocol;
    const option_answer answer = answer_option(descriptor, command, option, option_side::client,
        eNEGOTIATED_TTYPE, protocol->ttype_enabled);
    if (answer == option_answer::accept) {
        protocol->ttype_enabled = true;
        start_negotiation_once(descriptor);
    } else if (answer == option_answer::decline) {
        // WONT still proves the client speaks telnet, so proceed with the remaining option offers.
        start_negotiation_once(descriptor);
    }
}

// Handles client negotiation for NAWS (client-side option).
static void answer_naws(const descriptor_t* descriptor, char command, char option)
{
    assert(descriptor != nullptr);
    assert(descriptor->pProtocol != nullptr);
    answer_plain_option(descriptor, command, option, option_side::client, eNEGOTIATED_NAWS,
        descriptor->pProtocol->naws_enabled);
}

// Handles client negotiation for CHARSET (client-side option), offering ISO-8859-1 on first accept.
static void answer_charset(const descriptor_t* descriptor, char command, char option)
{
    assert(descriptor != nullptr);
    assert(descriptor->pProtocol != nullptr);
    protocol_t* protocol = descriptor->pProtocol;
    const option_answer answer = answer_option(descriptor, command, option, option_side::client,
        eNEGOTIATED_CHARSET, protocol->charset_enabled);
    if (answer == option_answer::accept && !protocol->charset_enabled) {
        // Server text is always ISO-8859-1 (latin-1), never UTF-8, so only offer ISO-8859-1.
        static constexpr char charset_latin1[] = { TELNET_IAC, TELNET_SB, TELOPT_CHARSET, 1, ' ',
            'I', 'S', 'O', '-', '8', '8', '5', '9', '-', '1', TELNET_IAC, TELNET_SE, '\0' };
        send_to_client(descriptor, charset_latin1);
        protocol->charset_enabled = true;
    }
}

// Updates snapshot/dirty state when the client toggles MSDP or ATCP: resets `served_mode` to
// `off` once an update has run (forcing a snapshot on the next `always`-mode update), and marks
// all reported variables dirty when enabled so `standard`-mode clients get current values back.
static void note_msdp_carrier_change(protocol_t* protocol, bool turned_on)
{
    assert(protocol != nullptr);
    if (protocol->served_mode.has_value()) {
        protocol->served_mode = msdp_mode::off;
    }
    if (turned_on) {
        protocol->variables.mark_reported_dirty();
    }
}

// Handles client negotiation for MSDP (server-side option). Reports and dirty flags persist
// across DONT/DO toggles; toggles notify note_msdp_carrier_change().
static void answer_msdp(const descriptor_t* descriptor, char command, char option)
{
    assert(descriptor != nullptr);
    assert(descriptor->pProtocol != nullptr);
    protocol_t* protocol = descriptor->pProtocol;
    const bool was_enabled = protocol->msdp_enabled;
    answer_plain_option(descriptor, command, option, option_side::server, eNEGOTIATED_MSDP,
        protocol->msdp_enabled);
    if (protocol->msdp_enabled != was_enabled) {
        note_msdp_carrier_change(protocol, protocol->msdp_enabled);
    }
}

// Handles client negotiation for MSSP (server-side option), sending the status payload on first
// accept.
static void answer_mssp(const descriptor_t* descriptor, char command, char option)
{
    assert(descriptor != nullptr);
    assert(descriptor->pProtocol != nullptr);
    protocol_t* protocol = descriptor->pProtocol;
    const option_answer answer = answer_option(descriptor, command, option, option_side::server,
        eNEGOTIATED_MSSP, protocol->mssp_enabled);
    if (answer == option_answer::accept && !protocol->mssp_enabled) {
        send_mssp(descriptor);
        protocol->mssp_enabled = true;
    }
}

// Handles client negotiation for ATCP (client-side fallback carrier while MSDP is off).
// Toggles notify note_msdp_carrier_change().
static void answer_atcp(const descriptor_t* descriptor, char command, char option)
{
    assert(descriptor != nullptr);
    assert(descriptor->pProtocol != nullptr);
    protocol_t* protocol = descriptor->pProtocol;
    const bool was_enabled = protocol->atcp_enabled;
    answer_plain_option(descriptor, command, option, option_side::client, eNEGOTIATED_ATCP,
        protocol->atcp_enabled);
    if (protocol->atcp_enabled != was_enabled) {
        note_msdp_carrier_change(protocol, protocol->atcp_enabled);
    }
}

// Turns MXP on: tells the client, locks secure mode, and asks for the client's <VERSION>.
static void start_mxp(const descriptor_t* descriptor)
{
    assert(descriptor != nullptr);
    assert(descriptor->pProtocol != nullptr);
    protocol_t* protocol = descriptor->pProtocol;
    static constexpr char mxp_enable[]
        = { TELNET_IAC, TELNET_SB, TELOPT_MXP, TELNET_IAC, TELNET_SE, '\0' };
    send_to_client(descriptor, mxp_enable);

    // Lock secure mode, in which the client accepts MXP tags.
    send_to_client(descriptor, "\033[7z");
    protocol->mxp_enabled = true;
    protocol->variables.set_number(eMSDP_MXP, 1);
    // Sent after eMSDP_MXP is set, since MXPSendTag sends nothing while it is off.
    MXPSendTag(descriptor, "<VERSION>");
    // Armed on every agreement, in the game too: Mudlet's leading "\n" would otherwise be a blank
    // line, which interrupts a spell being cast.
    protocol->reply_wait = mxp_reply_wait::awaiting_reply;
    flush_detected_variables(descriptor);
}

// Turns MXP off after the client refuses it, so no MXP is sent, no <VERSION> reply is awaited and
// no partial reply is kept.
static void stop_mxp(protocol_t* protocol)
{
    assert(protocol != nullptr);
    protocol->mxp_enabled = false;
    protocol->reply_wait = mxp_reply_wait::none;
    if (protocol->read_mode == input_mode::mxp_line_tag) {
        abandon_mxp_line_tag(protocol);
    }
}

// Handles client negotiation for MXP. Because clients disagree on whether the server should
// send DO MXP (eNEGOTIATED_MXP) or WILL MXP (eNEGOTIATED_MXP2), both directions are accepted.
static void answer_mxp(const descriptor_t* descriptor, char command)
{
    assert(descriptor != nullptr);
    assert(descriptor->pProtocol != nullptr);
    protocol_t* protocol = descriptor->pProtocol;

    if (command == TELNET_WILL || command == TELNET_DO) {
        negotiated_t offer = eNEGOTIATED_MXP2;
        if (command == TELNET_WILL) {
            offer = eNEGOTIATED_MXP;
        }
        confirm_negotiation(descriptor, offer, true, true);

        if (!protocol->mxp_enabled) {
            start_mxp(descriptor);
        }
    } else if (command == TELNET_WONT) {
        confirm_negotiation(descriptor, eNEGOTIATED_MXP, false, protocol->mxp_enabled);

        if (!protocol->mxp_enabled) {
            // Client refused DO MXP; fall back to offering WILL MXP.
            confirm_negotiation(descriptor, eNEGOTIATED_MXP2, true, true);
        } else {
            stop_mxp(protocol);
        }
    } else if (command == TELNET_DONT) {
        confirm_negotiation(descriptor, eNEGOTIATED_MXP2, false, protocol->mxp_enabled);
        stop_mxp(protocol);
    }
}

// Rejects a client's WILL/DO for an unsupported telnet option (WONT/DONT need no reply).
static void refuse_unknown_option(const descriptor_t* descriptor, char command, char option)
{
    if (command == TELNET_WILL) {
        send_negotiation_sequence(descriptor, TELNET_DONT, option);
    } else if (command == TELNET_DO) {
        send_negotiation_sequence(descriptor, TELNET_WONT, option);
    }
}

// Dispatches a client telnet handshake (`WILL`/`WONT`/`DO`/`DONT` + `option`), refusing
// wrong-side offers and unknown options.
static void perform_handshake(const descriptor_t* descriptor, char command, char option)
{
    assert(descriptor != nullptr);
    assert(descriptor->pProtocol != nullptr);
    protocol_t* protocol = descriptor->pProtocol;

    switch (option) {
    case static_cast<char>(TELOPT_TTYPE):
        answer_ttype(descriptor, command, option);
        break;
    case static_cast<char>(TELOPT_ECHO):
        answer_plain_option(descriptor, command, option, option_side::server, eNEGOTIATED_ECHO,
            protocol->echo_enabled);
        break;
    case static_cast<char>(TELOPT_NAWS):
        answer_naws(descriptor, command, option);
        break;
    case static_cast<char>(TELOPT_CHARSET):
        answer_charset(descriptor, command, option);
        break;
    case static_cast<char>(TELOPT_MSDP):
        answer_msdp(descriptor, command, option);
        break;
    case static_cast<char>(TELOPT_MSSP):
        answer_mssp(descriptor, command, option);
        break;
    case static_cast<char>(TELOPT_MCCP):
        answer_plain_option(descriptor, command, option, option_side::server, eNEGOTIATED_MCCP,
            protocol->mccp_enabled);
        break;
    case static_cast<char>(TELOPT_MSP):
        answer_plain_option(descriptor, command, option, option_side::server, eNEGOTIATED_MSP,
            protocol->msp_enabled);
        break;
    case static_cast<char>(TELOPT_MXP):
        answer_mxp(descriptor, command);
        break;
    case static_cast<char>(TELOPT_ATCP):
        answer_atcp(descriptor, command, option);
        break;
    case static_cast<char>(TELOPT_EOR):
        answer_plain_option(descriptor, command, option, option_side::server, eNEGOTIATED_EOR,
            protocol->eor_enabled);
        break;
    case static_cast<char>(TELOPT_SGA):
        // Client DO SGA disables IAC GA after prompts.
        answer_plain_option(descriptor, command, option, option_side::server, eNEGOTIATED_SGA,
            protocol->sga_enabled);
        break;
    default:
        refuse_unknown_option(descriptor, command, option);
        break;
    }
}

// Max length kept from a client's TTYPE string.
constexpr int MAX_CLIENT_NAME_LENGTH = 64;

// Extracts printable ASCII characters after the TTYPE `IS` byte into NUL-terminated `out_name`
// (capped at MAX_CLIENT_NAME_LENGTH) and returns the length written.
static int read_ttype_name(const char* data, char (&out_name)[MAX_CLIENT_NAME_LENGTH + 1])
{
    assert(data != nullptr);
    int name_length = 0;
    for (int input_position = 1;
        data[input_position] != '\0' && name_length < MAX_CLIENT_NAME_LENGTH; ++input_position) {
        const unsigned char client_byte = static_cast<unsigned char>(data[input_position]);
        if (client_byte >= FIRST_PRINTABLE_ASCII && client_byte <= LAST_PRINTABLE_ASCII) {
            out_name[name_length++] = data[input_position];
        }
    }
    out_name[name_length] = '\0';
    return name_length;
}

// Stores `client_name` as CLIENT_NAME on the first TTYPE reply (while still "Unknown").
// Returns true if TTYPE cycling must stop.
static bool record_first_client_name(
    protocol_t* protocol, const char* client_name, int name_length)
{
    assert(protocol != nullptr);
    assert(client_name != nullptr);
    if (protocol->variables.text(eMSDP_CLIENT_NAME) != "Unknown") {
        return false;
    }

    const std::string_view first_name(client_name, static_cast<std::size_t>(name_length));
    msdp_set_sanitized(protocol->variables, eMSDP_CLIENT_NAME, first_name);

    // Stop cycling on "ANSI" to avoid locking up Windows telnet.
    return std::strcmp(client_name, "ANSI") == 0;
}

// Cycles through the client's RFC 1091 TTYPE list until a name repeats (either the previous
// TTYPE or the initial CLIENT_NAME). Enables 256 colours if the suffix from the first '-' is
// "-256color" (case-insensitive), and sends another TTYPE SEND unless `stop_cyclic_ttype` is true.
static void request_next_ttype(
    const descriptor_t* descriptor, const char* client_name, bool stop_cyclic_ttype)
{
    assert(descriptor != nullptr);
    assert(descriptor->pProtocol != nullptr);
    assert(client_name != nullptr);
    protocol_t* protocol = descriptor->pProtocol;
    const std::string_view recorded_client_name = protocol->variables.text(eMSDP_CLIENT_NAME);
    const bool has_last_ttype = protocol->last_ttype.has_value();
    const bool repeats_last_ttype = has_last_ttype && *protocol->last_ttype == client_name;
    const bool repeats_client_name
        = has_last_ttype && !repeats_last_ttype && recorded_client_name == client_name;
    if (repeats_last_ttype || repeats_client_name) {
        return;
    }

    static constexpr char ttype_request[]
        = { TELNET_IAC, TELNET_SB, TELOPT_TTYPE, SEND, TELNET_IAC, TELNET_SE, '\0' };
    const char* type_suffix = std::strstr(client_name, "-");

    // Reuses the std::string buffer inside std::optional once already engaged.
    protocol->last_ttype = client_name;

    const bool names_xterm_256
        = type_suffix != nullptr && ascii::equals_ignoring_case(type_suffix, "-256color");
    if (names_xterm_256) {
        // TinTin++, WinTin++, and BlowTorch advertise 256 colours with a "-256color" suffix.
        enable_xterm_256(protocol);
    }

    if (!stop_cyclic_ttype) {
        send_to_client(descriptor, ttype_request);
    }
}

// Parses the MTTS capability bitmask after `mtts_prefix_length` and updates ANSI, UTF-8, and
// 256-colour variables.
static void apply_mtts_capabilities(
    protocol_t* protocol, const char* client_name, std::size_t mtts_prefix_length)
{
    assert(protocol != nullptr);
    assert(client_name != nullptr);
    constexpr int mtts_ansi = 1;
    constexpr int mtts_utf_8 = 4;
    constexpr int mtts_xterm_256 = 8;
    const int mtts_bits = std::atoi(client_name + mtts_prefix_length);
    if ((mtts_bits & mtts_ansi) != 0) {
        protocol->variables.set_number(eMSDP_ANSI_COLORS, 1);
    }

    if ((mtts_bits & mtts_utf_8) != 0) {
        protocol->variables.set_number(eMSDP_UTF_8, 1);
    }

    if ((mtts_bits & mtts_xterm_256) != 0) {
        enable_xterm_256(protocol);
    }
}

// Splits `<name><sep><version>` (e.g. "Mudlet 1.1") into CLIENT_NAME and CLIENT_VERSION,
// truncating `client_name` to `name_length` in place. Returns false if no version follows.
static bool split_client_version(protocol_t* protocol, char* client_name, std::size_t name_length)
{
    assert(protocol != nullptr);
    assert(client_name != nullptr);
    constexpr std::size_t separator_length = 1;
    const std::size_t version_start = name_length + separator_length;
    const std::size_t client_length = std::strlen(client_name);
    if (client_length <= version_start) {
        return false;
    }

    client_name[name_length] = '\0';
    const std::string_view name(client_name, name_length);
    msdp_set_sanitized(protocol->variables, eMSDP_CLIENT_NAME, name);
    msdp_set_sanitized(protocol->variables, eMSDP_CLIENT_VERSION, client_name + version_start);
    return true;
}

// Returns true if `client_name` is a client that supports 256 colours in some versions.
static bool sometimes_supports_xterm_256(const char* client_name)
{
    assert(client_name != nullptr);
    static constexpr const char* client_names[] = { "CMUD", "ATLANTIS", "KILDCLIENT", "TINYFUGUE" };
    for (const char* candidate : client_names) {
        if (ascii::equals_ignoring_case(client_name, candidate)) {
            return true;
        }
    }
    return false;
}

// Infers colour/UTF-8 support (and splits name/version for Mudlet and DecafMUD) from a TTYPE
// string; may truncate `client_name` in place when splitting a version suffix.
static void apply_client_name_capabilities(protocol_t* protocol, char* client_name)
{
    assert(protocol != nullptr);
    assert(client_name != nullptr);
    static constexpr char mtts_prefix[] = "MTTS ";
    static constexpr char mudlet_name[] = "Mudlet";
    static constexpr char decafmud_name[] = "DecafMUD";

    if (ascii::starts_with_ignoring_case(client_name, mtts_prefix)) {
        constexpr std::size_t mtts_prefix_length = std::char_traits<char>::length(mtts_prefix);
        apply_mtts_capabilities(protocol, client_name, mtts_prefix_length);
    } else if (ascii::starts_with_ignoring_case(client_name, mudlet_name)) {
        // Mudlet beta 15+ supports 256 colours, but pre-1.1 builds all report version "1.0".
        protocol->xterm_256_support = eSOMETIMES;

        constexpr std::size_t mudlet_name_length = std::char_traits<char>::length(mudlet_name);
        if (split_client_version(protocol, client_name, mudlet_name_length)) {
            const std::string_view client_version
                = protocol->variables.text(eMSDP_CLIENT_VERSION);
            const bool supports_xterm_256 = client_version.compare("1.1") >= 0;
            if (supports_xterm_256) {
                enable_xterm_256(protocol);
            }
        }
    } else if (ascii::equals_ignoring_case(client_name, "EMACS-RINZAI")) {
        enable_xterm_256(protocol);
    } else if (ascii::starts_with_ignoring_case(client_name, decafmud_name)) {
        enable_xterm_256(protocol);

        constexpr std::size_t decafmud_name_length
            = std::char_traits<char>::length(decafmud_name);
        split_client_version(protocol, client_name, decafmud_name_length);
    } else if (sometimes_supports_xterm_256(client_name)) {
        protocol->xterm_256_support = eSOMETIMES;
    } else if (ascii::equals_ignoring_case(client_name, "ZMUD")) {
        protocol->xterm_256_support = eNO;
    }
}

// Handles one TTYPE subnegotiation: records the client name, cycles to the next TTYPE, infers
// client capabilities, and flushes detected variables.
static void answer_ttype_subnegotiation(const descriptor_t* descriptor, const char* data)
{
    assert(descriptor != nullptr);
    assert(descriptor->pProtocol != nullptr);
    protocol_t* protocol = descriptor->pProtocol;
    char client_name[MAX_CLIENT_NAME_LENGTH + 1];
    const int name_length = read_ttype_name(data, client_name);
    const bool stop_cyclic_ttype = record_first_client_name(protocol, client_name, name_length);
    request_next_ttype(descriptor, client_name, stop_cyclic_ttype);
    apply_client_name_capabilities(protocol, client_name);
    flush_detected_variables(descriptor);
}

// Payload size of a NAWS report: 2-byte big-endian width followed by 2-byte big-endian height.
constexpr int NAWS_REPORT_LENGTH = 4;

// Parses a 4-byte big-endian NAWS window size into `protocol->screen_width`/`screen_height`.
// Short payloads are ignored.
static void read_window_size(protocol_t* protocol, const char* data, int size)
{
    assert(protocol != nullptr);
    assert(data != nullptr);
    if (size < NAWS_REPORT_LENGTH) {
        return;
    }

    protocol->screen_width = static_cast<unsigned char>(data[0]);
    protocol->screen_width <<= 8;
    protocol->screen_width += static_cast<unsigned char>(data[1]);

    protocol->screen_height = static_cast<unsigned char>(data[2]);
    protocol->screen_height <<= 8;
    protocol->screen_height += static_cast<unsigned char>(data[3]);
}

// Dispatches a complete telnet subnegotiation (`option` + NUL-terminated `data` of length `size`).
static void perform_subnegotiation(
    const descriptor_t* descriptor, char option, const char* data, int size)
{
    assert(descriptor != nullptr);
    assert(descriptor->pProtocol != nullptr);
    protocol_t* protocol = descriptor->pProtocol;

    switch (option) {
    case static_cast<char>(TELOPT_TTYPE):
        if (protocol->ttype_enabled) {
            answer_ttype_subnegotiation(descriptor, data);
        }
        break;

    case static_cast<char>(TELOPT_NAWS):
        if (protocol->naws_enabled) {
            read_window_size(protocol, data, size);
        }
        break;

    case static_cast<char>(TELOPT_CHARSET):
        // Server always sends ISO-8859-1 regardless of the client's CHARSET reply.
        break;

    case static_cast<char>(TELOPT_MSDP):
        if (protocol->msdp_enabled) {
            const std::string_view payload(data, static_cast<std::size_t>(size));
            parse_msdp(descriptor, payload);
        }
        break;

    case static_cast<char>(TELOPT_ATCP):
        // MSDP takes precedence over ATCP when both are enabled.
        if (protocol->atcp_enabled && !protocol->msdp_enabled) {
            const std::string_view payload(data, static_cast<std::size_t>(size));
            parse_atcp(descriptor, payload);
        }
        break;

    default:
        break;
    }
}

static void send_negotiation_sequence(const descriptor_t* descriptor, char command, char option)
{
    // Pass explicit length because an option code may be 0 (TELOPT_BINARY).
    const char sequence[] = { TELNET_IAC, command, option };

    send_to_client(descriptor, std::string_view(sequence, sizeof(sequence)));
}

// Updates `option_states[option]` to `will_do` and returns true if it changed.
// When changed and `send_reply` is true, sends DO/DONT (client options) or WILL/WONT (server
// options). MCCP is tracked only and never sent.
static bool confirm_negotiation(
    const descriptor_t* descriptor, negotiated_t option, bool will_do, bool send_reply)
{
    assert(descriptor != nullptr);
    assert(descriptor->pProtocol != nullptr);
    bool changed = false;

    if (option >= eNEGOTIATED_TTYPE && option < eNEGOTIATED_MAX) {
        if (descriptor->pProtocol->option_states[option] != will_do) {
            descriptor->pProtocol->option_states[option] = will_do;

            changed = true;

            if (send_reply) {
                char client_option_reply = TELNET_DONT;
                char server_option_reply = TELNET_WONT;
                if (will_do) {
                    client_option_reply = TELNET_DO;
                    server_option_reply = TELNET_WILL;
                }

                switch (option) {
                case eNEGOTIATED_TTYPE:
                    send_negotiation_sequence(descriptor, client_option_reply, TELOPT_TTYPE);
                    break;
                case eNEGOTIATED_ECHO:
                    send_negotiation_sequence(descriptor, server_option_reply, TELOPT_ECHO);
                    break;
                case eNEGOTIATED_NAWS:
                    send_negotiation_sequence(descriptor, client_option_reply, TELOPT_NAWS);
                    break;
                case eNEGOTIATED_CHARSET:
                    send_negotiation_sequence(descriptor, client_option_reply, TELOPT_CHARSET);
                    break;
                case eNEGOTIATED_MSDP:
                    send_negotiation_sequence(descriptor, server_option_reply, TELOPT_MSDP);
                    break;
                case eNEGOTIATED_MSSP:
                    send_negotiation_sequence(descriptor, server_option_reply, TELOPT_MSSP);
                    break;
                case eNEGOTIATED_ATCP:
                    send_negotiation_sequence(
                        descriptor, client_option_reply, static_cast<char>(TELOPT_ATCP));
                    break;
                case eNEGOTIATED_MSP:
                    send_negotiation_sequence(descriptor, server_option_reply, TELOPT_MSP);
                    break;
                case eNEGOTIATED_MXP:
                    send_negotiation_sequence(descriptor, client_option_reply, TELOPT_MXP);
                    break;
                case eNEGOTIATED_MXP2:
                    send_negotiation_sequence(descriptor, server_option_reply, TELOPT_MXP);
                    break;
                case eNEGOTIATED_MCCP:
                    break;
                case eNEGOTIATED_EOR:
                    send_negotiation_sequence(descriptor, server_option_reply, TELOPT_EOR);
                    break;
                case eNEGOTIATED_SGA:
                    send_negotiation_sequence(descriptor, server_option_reply, TELOPT_SGA);
                    break;
                default:
                    changed = false;
                    break;
                }
            }
        }
    }

    return changed;
}

// Returns true if `byte` is one of the 6 MSDP framing markers (MSDP_VAR..MSDP_ARRAY_CLOSE).
static constexpr bool is_msdp_marker(char byte)
{
    return byte >= MSDP_VAR && byte <= MSDP_ARRAY_CLOSE;
}

// Scans from `in_out_position` to the next MSDP marker (or end of `payload`), advances
// `in_out_position` to that stop point, and returns the slice truncated to MAX_MSDP_SIZE bytes.
static std::string_view take_msdp_part(std::string_view payload, std::size_t& in_out_position)
{
    const std::size_t part_position = in_out_position;
    const std::string_view::const_iterator part_start = payload.begin() + part_position;
    const std::string_view::const_iterator part_end
        = std::find_if(part_start, payload.end(), is_msdp_marker);
    in_out_position = static_cast<std::size_t>(part_end - payload.begin());

    const std::size_t part_length = static_cast<std::size_t>(part_end - part_start);
    constexpr std::size_t longest_part = MAX_MSDP_SIZE;
    const std::size_t kept_length = std::min(part_length, longest_part);
    return payload.substr(part_position, kept_length);
}

// Returns the index just past the MSDP table opening at `position` (handling nested tables),
// or `payload.size()` if unclosed.
static std::size_t skip_msdp_table(std::string_view payload, std::size_t position)
{
    int table_depth = 0;
    for (; position < payload.size(); ++position) {
        if (payload[position] == MSDP_TABLE_OPEN) {
            ++table_depth;
        } else if (payload[position] == MSDP_TABLE_CLOSE) {
            --table_depth;
            if (table_depth == 0) {
                return position + 1;
            }
        }
    }
    return payload.size();
}

// Sends all deduplicated variables accumulated in `requests` (in variable_t order): SEND entries
// via MSDPSend(), and remaining REPORT entries via MSDPFlush().
static void send_requested_variables(
    const descriptor_t* descriptor, const msdp_message_requests& requests)
{
    if (requests.sends.none() && requests.reports.none()) {
        return;
    }

    for (int variable_index = eMSDP_NONE + 1; variable_index < eMSDP_MAX; ++variable_index) {
        const variable_t variable = static_cast<variable_t>(variable_index);
        if (requests.sends[variable_index]) {
            MSDPSend(descriptor, variable);
        } else if (requests.reports[variable_index]) {
            MSDPFlush(descriptor, variable);
        }
    }
}

// Parses an MSDP subnegotiation payload, dispatching each `(name, value)` pair (or array element)
// to execute_msdp_pair() and skipping table values. Truncates names/values to MAX_MSDP_SIZE bytes
// and sends deduplicated requested variables once parsing finishes.
static void parse_msdp(const descriptor_t* descriptor, std::string_view payload)
{
    msdp_message_requests requests;
    // Active variable name from the most recent MSDP_VAR (empty until first MSDP_VAR).
    std::string_view name;
    std::size_t position = 0;

    // Each value ends at the next marker, so array elements naturally dispatch one by one.
    while (position < payload.size()) {
        const char payload_byte = payload[position];
        ++position;
        const bool opens_table = position < payload.size() && payload[position] == MSDP_TABLE_OPEN;
        if (payload_byte == MSDP_VAR) {
            name = take_msdp_part(payload, position);
        } else if (payload_byte == MSDP_VAL && opens_table) {
            position = skip_msdp_table(payload, position);
        } else if (payload_byte == MSDP_VAL) {
            const std::string_view value = take_msdp_part(payload, position);
            execute_msdp_pair(descriptor, name, value, requests);
        } else if (payload_byte == MSDP_TABLE_OPEN) {
            position = skip_msdp_table(payload, position - 1);
        }
    }

    send_requested_variables(descriptor, requests);
}

// Compile-time check that all variable names in VARIABLE_NAME_TABLE are case-insensitively unique.
static constexpr bool variable_names_differ_ignoring_case()
{
    for (int first_index = eMSDP_NONE + 1; first_index < eMSDP_MAX; ++first_index) {
        for (int second_index = first_index + 1; second_index < eMSDP_MAX; ++second_index) {
            const std::string_view first_name = VARIABLE_NAME_TABLE[first_index].name;
            const std::string_view second_name = VARIABLE_NAME_TABLE[second_index].name;
            if (ascii::equals_ignoring_case(first_name, second_name)) {
                return false;
            }
        }
    }
    return true;
}

static_assert(variable_names_differ_ignoring_case(),
    "Two MSDP variable names differ only in case, so find_variable finds only the first.");

// Legacy/alternate wire name mapped to a canonical MSDP variable.
struct variable_alias_t {
    std::string_view name; // Alternate wire name accepted from clients.
    variable_t variable; // Canonical variable it resolves to.
};

// Alternate wire names accepted by find_variable() (not advertised in LIST replies).
// Some older clients and web proxies send CLIENT_ID instead of CLIENT_NAME.
static constexpr std::array<variable_alias_t, 1> VARIABLE_ALIASES = { {
    { "CLIENT_ID", eMSDP_CLIENT_NAME },
} };

// Compile-time check that no alias collides with a canonical name in VARIABLE_NAME_TABLE.
static constexpr bool aliases_differ_from_variable_names()
{
    for (const variable_alias_t& alias : VARIABLE_ALIASES) {
        for (int variable_index = eMSDP_NONE + 1; variable_index < eMSDP_MAX; ++variable_index) {
            if (ascii::equals_ignoring_case(alias.name, VARIABLE_NAME_TABLE[variable_index].name)) {
                return false;
            }
        }
    }
    return true;
}

static_assert(aliases_differ_from_variable_names(),
    "An MSDP alias equals a variable name, so find_variable never reaches the alias.");

// Looks up an MSDP variable by canonical name or alias (case-insensitive); returns eMSDP_NONE if
// not found.
static variable_t find_variable(std::string_view name)
{
    for (int variable_index = eMSDP_NONE + 1; variable_index < eMSDP_MAX; ++variable_index) {
        if (ascii::equals_ignoring_case(name, VARIABLE_NAME_TABLE[variable_index].name)) {
            return static_cast<variable_t>(variable_index);
        }
    }

    for (const variable_alias_t& alias : VARIABLE_ALIASES) {
        if (ascii::equals_ignoring_case(name, alias.name)) {
            return alias.variable;
        }
    }
    return eMSDP_NONE;
}

// Handles SEND: if `variable_name` is known, queues it in `requests.sends` and records that the
// client has requested data.
static void send_variable_named(const descriptor_t* descriptor, std::string_view variable_name,
    msdp_message_requests& requests)
{
    assert(descriptor != nullptr);
    assert(descriptor->pProtocol != nullptr);
    const variable_t variable = find_variable(variable_name);
    if (variable != eMSDP_NONE) {
        descriptor->pProtocol->client_asked_for_data = true;
        requests.sends.set(variable);
    }
}

// Returns true if `variable_index` belongs in SENDABLE_VARIABLES / REPORTABLE_VARIABLES (non-GUI).
static bool is_listed_as_sendable(int variable_index)
{
    return !VARIABLE_NAME_TABLE[variable_index].gui;
}

// Returns true if `name` is "ALL" or "REPORTABLE_VARIABLES" (case-insensitive).
static bool names_every_reportable_variable(std::string_view name)
{
    if (ascii::equals_ignoring_case(name, "ALL")) {
        return true;
    }
    return ascii::equals_ignoring_case(name, "REPORTABLE_VARIABLES");
}

// Marks `variable` reported and dirty (even if already reported, so clients reloading scripts
// receive current values). Variables needing no character are queued for immediate flush;
// character variables wait for the next periodic update.
static void report_variable(
    const descriptor_t* descriptor, variable_t variable, msdp_message_requests& requests)
{
    assert(descriptor != nullptr);
    assert(descriptor->pProtocol != nullptr);
    descriptor->pProtocol->variables.report(variable);
    // Defer character variables to the next update so they are refreshed from the character first.
    if (VARIABLE_NAME_TABLE[variable].needs_no_character) {
        requests.reports.set(variable);
    }
}

// Handles REPORT: subscribes to `variable_name` (if known) or all reportable variables for "ALL"
// / "REPORTABLE_VARIABLES", and records that the client has requested data.
static void report_variable_named(const descriptor_t* descriptor, std::string_view variable_name,
    msdp_message_requests& requests)
{
    assert(descriptor != nullptr);
    assert(descriptor->pProtocol != nullptr);
    if (names_every_reportable_variable(variable_name)) {
        descriptor->pProtocol->client_asked_for_data = true;
        for (int variable_index = eMSDP_NONE + 1; variable_index < eMSDP_MAX; ++variable_index) {
            if (is_listed_as_sendable(variable_index)) {
                report_variable(descriptor, static_cast<variable_t>(variable_index), requests);
            }
        }
        return;
    }

    const variable_t variable = find_variable(variable_name);
    if (variable != eMSDP_NONE) {
        descriptor->pProtocol->client_asked_for_data = true;
        report_variable(descriptor, variable, requests);
    }
}

// One-time notice sent to an `always`-mode player when their client sends UNREPORT or RESET.
constexpr char UNREPORT_IGNORED_NOTICE[]
    = "Your MUD client asked to stop receiving some MSDP data, but 'set msdp always' sends "
      "everything. Type 'set msdp standard' to let your client choose.\r\n";

// Sends UNREPORT_IGNORED_NOTICE to `descriptor->character` at most once per connection.
static void tell_unreport_ignored(const descriptor_t* descriptor)
{
    assert(descriptor != nullptr);
    assert(descriptor->pProtocol != nullptr);
    protocol_t* protocol = descriptor->pProtocol;
    if (!protocol->told_unreport_ignored) {
        protocol->told_unreport_ignored = true;
        send_to_char(UNREPORT_IGNORED_NOTICE, descriptor->character);
    }
}

// Handles UNREPORT for `variable_name`. In `always` mode, clears the reported flag (for a later
// switch to `standard`) without clearing dirty, and notifies the player once.
static void unreport_variable_named(const descriptor_t* descriptor, std::string_view variable_name)
{
    assert(descriptor != nullptr);
    assert(descriptor->pProtocol != nullptr);
    const variable_t variable = find_variable(variable_name);
    if (variable == eMSDP_NONE) {
        return;
    }

    protocol_t* protocol = descriptor->pProtocol;
    if (!sends_every_variable(descriptor)) {
        protocol->variables.unreport(variable);
        return;
    }

    protocol->variables.set_reported(variable, false);
    tell_unreport_ignored(descriptor);
}

// Handles RESET for REPORTABLE_VARIABLES, REPORTED_VARIABLES, or VARIABLES.
// In `always` mode, clears reported flags while keeping dirty flags and notifies the player once.
static void reset_reported_variables(const descriptor_t* descriptor, std::string_view list_name)
{
    assert(descriptor != nullptr);
    assert(descriptor->pProtocol != nullptr);
    const bool resets_variables = ascii::equals_ignoring_case(list_name, "REPORTABLE_VARIABLES")
        || ascii::equals_ignoring_case(list_name, "REPORTED_VARIABLES")
        || ascii::equals_ignoring_case(list_name, "VARIABLES");
    if (!resets_variables) {
        return;
    }

    msdp_variables_t& variables = descriptor->pProtocol->variables;
    if (!sends_every_variable(descriptor)) {
        variables.unreport_all();
        return;
    }

    for (int variable_index = eMSDP_NONE + 1; variable_index < eMSDP_MAX; ++variable_index) {
        variables.set_reported(static_cast<variable_t>(variable_index), false);
    }
    tell_unreport_ignored(descriptor);
}

// Sends a space-separated MSDP list named `list_name` containing every variable whose index
// satisfies `includes(index)`.
template <typename Includes>
static void send_variable_list(
    const descriptor_t* descriptor, std::string_view list_name, Includes includes)
{
    char name_list[MAX_VARIABLE_LENGTH];
    std::size_t list_length = 0;

    for (int variable_index = eMSDP_NONE + 1; variable_index < eMSDP_MAX; ++variable_index) {
        if (includes(variable_index)) {
            list_length = append_list_name(
                name_list, list_length, VARIABLE_NAME_TABLE[variable_index].name);
        }
    }

    const std::string_view names(name_list, list_length);
    MSDPSendList(descriptor, list_name, names);
}

// Wire names for each `msdp_list` enumerator (indexed by `msdp_list`).
constexpr std::array<std::string_view, MSDP_LIST_COUNT> MSDP_LIST_NAMES = { "COMMANDS", "LISTS",
    SENDABLE_VARIABLES_LIST, REPORTABLE_VARIABLES_LIST, REPORTED_VARIABLES_LIST,
    CONFIGURABLE_VARIABLES_LIST, GUI_VARIABLES_LIST };

// Looks up `list_name` (case-insensitive) in MSDP_LIST_NAMES; returns `msdp_list::count` if none.
static msdp_list find_msdp_list(std::string_view list_name)
{
    for (std::size_t list_index = 0; list_index < MSDP_LIST_COUNT; ++list_index) {
        if (ascii::equals_ignoring_case(list_name, MSDP_LIST_NAMES[list_index])) {
            return static_cast<msdp_list>(list_index);
        }
    }
    return msdp_list::count;
}

// Sends the MSDP LIST reply for `list`, echoing `list_name` as the variable name where expected.
static void send_msdp_list(
    const descriptor_t* descriptor, msdp_list list, std::string_view list_name)
{
    assert(descriptor != nullptr);
    assert(descriptor->pProtocol != nullptr);
    const protocol_t* protocol = descriptor->pProtocol;

    switch (list) {
    case msdp_list::commands: {
        static constexpr char name_list[] = "LIST REPORT RESET SEND UNREPORT";
        MSDPSendList(descriptor, "COMMANDS", name_list);
        break;
    }
    case msdp_list::lists: {
        static constexpr char name_list[]
            = "COMMANDS LISTS CONFIGURABLE_VARIABLES REPORTABLE_VARIABLES "
              "REPORTED_VARIABLES SENDABLE_VARIABLES GUI_VARIABLES";
        MSDPSendList(descriptor, "LISTS", name_list);
        break;
    }
    case msdp_list::sendable_variables:
    case msdp_list::reportable_variables:
        send_variable_list(descriptor, list_name, is_listed_as_sendable);
        break;
    case msdp_list::reported_variables:
        send_variable_list(descriptor, list_name, [protocol](int variable_index) -> bool {
            return protocol->variables.is_reported(static_cast<variable_t>(variable_index));
        });
        break;
    case msdp_list::configurable_variables:
        send_variable_list(descriptor, CONFIGURABLE_VARIABLES_LIST, [](int variable_index) -> bool {
            return VARIABLE_NAME_TABLE[variable_index].configurable;
        });
        break;
    case msdp_list::gui_variables:
        send_variable_list(descriptor, list_name, [](int variable_index) -> bool {
            return VARIABLE_NAME_TABLE[variable_index].gui;
        });
        break;
    case msdp_list::count:
        break;
    }
}

// Handles LIST: sends `list_name` at most once per message (silently ignores unknown names).
static void answer_msdp_list(const descriptor_t* descriptor, std::string_view list_name,
    msdp_message_requests& requests)
{
    const msdp_list list = find_msdp_list(list_name);
    if (list == msdp_list::count) {
        return;
    }

    const std::size_t list_index = static_cast<std::size_t>(list);
    if (requests.lists_answered[list_index]) {
        return;
    }
    requests.lists_answered.set(list_index);
    send_msdp_list(descriptor, list, list_name);
}

// Writes printable ASCII bytes from `value` (capped at `description.maximum`) to a configurable
// string variable if at least `description.minimum` bytes survive and write-once rules permit it.
static void set_configurable_text(msdp_variables_t& variables, variable_t variable,
    const variable_name_t& description, std::string_view value)
{
    // Prevent clients from overwriting an already-detected write-once value (e.g., CLIENT_NAME).
    std::string& stored = variables.stored_text(variable);
    const bool can_write = !description.write_once || stored == "Unknown";
    if (!can_write) {
        return;
    }

    char stored_text[MAX_CONFIGURABLE_STRING_LENGTH + 1];
    int stored_length = 0;
    for (std::string_view::const_iterator value_position = value.begin();
         stored_length < description.maximum && value_position != value.end(); ++value_position) {
        const unsigned char value_byte = static_cast<unsigned char>(*value_position);
        if (value_byte >= FIRST_PRINTABLE_ASCII && value_byte <= LAST_PRINTABLE_ASCII) {
            stored_text[stored_length++] = *value_position;
        }
    }
    stored_text[stored_length++] = '\0';

    if (stored_length > description.minimum) {
        // Subtract 1 to exclude the trailing NUL counted in `stored_length`.
        const std::size_t text_length = static_cast<std::size_t>(stored_length) - 1;
        stored.assign(stored_text, text_length);
    }
}

// Parses `value` (ignoring leading spaces) as an integer and stores it if all remaining characters
// are digits and the value lies within `[description.minimum, description.maximum]`.
static void set_configurable_number(msdp_variables_t& variables, variable_t variable,
    const variable_name_t& description, std::string_view value)
{
    const std::size_t digits_start = value.find_first_not_of(' ');
    if (digits_start == std::string_view::npos) {
        return;
    }
    const std::string_view digits = value.substr(digits_start);
    if (!is_all_digits(digits)) {
        return;
    }

    // Overflow past int fails `from_chars` and is rejected as out of range.
    int number = 0;
    const std::from_chars_result parsed
        = std::from_chars(digits.data(), digits.data() + digits.size(), number);
    const bool in_range = parsed.ec == std::errc() && number >= description.minimum
        && number <= description.maximum;
    if (in_range) {
        variables.stored_number(variable) = number;
    }
}

// Updates `variable_name` from `value` if it is a known client-configurable variable.
static void set_configurable_variable(
    const descriptor_t* descriptor, std::string_view variable_name, std::string_view value)
{
    assert(descriptor != nullptr);
    assert(descriptor->pProtocol != nullptr);
    const variable_t variable = find_variable(variable_name);
    if (variable == eMSDP_NONE || !VARIABLE_NAME_TABLE[variable].configurable) {
        return;
    }

    const variable_name_t& description = VARIABLE_NAME_TABLE[variable];
    msdp_variables_t& variables = descriptor->pProtocol->variables;
    if (description.is_string) {
        set_configurable_text(variables, variable, description, value);
    } else {
        set_configurable_number(variables, variable, description, value);
    }
}

// Logs once per connection when a client message exceeds MAX_MSDP_COMMANDS_PER_MESSAGE.
static void log_command_limit_once(const descriptor_t* descriptor)
{
    assert(descriptor != nullptr);
    assert(descriptor->pProtocol != nullptr);
    protocol_t* protocol = descriptor->pProtocol;
    if (protocol->logged_command_limit) {
        return;
    }

    protocol->logged_command_limit = true;
    char log_text[192];
    std::snprintf(log_text, sizeof(log_text),
        "MSDP: a message from %s carried more than %d commands; the rest were ignored.",
        descriptor->host, MAX_MSDP_COMMANDS_PER_MESSAGE);
    report_bug(log_text);
}

// Executes one client MSDP/ATCP command (SEND, REPORT, RESET, UNREPORT, LIST) or sets a
// configurable variable. Ignores empty names/values and any commands beyond
// MAX_MSDP_COMMANDS_PER_MESSAGE in the same message (logged once per connection).
static void execute_msdp_pair(const descriptor_t* descriptor, std::string_view name,
    std::string_view value, msdp_message_requests& requests)
{
    if (name.empty() || value.empty()) {
        return;
    }

    if (requests.commands >= MAX_MSDP_COMMANDS_PER_MESSAGE) {
        log_command_limit_once(descriptor);
        return;
    }
    ++requests.commands;

    if (ascii::equals_ignoring_case(name, "SEND")) {
        send_variable_named(descriptor, value, requests);
    } else if (ascii::equals_ignoring_case(name, "REPORT")) {
        report_variable_named(descriptor, value, requests);
    } else if (ascii::equals_ignoring_case(name, "RESET")) {
        reset_reported_variables(descriptor, value);
    } else if (ascii::equals_ignoring_case(name, "UNREPORT")) {
        unreport_variable_named(descriptor, value);
    } else if (ascii::equals_ignoring_case(name, "LIST")) {
        answer_msdp_list(descriptor, value, requests);
    } else {
        set_configurable_variable(descriptor, name, value);
    }
}

// Truncates `text` to at most MAX_MSDP_SIZE bytes.
static std::string_view limit_to_msdp_size(std::string_view text)
{
    constexpr std::size_t longest_part = MAX_MSDP_SIZE;
    return text.substr(0, longest_part);
}

// Executes one ATCP command (the slice after `@`): parses the name up to the first space, then
// dispatches each space-separated value to execute_msdp_pair() as part of the message requests
// belongs to. Ignores commands without a space.
static void execute_atcp_command(const descriptor_t* descriptor, std::string_view command,
    msdp_message_requests& requests)
{
    const std::size_t name_end = command.find(' ');
    if (name_end == std::string_view::npos) {
        return;
    }
    const std::string_view name_text = command.substr(0, name_end);
    const std::string_view name = limit_to_msdp_size(name_text);

    std::size_t value_start = name_end + 1;
    while (value_start <= command.size()) {
        std::size_t value_end = command.find(' ', value_start);
        if (value_end == std::string_view::npos) {
            value_end = command.size();
        }
        const std::string_view value_text = command.substr(value_start, value_end - value_start);
        const std::string_view value = limit_to_msdp_size(value_text);
        execute_msdp_pair(descriptor, name, value, requests);
        value_start = value_end + 1;
    }
}

// Parses an ATCP payload into `@`-prefixed commands, executes each one, then sends the variables
// the payload asked for, each at most once. Leading text before the first `@` is ignored.
static void parse_atcp(const descriptor_t* descriptor, std::string_view payload)
{
    msdp_message_requests requests;
    std::size_t command_start = payload.find('@');
    while (command_start != std::string_view::npos) {
        const std::size_t text_start = command_start + 1;
        const std::size_t next_command = payload.find('@', text_start);
        std::size_t text_end = payload.size();
        if (next_command != std::string_view::npos) {
            text_end = next_command;
        }
        const std::string_view command = payload.substr(text_start, text_end - text_start);
        execute_atcp_command(descriptor, command, requests);
        command_start = next_command;
    }

    send_requested_variables(descriptor, requests);
}

// Sends the server's MSSP status subnegotiation.
static void send_mssp(const descriptor_t* descriptor)
{
    // Header is `IAC SB MSSP` (3 bytes); reserve 4 bytes at the end for `IAC SE` and NUL.
    constexpr int mssp_header_length = 3;
    constexpr int mssp_trailer_room = 4;
    constexpr int pair_buffer_size = 128;
    char mssp_text[MAX_MSSP_BUFFER];
    char pair_text[pair_buffer_size];
    int mssp_length = mssp_header_length;

    // Field names must match the MSSP spec verbatim or MUD crawlers reject the payload.
    static constexpr MSSP_t mssp_table[] = {
        // Required
        { "NAME", MUD_NAME },
        { "PLAYERS", "0" },
        { "UPTIME", "0" },

        // Generic
        { "CRAWL DELAY", "-1" },
    };

    std::snprintf(mssp_text, sizeof(mssp_text), "%c%c%c", IAC, SB, TELOPT_MSSP);

    for (const MSSP_t& entry : mssp_table) {
        int pair_length;

        std::snprintf(pair_text, sizeof(pair_text), "%c%.*s%c%.*s", MSSP_VAR,
            printf_precision(entry.name), entry.name.data(), MSSP_VAL,
            printf_precision(entry.value), entry.value.data());

        // Omit any entry that would overflow MAX_MSSP_BUFFER.
        pair_length = std::strlen(pair_text);
        if (pair_length + mssp_length < MAX_MSSP_BUFFER - mssp_trailer_room) {
            std::memcpy(
                mssp_text + mssp_length, pair_text, static_cast<std::size_t>(pair_length) + 1);
            mssp_length += pair_length;
        }
    }

    std::snprintf(mssp_text + mssp_length,
        sizeof(mssp_text) - static_cast<std::size_t>(mssp_length), "%c%c", IAC, SE);

    send_to_client(descriptor, mssp_text);
}

// Extracts the value immediately after `tag` (e.g. "VERSION=") in `text`: optional opening quote
// followed by letters, digits, and dots, stored in a static buffer (overwritten on next call).
// Returns nullptr if `tag` is absent, reaches end-of-string without a delimiter, or hits 60 chars.
static char* find_mxp_tag_value(const char* tag, const char* text)
{
    assert(tag != nullptr);
    assert(text != nullptr);
    constexpr int value_buffer_size = 64;
    constexpr int max_value_length = 60;
    static char tag_value[value_buffer_size];
    const char* cursor = std::strstr(text, tag);

    if (cursor != nullptr) {
        const char* text_end = text + std::strlen(text);

        cursor += std::strlen(tag);

        if (cursor < text_end) {
            int value_length = 0;

            if (*cursor == '\"') {
                cursor++;
            }

            for (; cursor < text_end && value_length < max_value_length; ++cursor) {
                char letter = *cursor;
                if (letter == '.' || ascii::is_digit(letter) || ascii::is_alpha(letter)) {
                    tag_value[value_length++] = letter;
                } else {
                    tag_value[value_length] = '\0';
                    return tag_value;
                }
            }
        }
    }

    return nullptr;
}

// Maps an RGB triple (each channel 0-5) to the nearest 16-colour ANSI escape code (background if
// `background` is true, else bold or normal foreground).
static const char* get_ansi_colour(bool background, int red, int green, int blue)
{
    const char* background_colour = nullptr;
    const char* bold_colour = nullptr;
    const char* dark_colour = nullptr;
    bool is_bright = false;

    if (red == green && red == blue && red < 2) {
        background_colour = ANSI_BACKGROUND_BLACK;
        bold_colour = ANSI_BOLD_BLACK;
        dark_colour = ANSI_DARK_BLACK;
        is_bright = red >= 1;
    } else if (red == green && red == blue) {
        background_colour = ANSI_BACKGROUND_WHITE;
        bold_colour = ANSI_BOLD_WHITE;
        dark_colour = ANSI_DARK_WHITE;
        is_bright = red >= 4;
    } else if (red > green && red > blue) {
        background_colour = ANSI_BACKGROUND_RED;
        bold_colour = ANSI_BOLD_RED;
        dark_colour = ANSI_DARK_RED;
        is_bright = red >= 3;
    } else if (red == green && red > blue) {
        background_colour = ANSI_BACKGROUND_YELLOW;
        bold_colour = ANSI_BOLD_YELLOW;
        dark_colour = ANSI_DARK_YELLOW;
        is_bright = red >= 3;
    } else if (red == blue && red > green) {
        background_colour = ANSI_BACKGROUND_MAGENTA;
        bold_colour = ANSI_BOLD_MAGENTA;
        dark_colour = ANSI_DARK_MAGENTA;
        is_bright = red >= 3;
    } else if (green > blue) {
        background_colour = ANSI_BACKGROUND_GREEN;
        bold_colour = ANSI_BOLD_GREEN;
        dark_colour = ANSI_DARK_GREEN;
        is_bright = green >= 3;
    } else if (green == blue) {
        background_colour = ANSI_BACKGROUND_CYAN;
        bold_colour = ANSI_BOLD_CYAN;
        dark_colour = ANSI_DARK_CYAN;
        is_bright = green >= 3;
    } else {
        background_colour = ANSI_BACKGROUND_BLUE;
        bold_colour = ANSI_BOLD_BLUE;
        dark_colour = ANSI_DARK_BLUE;
        is_bright = blue >= 3;
    }

    if (background) {
        return background_colour;
    }
    if (is_bright) {
        return bold_colour;
    }
    return dark_colour;
}

// Formats an xterm-256 escape code for RGB channels in 0-5 into a static buffer (overwritten on
// next call).
static const char* get_xterm_colour(bool background, int red, int green, int blue)
{
    static char escape_code[16];
    int xterm_colour_index = 16 + (red * 36) + (green * 6) + blue;
    std::snprintf(escape_code, sizeof(escape_code), "\033[%c8;5;%c%c%cm",
        '3' + background, // 38 = foreground, 48 = background.
        '0' + (xterm_colour_index / 100),
        '0' + ((xterm_colour_index % 100) / 10),
        '0' + (xterm_colour_index % 10));
    return escape_code;
}

// Returns true if `rgb_code` matches the RGB colour format accepted by ColourRGB().
static bool is_valid_colour(std::string_view rgb_code)
{
    if (rgb_code.size() < static_cast<std::size_t>(RGB_COLOUR_CODE_LENGTH)) {
        return false;
    }

    if (ascii::to_lower(rgb_code[0]) != 'f' && ascii::to_lower(rgb_code[0]) != 'b') {
        return false;
    }

    for (int digit_index = 1; digit_index < RGB_COLOUR_CODE_LENGTH; ++digit_index) {
        if (rgb_code[digit_index] < '0' || rgb_code[digit_index] > '5') {
            return false;
        }
    }

    return true;
}

// Returns true if `text` is empty or contains only ASCII decimal digits.
static bool is_all_digits(std::string_view text)
{
    return std::all_of(text.begin(), text.end(), ascii::is_digit);
}
