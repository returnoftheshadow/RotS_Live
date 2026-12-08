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

// The telnet command bytes from <arpa/telnet.h>, as the char values the input and output buffers
// hold.
constexpr char TELNET_IAC = static_cast<char>(IAC);
constexpr char TELNET_SB = static_cast<char>(SB);
constexpr char TELNET_SE = static_cast<char>(SE);
constexpr char TELNET_WILL = static_cast<char>(WILL);
constexpr char TELNET_WONT = static_cast<char>(WONT);
constexpr char TELNET_DO = static_cast<char>(DO);
constexpr char TELNET_DONT = static_cast<char>(DONT);

// The byte that starts an ANSI escape sequence, including the MXP line tags.
constexpr char ANSI_ESCAPE = '\033';

// The size of the stack buffers that hold an MXP tag, and the longest tag they accept with room
// for its framing.
constexpr int MXP_BUFFER_SIZE = 1024;
constexpr int MAX_MXP_TAG_LENGTH = 1000;

// The bytes allowed for the telnet and MSDP framing around an MSDP variable's name and value.
constexpr std::size_t MSDP_FRAMING_LENGTH = 12;

// The length of an RGB colour code such as "F500": the layer letter, then three digits.
constexpr int RGB_COLOUR_CODE_LENGTH = 4;

// The printable ASCII range kept from client-supplied names and values.
constexpr unsigned char FIRST_PRINTABLE_ASCII = 0x20;
constexpr unsigned char LAST_PRINTABLE_ASCII = 0x7e;

// An ATCP pair has two parts, the variable and the value, indexed by MSDP_VAR - 1 and
// MSDP_VAL - 1.
constexpr int MSDP_PAIR_PARTS = 2;
static_assert(MSDP_VAR - 1 < MSDP_PAIR_PARTS && MSDP_VAL - 1 < MSDP_PAIR_PARTS,
    "An ATCP pair part's index is outside the parsed pair.");

#include "comm.h"

// Writes bytes to descriptor's socket, which must not be null, and raises a positive write_oob to
// 2. Returns whether every byte was written; a descriptor without a socket counts as written.
static bool send_to_client(const descriptor_t* descriptor, std::string_view bytes)
{
    assert(descriptor != nullptr);
    assert(descriptor->pProtocol != nullptr);
    if (descriptor->pProtocol->write_oob > 0) {
        descriptor->pProtocol->write_oob = 2;
    }
    return write_to_descriptor(descriptor->descriptor, bytes.data(), bytes.size()) == 0;
}

// Logs text to the server log as it is, never as a printf format.
static void report_bug(const char* text) { vmudlog(NRM, "%s", text); }

// Sends text to descriptor after a plain "[INFO] " label.
static void send_info_message(const descriptor_t* descriptor, const char* text)
{
    send_to_client(descriptor, "[INFO] ");
    send_to_client(descriptor, text);
}

// The protocol state of descriptor, or nullptr for a null descriptor.
static protocol_t* protocol_of(const descriptor_t* descriptor)
{
    if (descriptor == nullptr) {
        return nullptr;
    }
    return descriptor->pProtocol;
}

// The default layouts of the GUI variables, an MSDP extension for clients that offer a generic
// GUI. Each is an MSDP array: a button's label and command, or a gauge's label, colour and the
// MSDP variables for its value and maximum.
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

// VARIABLE_NAME_TABLE entries for each kind of variable.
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

// Each variable's description, at its variable_t index; ProtocolCreate checks the order.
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

    // Fills the eMSDP_MAX slot; no variable has it.
    NUMBER_READ_ONLY(eMSDP_MAX, "")
};

// Whether exactly the configurable and GUI variables, SERVER_ID and SNIPPET_VERSION need no
// character in VARIABLE_NAME_TABLE.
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

// The most characters a client may store in a configurable string variable.
constexpr int MAX_CONFIGURABLE_STRING_LENGTH = 40;

// The largest maximum of any configurable string variable in VARIABLE_NAME_TABLE.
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

// The length of a space-separated list of every name in VARIABLE_NAME_TABLE, with its NUL.
static constexpr std::size_t all_variable_names_length()
{
    std::size_t length = 0;
    for (int index = eMSDP_NONE + 1; index < eMSDP_MAX; ++index) {
        length += VARIABLE_NAME_TABLE[index].name.size() + 1;
    }
    return length;
}

static_assert(all_variable_names_length() <= MAX_OUTPUT_BUFFER,
    "send_variable_list's variable lists do not fit in MAX_OUTPUT_BUFFER.");

// Appends name to the space-separated list of list_length characters in out_list, which has room,
// and returns the list's new length. Writes no NUL.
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

// text's length as the precision a %.*s conversion takes, which is an int. A length past the
// largest int is cut to it, so the cast never narrows.
static int printf_precision(std::string_view text)
{
    constexpr std::size_t largest_precision = std::numeric_limits<int>::max();
    return static_cast<int>(std::min(text.size(), largest_precision));
}

// The public functions that log a caller bug.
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

// Each caller_function's name, as its log lines give it.
constexpr const char* CALLER_FUNCTION_NAMES[] = { "MSDPSetNumber", "MSDPSetString",
    "MSDPSetTable", "MSDPSetArray", "MSDPFlush", "MSDPSend", "MSDPSendPair", "MSDPSendList",
    "MXPSendTag" };

static_assert(std::size(CALLER_FUNCTION_NAMES) == static_cast<std::size_t>(caller_function::count),
    "CALLER_FUNCTION_NAMES does not name every caller_function.");

// The mistakes a caller can make in calling one of those functions.
enum class caller_bug {
    invalid_variable, // A variable outside eMSDP_NONE and eMSDP_MAX.
    wrong_kind, // A number setter given a string variable, or a string setter a number variable.
    null_text, // A null pointer where text is needed.
    too_long, // Text over the function's limit.
    count,
};

// The record slot of the bugs that concern no valid variable, which share it.
constexpr int SHARED_BUG_SLOT = eMSDP_MAX;

// The record slots per function and bug: one per variable, then SHARED_BUG_SLOT.
constexpr std::size_t BUG_SLOTS = SHARED_BUG_SLOT + 1;

// The caller bugs already logged, one bit per function, bug and slot.
static std::bitset<static_cast<std::size_t>(caller_function::count)
    * static_cast<std::size_t>(caller_bug::count) * BUG_SLOTS>
    logged_caller_bugs;

void ProtocolClearLoggedCallerBugs() { logged_caller_bugs.reset(); }

// Records that function met bug for slot, and returns whether it was the first time.
static bool is_first_caller_bug(caller_function function, caller_bug bug, int slot)
{
    const std::size_t bug_index = static_cast<std::size_t>(function)
            * static_cast<std::size_t>(caller_bug::count)
        + static_cast<std::size_t>(bug);
    const std::size_t record_index = bug_index * BUG_SLOTS + static_cast<std::size_t>(slot);
    // operator[] rather than test() and set(), which can throw; record_index is always in range.
    if (logged_caller_bugs[record_index]) {
        return false;
    }
    logged_caller_bugs[record_index] = true;
    return true;
}

// Logs bug about variable the first time function meets it for that variable. Invalid variables
// share one record per function and bug.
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

// Whether variable is valid, logging it once for function when it is not.
static bool is_valid_variable_for(caller_function function, variable_t variable)
{
    if (variable > eMSDP_NONE && variable < eMSDP_MAX) {
        return true;
    }
    report_variable_bug_once(function, caller_bug::invalid_variable, variable);
    return false;
}

// Whether variable is valid and holds text when wants_text is set, or a number when it is not,
// logging the bug once for function when it does not.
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

// Logs text, which names function and bug, the first time function meets bug.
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

// The lists LIST answers.
enum class msdp_list {
    commands, // COMMANDS: the commands the server carries out.
    lists, // LISTS: the lists LIST answers.
    sendable_variables, // SENDABLE_VARIABLES: every variable but the GUI layouts.
    reportable_variables, // REPORTABLE_VARIABLES: the same variables as SENDABLE_VARIABLES.
    reported_variables, // REPORTED_VARIABLES: the variables the client reports.
    configurable_variables, // CONFIGURABLE_VARIABLES: the variables a client may set.
    gui_variables, // GUI_VARIABLES: the GUI layouts.
    count, // How many lists there are; it names none.
};

// How many lists LIST answers.
constexpr std::size_t MSDP_LIST_COUNT = static_cast<std::size_t>(msdp_list::count);

// What the commands of one MSDP or ATCP message have asked for. The variables they ask for are
// sent once the whole message is read, each at most once, and each list is answered at most once.
struct msdp_message_requests {
    std::bitset<eMSDP_MAX> sends; // The variables SEND asked for.
    // The variables REPORT newly reported that need no character, to send at once when due.
    std::bitset<eMSDP_MAX> reports;
    std::bitset<MSDP_LIST_COUNT> lists_answered; // The lists LIST answered, indexed by msdp_list.
    int commands = 0; // The commands carried out so far.
};

static void parse_msdp(const descriptor_t* descriptor, std::string_view payload);
static void execute_msdp_pair(const descriptor_t* descriptor, std::string_view name,
    std::string_view value, msdp_message_requests& requests);

static void parse_atcp(const descriptor_t* descriptor, const char* data);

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

// Resets every colour attribute.
static const char ANSI_CLEAR[] = "\033[0;00m";

// The eight foreground colours at normal intensity.
static const char ANSI_DARK_BLACK[] = "\033[0;30m";
static const char ANSI_DARK_RED[] = "\033[0;31m";
static const char ANSI_DARK_GREEN[] = "\033[0;32m";
static const char ANSI_DARK_YELLOW[] = "\033[0;33m";
static const char ANSI_DARK_BLUE[] = "\033[0;34m";
static const char ANSI_DARK_MAGENTA[] = "\033[0;35m";
static const char ANSI_DARK_CYAN[] = "\033[0;36m";
static const char ANSI_DARK_WHITE[] = "\033[0;37m";

// The bold, brighter foreground colours; bold black shows as grey.
static const char ANSI_BOLD_BLACK[] = "\033[1;30m";
static const char ANSI_BOLD_RED[] = "\033[1;31m";
static const char ANSI_BOLD_GREEN[] = "\033[1;32m";
static const char ANSI_BOLD_YELLOW[] = "\033[1;33m";
static const char ANSI_BOLD_BLUE[] = "\033[1;34m";
static const char ANSI_BOLD_MAGENTA[] = "\033[1;35m";
static const char ANSI_BOLD_CYAN[] = "\033[1;36m";
static const char ANSI_BOLD_WHITE[] = "\033[1;37m";

// The eight background colours, which also make the foreground bold.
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

    // Check once that VARIABLE_NAME_TABLE is in variable_t order.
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
    protocol->in_subnegotiation = false;
    protocol->negotiated = false;
    protocol->renegotiate = false;
    protocol->needs_mxp_version = false;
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
    // Held from creation, so SEND and REPORT can answer it before a character enters the game.
    protocol->variables.stored_text(eMSDP_SERVER_ID).assign(MUD_NAME);

    return protocol;
}

void ProtocolDestroy(protocol_t* protocol) { delete protocol; }

// The size of a struct with no padding between its members: their sizes added, rounded up to the
// struct's alignment. The structs below assert it, so their fields stay in size order.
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

    // Nothing is reported until the client asks with REPORT.
    m_reported.reset();
    // The server's own variables start dirty so the first update in 'always' mode sends them even
    // at their default, since a client takes a stat it is never sent, such as a spell power of 0,
    // as unsupported. Client-set and GUI variables start clean.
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
    // Dirty even at its default value, for the reason the constructor gives.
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
    next_byte, // Go on to the next byte.
    stop, // Stop reading; any unread bytes are held for the next read.
    abandon, // A buffer filled: drop everything this read gathered.
};

// One ProtocolInput call's place in the client's bytes and the text gathered so far.
struct input_scan {
    const descriptor_t* descriptor; // The connection whose bytes are read.
    protocol_t* protocol; // The descriptor's protocol state, never null.
    const char* data; // The bytes held from the last read, then this read's.
    char* command_text; // The text passed on to the caller, MAX_PROTOCOL_BUFFER + 1 chars.
    char* subnegotiation; // The protocol's subnegotiation_input buffer.
    int size; // How many bytes data holds.
    int position; // The byte being read.
    int command_length; // The chars in command_text.
    int subnegotiation_length; // The chars in subnegotiation.
};

static_assert(sizeof(input_scan)
        == unpadded_size(sizeof(input_scan::descriptor) + sizeof(input_scan::protocol)
                + sizeof(input_scan::data) + sizeof(input_scan::command_text)
                + sizeof(input_scan::subnegotiation) + sizeof(input_scan::size)
                + sizeof(input_scan::position) + sizeof(input_scan::command_length)
                + sizeof(input_scan::subnegotiation_length),
            alignof(input_scan)),
    "input_scan has padding between its fields.");

// Whether the scan has more than count bytes left from its position.
static bool has_bytes_after(const input_scan& scan, int count)
{
    return (scan.position + count) < scan.size;
}

// Keeps count bytes from the scan's position for the next read, and stops the scan. count is at
// most the size of pending_input.
static input_step hold_for_next_read(input_scan& scan, int count)
{
    std::memcpy(scan.protocol->pending_input.data(), scan.data + scan.position, count);
    scan.protocol->pending_input_length = count;
    return input_step::stop;
}

// Whether the text or the subnegotiation buffer is already full.
static bool is_input_buffer_full(const input_scan& scan)
{
    return scan.command_length >= MAX_PROTOCOL_BUFFER
        || scan.subnegotiation_length >= MAX_PROTOCOL_BUFFER;
}

// Logs a read too long for a buffer so that its text is dropped, and abandons a subnegotiation
// that filled its buffer.
static input_step abandon_full_read(const input_scan& scan)
{
    report_bug("ProtocolInput: Too much incoming data to store in the buffer.");
    if (scan.subnegotiation_length >= MAX_PROTOCOL_BUFFER) {
        scan.protocol->in_subnegotiation = false;
        scan.protocol->subnegotiation_input_length = 0;
        scan.protocol->subnegotiation_input[0] = '\0';
    }
    return input_step::abandon;
}

// Whether IAC IAC, a literal 255 byte, starts at the scan's position.
static bool is_doubled_iac_at(const input_scan& scan)
{
    return scan.data[scan.position] == TELNET_IAC && has_bytes_after(scan, 1)
        && scan.data[scan.position + 1] == TELNET_IAC;
}

// Adds the 255 byte of an IAC IAC to the subnegotiation or the text, and moves onto the second IAC.
static input_step append_literal_iac(input_scan& scan)
{
    if (scan.protocol->in_subnegotiation) {
        scan.subnegotiation[scan.subnegotiation_length++] = TELNET_IAC;
    } else {
        scan.command_text[scan.command_length++] = TELNET_IAC;
    }
    ++scan.position;
    return input_step::next_byte;
}

// Ends the subnegotiation at the IAC SE at the scan's position, acting on it when it holds at
// least an option and one byte, and moves onto the SE.
static void end_subnegotiation(input_scan& scan)
{
    ++scan.position;
    scan.protocol->in_subnegotiation = false;
    scan.subnegotiation[scan.subnegotiation_length] = '\0';
    if (scan.subnegotiation_length >= 2) {
        perform_subnegotiation(scan.descriptor, scan.subnegotiation[0], &scan.subnegotiation[1],
            scan.subnegotiation_length - 1);
    }
    scan.subnegotiation_length = 0;
    scan.protocol->subnegotiation_input_length = 0;
}

// Reads a byte inside a subnegotiation: IAC SE ends it, a trailing IAC is held since it may start
// IAC SE, and any other byte is added to it.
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

// Whether the scan's position holds an ESC with fewer than three bytes after it.
static bool is_escape_in_last_three_bytes(const input_scan& scan)
{
    return scan.data[scan.position] == ANSI_ESCAPE && !has_bytes_after(scan, 3);
}

// Holds an ESC near the end of the bytes that may start an MXP line tag split across reads, with
// the bytes after it. An ESC that cannot start one is dropped.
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

// Whether an MXP line tag, ESC [ <digit> z, starts at position in data of size bytes.
static bool is_mxp_line_tag_at(const char* data, int position, int size)
{
    const bool has_three_more = (position + 3) < size;
    return data[position] == ANSI_ESCAPE && has_three_more && data[position + 1] == '['
        && ascii::is_digit(data[position + 2]) && data[position + 3] == 'z';
}

// The variables the server fills in from what it detects about the client while negotiating.
constexpr std::array<variable_t, 6> DETECTED_VARIABLES = { eMSDP_CLIENT_NAME, eMSDP_CLIENT_VERSION,
    eMSDP_ANSI_COLORS, eMSDP_XTERM_256_COLORS, eMSDP_UTF_8, eMSDP_MXP };

// Sends each detected variable that is due and has changed, so a client that reported it before
// the server detected its value is sent the detected value at once.
static void flush_detected_variables(const descriptor_t* descriptor)
{
    for (const variable_t variable : DETECTED_VARIABLES) {
        MSDPFlush(descriptor, variable);
    }
}

// Records that the client supports XTerm 256 colours.
static void enable_xterm_256(protocol_t* protocol)
{
    assert(protocol != nullptr);
    protocol->variables.set_number(eMSDP_XTERM_256_COLORS, 1);
    protocol->xterm_256_support = eYES;
}

// Records 256-colour support for a client whose first version with it is first_version; versions
// compare as strings.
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

// Acts on an MXP <VERSION> reply's tag text: records its CLIENT=, VERSION= and MXP= values, the
// 256-colour support they show, and tells the player the MXP version whenever one is known.
static void apply_mxp_version_reply(
    const descriptor_t* descriptor, protocol_t* protocol, const char* tag_text)
{
    assert(protocol != nullptr);
    char* tag_value = find_mxp_tag_value("CLIENT=", tag_text);
    if (tag_value != nullptr) {
        // Replace any earlier client name: an MXP <VERSION> reply is harder to fake.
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
            // Every Atlantis that answers <VERSION> supports 256 colours.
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

// Reads the MXP line tag at the scan's position: the tag text up to its '>', cut at
// MAX_MXP_TAG_LENGTH bytes, is acted on as a <VERSION> reply. The position is left on the '>',
// which the loop's step then passes; on the byte after a cut, which is dropped; or past the end
// of the bytes when no '>' arrives.
static input_step read_mxp_line_tag(input_scan& scan)
{
    constexpr int line_tag_length = 4;
    char tag_text[MXP_BUFFER_SIZE];
    int tag_length = 0;

    scan.position += line_tag_length;
    while (scan.position < scan.size && scan.data[scan.position] != '>'
        && tag_length < MAX_MXP_TAG_LENGTH) {
        tag_text[tag_length++] = scan.data[scan.position++];
    }
    tag_text[tag_length++] = '>';
    tag_text[tag_length] = '\0';

    apply_mxp_version_reply(scan.descriptor, scan.protocol, tag_text);
    return input_step::next_byte;
}

// Reads the telnet command whose IAC is at the scan's position. IAC SB starts a subnegotiation,
// DO, DONT, WILL and WONT are answered, and any other command is dropped. A command cut off by the
// end of the bytes is held for the next read.
static input_step read_telnet_command(input_scan& scan)
{
    if (!has_bytes_after(scan, 1)) {
        return hold_for_next_read(scan, 1);
    }

    const char command = scan.data[scan.position + 1];
    switch (command) {
    case TELNET_SB:
        ++scan.position;
        scan.protocol->in_subnegotiation = true;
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

// Reads the byte at the scan's position and any that follow it in the same sequence, leaving the
// position where the loop's step moves on from. The order of the checks decides which bytes each
// one sees.
static input_step read_input_byte(input_scan& scan)
{
    if (is_input_buffer_full(scan)) {
        return abandon_full_read(scan);
    }
    if (is_doubled_iac_at(scan)) {
        return append_literal_iac(scan);
    }
    if (scan.protocol->in_subnegotiation) {
        return read_subnegotiation_byte(scan);
    }
    if (is_escape_in_last_three_bytes(scan)) {
        return read_escape_near_end(scan);
    }
    if (is_mxp_line_tag_at(scan.data, scan.position, scan.size)) {
        return read_mxp_line_tag(scan);
    }
    if (scan.data[scan.position] == TELNET_IAC) {
        return read_telnet_command(scan);
    }
    scan.command_text[scan.command_length++] = scan.data[scan.position];
    return input_step::next_byte;
}

// Ends both buffers with a NUL, stores the length of a subnegotiation still open, and appends the
// gathered text to out_text.
static void finish_input_scan(const input_scan& scan, char* out_text)
{
    assert(out_text != nullptr);
    scan.subnegotiation[scan.subnegotiation_length] = '\0';
    scan.command_text[scan.command_length] = '\0';
    if (scan.protocol->in_subnegotiation) {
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
        report_bug("ProtocolInput: Too much incoming data to store in the buffer.");
        return;
    }

    input_scan scan { };
    scan.descriptor = descriptor;
    scan.protocol = protocol;
    scan.data = input.data();
    scan.size = static_cast<int>(input.size());
    scan.command_text = command_text;
    scan.subnegotiation = protocol->subnegotiation_input.data();
    if (protocol->in_subnegotiation) {
        scan.subnegotiation_length = protocol->subnegotiation_input_length;
    }

    // The held bytes go before this read's. The read was refused above if it was over
    // MAX_PROTOCOL_BUFFER, so both fit.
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

// The text a \t\t code writes.
constexpr std::string_view TAB_TEXT = "\t";

// An MSP sound trigger, which a \t! code writes.
constexpr std::string_view MSP_TRIGGER = "!!";

// What follows "!!" in an MSP sound trigger.
constexpr std::string_view MSP_SOUND_PREFIX = "SOUND(";

// The MXP framing written for a \t< tag's start and for the '>' that ends it.
constexpr std::string_view MXP_TAG_START = "\033[1z<";
constexpr std::string_view MXP_TAG_END = ">\033[7z";

// The MXP send link that a \t( code starts and a \t) code ends.
constexpr std::string_view LINK_START = "\033[1z<send>\033[7z";
constexpr std::string_view LINK_END = "\033[1z</send>\033[7z";

// The most characters a \t[...] code's text may hold, such as a Unicode fallback.
constexpr int MAX_BRACKET_TEXT_LENGTH = 7;

static_assert(RGB_COLOUR_CODE_LENGTH <= MAX_BRACKET_TEXT_LENGTH,
    "An RGB colour code does not fit a \\t[...] code's text.");

// The RGB code each \t<letter> colour code stands for.
struct colour_letter {
    char letter; // The letter after the tab.
    std::string_view rgb_code; // Its ColourRGB code, such as "F200".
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

// One apply_output_codes call's place in the text and the result it is writing.
struct output_scan {
    const descriptor_t* descriptor; // The connection the text is written for.
    protocol_t* protocol; // The descriptor's protocol state, never null.
    const char* text; // The text whose codes are applied.
    std::size_t text_size; // The characters of text that are read.
    std::size_t position; // The character being read.
    char* result; // apply_output_codes's result buffer, MAX_OUTPUT_BUFFER + 1 chars.
    int result_length; // The chars in result.
    bool in_mxp_tag; // Whether a \t< tag was sent, so the next '>' ends it.
    bool reached_end; // Whether a code read to the text's end or NUL, which ends the text.

    // text's character at text_position, or a NUL past text_size.
    char at(std::size_t text_position) const
    {
        if (text_position < text_size) {
            return text[text_position];
        }
        return '\0';
    }

    // The character at the position.
    char current() const
    {
        return at(position);
    }

    // The character at the position, moving the position past it.
    char take()
    {
        const char character = current();
        ++position;
        return character;
    }

    // Up to count characters from the position, fewer where text_size ends them, moving the
    // position count characters on. The characters must already have been read with at().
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

// What to do with a \t[...] code's characters past the buffer it is read into.
enum class bracket_overflow {
    skip, // Read on to the ']' without storing them.
    stop, // Stop reading on the first of them.
};

// What reading a \t[...] code's text found.
struct bracket_text {
    bool closed; // Whether the read reached the ']'.
    bool fits; // Whether every character read was stored.
};

static_assert(sizeof(bracket_text)
        == unpadded_size(sizeof(bracket_text::closed) + sizeof(bracket_text::fits),
            alignof(bracket_text)),
    "bracket_text has padding between its fields.");

// Adds text to the result, cut off once the result holds MAX_OUTPUT_BUFFER chars.
static void append_output(output_scan& scan, std::string_view text)
{
    for (std::size_t copy_index = 0;
        copy_index < text.size() && scan.result_length < MAX_OUTPUT_BUFFER; ++copy_index) {
        scan.result[scan.result_length++] = text[copy_index];
    }
}

// Formats a malformed code's message into a 256-character buffer, as std::snprintf does, and
// logs it.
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

// Reads a \t[...] code's text from the scan's position into out_text, storing at most capacity
// chars; the caller NUL-fills out_text past them. The read ends on the ']', at the end of the
// text, or, for bracket_overflow::stop, on the first character that does not fit.
static bracket_text read_bracket_text(
    output_scan& scan, char* out_text, std::size_t capacity, bracket_overflow overflow)
{
    assert(out_text != nullptr);
    // stop looks no further than one character past what fits.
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

    // skip moves past the whole text, stop only past what is stored.
    std::size_t taken_length = text_length;
    if (overflow == bracket_overflow::stop) {
        taken_length = std::min(text_length, capacity);
    }
    const std::string_view taken = scan.take_many(taken_length);
    taken.copy(out_text, capacity);
    return read;
}

// Appends the character a \t[U<code point>/<fallback>] code names, the scan on its 'U' or 'u':
// the code point's UTF-8 for a client with UTF-8 on, else the fallback. An unclosed code ends the
// text.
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

    // An unclosed code ends the text.
    scan.reached_end = !read.closed;
}

// Appends the colour a \t[F<rgb>] or \t[B<rgb>] code names, the scan on its layer letter. A
// malformed code is logged and writes nothing, and one cut off by the end of the text ends it.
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
        // An unclosed code that fits was cut off by the end of the text.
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

// Applies a \t[X<version>] code, the scan on its 'X': MXP codes are blocked until the next \t) or
// \t< unless the client's MXP version is at least version. An unclosed code ends the text.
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
        // Versions compare as strings.
        const bool mxp_version_unknown = scan.protocol->mxp_version == "Unknown";
        const bool mxp_version_too_low
            = mxp_version_unknown || scan.protocol->mxp_version.compare(version_text) < 0;
        scan.protocol->mxp_blocked = mxp_version_too_low;
    }

    // An unclosed code ends the text.
    scan.reached_end = !read.closed;
}

// Applies the \t[...] code whose '[' is at the scan's position, by the letter after it. The scan
// ends on the code's last character read; an unknown letter writes nothing, and a '[' at the end
// of the text ends it.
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

// Applies the MXP code \t(, \t) or \t<, the scan on code. Each sends its MXP only while MXP is on
// and no \t[X] code blocks it; a \t< tag that is not sent is skipped up to its '>', and one
// without a '>' ends the text. \t) and \t< end a \t[X] code's block.
static void append_mxp_code(output_scan& scan, char code)
{
    const bool mxp_allowed
        = !scan.protocol->mxp_blocked && scan.protocol->variables.number(eMSDP_MXP) != 0;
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

// Appends the colour a \t<letter> colour code stands for; a letter that names no colour writes
// nothing.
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

// Applies the code whose character after the tab is at the scan's position. An unknown character
// writes nothing, so both it and the tab are dropped; a tab at the end of the text ends it.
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

// Whether the scan's position holds the second '!' of an MSP sound trigger, "!!SOUND(" in any
// case, written in the text itself rather than by a \t! code.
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

// Ends the result with a NUL and returns it. A result that filled the buffer is logged and comes
// back empty.
static std::string_view finish_output(output_scan& scan)
{
    if (scan.result_length >= MAX_OUTPUT_BUFFER) {
        scan.result_length = 0;
        report_bug("ProtocolOutput: Too much outgoing data to store in the buffer.");
    }

    scan.result[scan.result_length] = '\0';
    return std::string_view(scan.result, static_cast<std::size_t>(scan.result_length));
}

// ProtocolOutput's work for a protocol that is not null.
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

    // A client with MSP or SOUND on would play a literal "!!SOUND(" in the text, so its second
    // '!' becomes '?'.
    const bool strips_msp_triggers
        = protocol->msp_enabled || protocol->variables.number(eMSDP_SOUND) != 0;

    // The stop flag is tested first, so the character after a stop is never read.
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

// Only TTYPE is offered here, because some clients, such as GMud, print negotiation instead of
// answering it. TTYPE's option byte is not printable; the other options, some of whose bytes are,
// are offered only once the client answers.
void ProtocolNegotiate(const descriptor_t* descriptor)
{
    confirm_negotiation(descriptor, eNEGOTIATED_TTYPE, true, true);
}

// How a send of one MSDP variable ended.
enum class send_outcome {
    sent, // The whole message was written.
    // Nothing was sent: the character in the game is in the 'off' MSDP mode, the variable needs a
    // character in the game and there is none, or the client has neither MSDP nor ATCP.
    not_ready,
    write_failed, // The write failed, so the client has none or only part of the message.
    too_long, // The message is longer than MAX_VARIABLE_LENGTH; it was logged and not sent.
};

// Whether descriptor's character is playing. At the login and account menus the descriptor may
// hold a stand-in or loaded character that is not playing, whose values are placeholders.
static bool is_in_game(const descriptor_t* descriptor)
{
    assert(descriptor != nullptr);
    return descriptor->character != nullptr && descriptor->connected == CON_PLYNG;
}

// Whether descriptor's character is in the game in 'always' mode, so every dirty variable is sent,
// reported or not.
static bool sends_every_variable(const descriptor_t* descriptor)
{
    assert(descriptor != nullptr);
    if (!is_in_game(descriptor)) {
        return false;
    }
    return msdp_mode_of(*descriptor->character) == msdp_mode::always;
}

// Sends variable's value as MSDPSend describes and says how the send ended. variable must
// satisfy MSDPIsValidVariable.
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

// Sends a dirty variable that is due for MSDPUpdate and MSDPFlush, and returns false when the write
// failed, so that MSDPUpdate sends no more variables in this call.
static bool send_dirty_variable(
    const descriptor_t* descriptor, protocol_t* protocol, variable_t variable)
{
    assert(protocol != nullptr);
    const send_outcome outcome = send_variable(descriptor, variable);
    // A value too long to send is logged once, then waits clean for a change that marks it dirty.
    if (outcome == send_outcome::sent || outcome == send_outcome::too_long) {
        protocol->variables.mark_clean(variable);
    }
    // After a failed write the variable stays dirty, to be sent again. A socket that took part of
    // the message before failing leaves the client inside an unfinished subnegotiation, which
    // resending does not repair.
    return outcome != send_outcome::write_failed;
}

// Whether variable is dirty and due to be sent: the client reports it, or sends_unreported says
// the character is in the game in 'always' mode.
static bool is_due(const protocol_t* protocol, variable_t variable, bool sends_unreported)
{
    assert(protocol != nullptr);
    if (!protocol->variables.is_dirty(variable)) {
        return false;
    }

    return sends_unreported || protocol->variables.is_reported(variable);
}

// Records the MSDP mode this update serves descriptor's character in and returns whether it is
// 'always'. A switch into 'always' since the last update marks every variable the server fills in
// itself dirty, for a full snapshot; the connection's first update in the game is no switch, since
// ProtocolCreate's dirty variables already are one, and the room the game sent on entering is not
// sent again. A client with neither MSDP nor ATCP is served nothing, so the served mode is kept.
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

// The pulses a character spends in the game before the 'standard' mode hint is weighed.
constexpr int NOTHING_REPORTED_HINT_PULSES = NOTHING_REPORTED_HINT_SECONDS * TICS_PER_SECOND;

// What a player in 'standard' mode is told when its client agreed to MSDP but asked for no data.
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
    }
}

void MSDPNoteInGamePulse(const descriptor_t* descriptor)
{
    protocol_t* protocol = protocol_of(descriptor);
    if (protocol == nullptr || !is_in_game(descriptor) || IS_NPC(descriptor->character)) {
        return;
    }

    // The hint comes at most once per connection.
    if (protocol->told_nothing_asked) {
        return;
    }

    // A switch into 'standard' since the last update starts the delay again.
    const bool is_standard = msdp_mode_of(*descriptor->character) == msdp_mode::standard;
    const bool was_served_standard = protocol->served_mode == msdp_mode::standard;
    if (is_standard && protocol->served_mode.has_value() && !was_served_standard) {
        protocol->in_game_updates = 0;
    }

    // It is weighed once per game entry or switch, when the count reaches the delay.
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

    // The limit as std::size_t, so the length checks need no sign conversion.
    constexpr std::size_t buffer_limit = MAX_VARIABLE_LENGTH;
    const std::size_t name_length = name.size();
    const std::size_t required_length = name_length + value_length + MSDP_FRAMING_LENGTH;

    if (required_length >= buffer_limit) {
        if (required_length - value_length < buffer_limit) {
            std::snprintf(msdp_text, sizeof(msdp_text),
                "MSDPSendPair: %.*s %zu bytes (exceeds MAX_VARIABLE_LENGTH of %d).",
                printf_precision(name), name.data(), required_length, MAX_VARIABLE_LENGTH);
        } else {
            // The name alone is too long.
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

    // Empty when the client has neither MSDP nor ATCP, or the message was too long.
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

    // The limit as std::size_t, so the length checks need no sign conversion.
    constexpr std::size_t buffer_limit = MAX_VARIABLE_LENGTH;
    const std::size_t name_length = name.size();
    const std::size_t required_length = name_length + value_length + MSDP_FRAMING_LENGTH;

    if (required_length >= buffer_limit) {
        if (required_length - value_length < buffer_limit) {
            std::snprintf(msdp_text, sizeof(msdp_text),
                "MSDPSendList: %.*s %zu bytes (exceeds MAX_VARIABLE_LENGTH of %d).",
                printf_precision(name), name.data(), required_length, MAX_VARIABLE_LENGTH);
        } else {
            // The name alone is too long.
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
        // An empty list is an array with no element.
        if (value_length != 0) {
            msdp_text[prefix_length] = static_cast<char>(MSDP_VAL);
            ++prefix_length;
        }
        char* const value_end = msdp_write_sanitized(value, msdp_text + prefix_length);
        const std::size_t room_left
            = sizeof(msdp_text) - static_cast<std::size_t>(value_end - msdp_text);
        std::snprintf(value_end, room_left, "%c%c%c", MSDP_ARRAY_CLOSE, IAC, SE);

        // Each space separates two array values.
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

    // Empty when the client has neither MSDP nor ATCP, or the message was too long.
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

// Whether byte may appear in an MSDP value: every byte but NUL, the six MSDP marker bytes and IAC.
static constexpr bool is_allowed_in_msdp_value(unsigned char byte)
{
    const bool is_marker = byte >= MSDP_VAR && byte <= MSDP_ARRAY_CLOSE;
    return byte != '\0' && !is_marker && byte != IAC;
}

// The length of value's first run of bytes allowed in an MSDP value: the position of its first
// forbidden byte, or its size when it has none.
static std::size_t allowed_run_length(std::string_view value)
{
    const std::string_view::const_iterator forbidden
        = std::find_if(value.begin(), value.end(), [](char character) -> bool {
              return !is_allowed_in_msdp_value(static_cast<unsigned char>(character));
          });
    return static_cast<std::size_t>(forbidden - value.begin());
}

// Removes remaining's first run of allowed bytes and the forbidden byte after it, if any, and
// returns the run.
static std::string_view take_allowed_run(std::string_view& remaining)
{
    const std::size_t run_length = allowed_run_length(remaining);
    const std::string_view run = remaining.substr(0, run_length);
    remaining.remove_prefix(std::min(run_length + 1, remaining.size()));
    return run;
}

// The length of the MSDPSanitizeValue text for value.
static std::size_t msdp_sanitized_length(std::string_view value)
{
    std::size_t length = 0;
    while (!value.empty()) {
        length += take_allowed_run(value).size();
    }
    return length;
}

// Writes the MSDPSanitizeValue text for value to out_text, which is never null and has room for
// msdp_sanitized_length(value) characters, and returns the end of what it wrote. Writes no
// terminating NUL.
static char* msdp_write_sanitized(std::string_view value, char* out_text)
{
    assert(out_text != nullptr);
    while (!value.empty()) {
        const std::string_view run = take_allowed_run(value);
        out_text = std::copy(run.begin(), run.end(), out_text);
    }
    return out_text;
}

// Whether stored is exactly the MSDPSanitizeValue text for value, compared without building it.
static bool equals_sanitized(std::string_view stored, std::string_view value)
{
    while (!value.empty()) {
        const std::string_view run = take_allowed_run(value);
        // A stored text shorter than the run gives a shorter substring, which mismatches.
        if (stored.substr(0, run.size()) != run) {
            return false;
        }
        stored.remove_prefix(run.size());
    }
    return stored.empty();
}

// The bytes msdp_set_wrapped puts around a payload: its open and close markers.
constexpr std::size_t MSDP_WRAPPER_LENGTH = 2;

// Whether stored is exactly open_marker, then payload, then close_marker.
static bool equals_wrapped(
    std::string_view stored, char open_marker, std::string_view payload, char close_marker)
{
    if (stored.size() != payload.size() + MSDP_WRAPPER_LENGTH) {
        return false;
    }
    return stored.front() == open_marker && stored.substr(1, payload.size()) == payload
        && stored.back() == close_marker;
}

// Stores open_marker, payload and close_marker as the string variable's value and marks it dirty,
// unless that is its value already. Returns whether the value changed. The value is written into
// the stored string, which allocates only when it outgrows its capacity. payload must not point
// into the stored string.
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

// Stores value, without the bytes MSDP forbids in a value, as a string variable's value, and marks
// the variable dirty if that changed it. The value is written into the stored string, which
// allocates only when it outgrows its capacity, so value must not point into it.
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
        // An empty value is stored empty, without the markers.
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
    // An empty value is an array with no element, so it keeps its markers too.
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

    protocol_t* protocol = protocol_of(descriptor);
    if (protocol != nullptr) {
        if (protocol->variables.number(eMSDP_MXP) != 0) {
            char tag_text[MXP_BUFFER_SIZE];
            std::snprintf(tag_text, sizeof(tag_text), "\033[1z%.*s\033[7z\r\n",
                printf_precision(tag), tag.data());
            send_to_client(descriptor, tag_text);
        } else if (protocol->renegotiate) {
            // A client that connects automatically, such as MUSHclient, can miss the first
            // offers, so make them again now that the character has connected, except TTYPE.
            for (int option_index = eNEGOTIATED_TTYPE + 1; option_index < eNEGOTIATED_MAX;
                ++option_index) {
                protocol->option_states[option_index] = false;
                confirm_negotiation(
                    descriptor, static_cast<negotiated_t>(option_index), true, true);
            }

            protocol->renegotiate = false;
            protocol->needs_mxp_version = true;
            negotiate(descriptor);
        }
    }
}

std::string_view ColourRGB(const descriptor_t* descriptor, const char* rgb_code)
{
    if (rgb_code == nullptr) {
        // An empty code is invalid, as a null one is.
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

    // Up to the first NUL, so a code point whose encoding is a NUL byte gives an empty view.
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

// Once the client has answered TTYPE, asks for its terminal type if it agreed to TTYPE, and
// offers the other options.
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

// Which side of the connection performs a telnet option.
enum class option_side {
    server, // The client answers DO or DONT: ECHO, MSDP, MSSP, MCCP, MSP, EOR, SGA.
    client, // The client answers WILL or WONT: TTYPE, NAWS, CHARSET, ATCP.
};

// What the client's command means for an option performed by one side.
enum class option_answer {
    accept, // DO for a server option, WILL for a client option.
    decline, // DONT for a server option, WONT for a client option.
    refuse, // WILL for a server option or DO for a client option: an offer from the wrong side.
    none, // WONT for a server option, DONT for a client option, or another command.
};

// What command means for an option performed by side.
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

// Answers command for an option performed by side, whose state is negotiated and whose flag is
// enabled, and returns what command meant. Confirms an accept, confirms a decline and clears
// enabled, and refuses an offer from the wrong side with DONT or WONT. Setting enabled on an
// accept is left to the caller.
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

// answer_option for an option that needs nothing more: an accept sets enabled.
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

// Offers the other options the first time the client answers TTYPE, and marks the connection
// for renegotiation, which a NAWS answer cancels.
static void start_negotiation_once(const descriptor_t* descriptor)
{
    assert(descriptor != nullptr);
    assert(descriptor->pProtocol != nullptr);
    protocol_t* protocol = descriptor->pProtocol;
    if (!protocol->negotiated) {
        protocol->negotiated = true;
        negotiate(descriptor);
        protocol->renegotiate = true;
    }
}

// Answers command for TTYPE, which the client performs.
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
        // A WONT still shows the client answers negotiation, so offer the other options;
        // negotiate does not ask for the terminal type.
        start_negotiation_once(descriptor);
    }
}

// Answers command for NAWS, which the client performs.
static void answer_naws(const descriptor_t* descriptor, char command, char option)
{
    assert(descriptor != nullptr);
    assert(descriptor->pProtocol != nullptr);
    protocol_t* protocol = descriptor->pProtocol;
    const option_answer answer = answer_plain_option(descriptor, command, option,
        option_side::client, eNEGOTIATED_NAWS, protocol->naws_enabled);
    if (answer == option_answer::accept || answer == option_answer::decline) {
        // The client answers negotiation, so it needs no renegotiation.
        protocol->renegotiate = false;
    }
}

// Answers command for CHARSET, which the client performs, offering ISO-8859-1 on the first
// accept.
static void answer_charset(const descriptor_t* descriptor, char command, char option)
{
    assert(descriptor != nullptr);
    assert(descriptor->pProtocol != nullptr);
    protocol_t* protocol = descriptor->pProtocol;
    const option_answer answer = answer_option(descriptor, command, option, option_side::client,
        eNEGOTIATED_CHARSET, protocol->charset_enabled);
    if (answer == option_answer::accept && !protocol->charset_enabled) {
        // Offer ISO-8859-1, because every byte the server sends is latin-1; it never encodes
        // UTF-8.
        static constexpr char charset_latin1[] = { TELNET_IAC, TELNET_SB, TELOPT_CHARSET, 1, ' ',
            'I', 'S', 'O', '-', '8', '8', '5', '9', '-', '1', TELNET_IAC, TELNET_SE, '\0' };
        send_to_client(descriptor, charset_latin1);
        protocol->charset_enabled = true;
    }
}

// Records that the client turned MSDP or ATCP on, when turned_on is set, or off. Once an update
// has served the character in the game, the served mode becomes off, so the next update in
// 'always' mode sends a snapshot. Turning one on marks every reported variable dirty, so the next
// update sends the reported values again.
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

// Answers command for MSDP, which the server performs: a DO turns MSDP on and a DONT turns it off,
// each noted as note_msdp_carrier_change describes. Nothing is sent beyond the reply. Reports
// survive a DONT, and values that changed while MSDP was off are still dirty.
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

// Answers command for MSSP, which the server performs, sending the status message on the first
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

// Answers command for ATCP, which the client performs; turning it on or off is noted as
// note_msdp_carrier_change describes. Nothing is sent beyond the reply. ATCP carries the MSDP
// variables only while MSDP is off, which each send and read checks.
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

// Turns MXP on: tells the client, locks secure mode and asks for the client's MXP version when
// renegotiation wants it.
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
    flush_detected_variables(descriptor);

    if (protocol->needs_mxp_version) {
        MXPSendTag(descriptor, "<VERSION>");
    }
}

// Answers command for MXP, which either side may perform: WILL answers the server's DO MXP
// (eNEGOTIATED_MXP) and DO its WILL MXP (eNEGOTIATED_MXP2). Nothing is refused.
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
            // The MXP standard does not say whether the server sends DO MXP or WILL MXP, and
            // clients differ, so a WONT to DO MXP brings an offer of WILL MXP.
            confirm_negotiation(descriptor, eNEGOTIATED_MXP2, true, true);
        } else {
            // A WONT once MXP is on switches it off.
            protocol->mxp_enabled = false;
        }
    } else if (command == TELNET_DONT) {
        confirm_negotiation(descriptor, eNEGOTIATED_MXP2, false, protocol->mxp_enabled);
        protocol->mxp_enabled = false;
    }
}

// Refuses a WILL or DO for an option the server does not know; other commands need nothing.
static void refuse_unknown_option(const descriptor_t* descriptor, char command, char option)
{
    if (command == TELNET_WILL) {
        send_negotiation_sequence(descriptor, TELNET_DONT, option);
    } else if (command == TELNET_DO) {
        send_negotiation_sequence(descriptor, TELNET_WONT, option);
    }
}

// Answers the client's WILL, WONT, DO or DONT for option and records the result. A WILL or DO
// that would have the wrong side perform an option, such as DO TTYPE, is refused, as is any WILL
// or DO for an unknown option.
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
        // A DO means the client wants no IAC GA after prompts.
        answer_plain_option(descriptor, command, option, option_side::server, eNEGOTIATED_SGA,
            protocol->sga_enabled);
        break;
    default:
        refuse_unknown_option(descriptor, command, option);
        break;
    }
}

// The most characters of a client's TTYPE name the server keeps.
constexpr int MAX_CLIENT_NAME_LENGTH = 64;

// Copies the printable ASCII name after a TTYPE subnegotiation's IS byte into out_name, cut to
// MAX_CLIENT_NAME_LENGTH characters and NUL-terminated, and returns its length. Other bytes are
// skipped.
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

// Stores client_name, name_length characters, as CLIENT_NAME if it is the first TTYPE, and
// returns whether asking for more TTYPEs must stop.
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

    // Cycling TTYPE locks up Windows telnet, whose first name is "ANSI"; no client worth cycling
    // sends that first.
    return std::strcmp(client_name, "ANSI") == 0;
}

// Asks for the next TTYPE until a name repeats: an RFC 1091 client repeats its last name to end
// the list, and another may start the list again from the client name. For a name that does not
// repeat, records it as the last TTYPE, records 256-colour support when the text after its first
// '-' is "-256color", and sends the request unless stop_cyclic_ttype is set.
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

    // Assigned into the stored string once there is one, reusing its buffer.
    protocol->last_ttype = client_name;

    const bool names_xterm_256
        = type_suffix != nullptr && ascii::equals_ignoring_case(type_suffix, "-256color");
    if (names_xterm_256) {
        // TinTin++, WinTin++ and BlowTorch show 256-colour support this way.
        enable_xterm_256(protocol);
    }

    if (!stop_cyclic_ttype) {
        send_to_client(descriptor, ttype_request);
    }
}

// Records the colours and character set an MTTS bit field after mtts_prefix_length characters
// of client_name claims.
static void apply_mtts_capabilities(
    protocol_t* protocol, const char* client_name, std::size_t mtts_prefix_length)
{
    assert(protocol != nullptr);
    assert(client_name != nullptr);
    // The MTTS capability bits the server reads.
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

// Splits a client_name made of a name_length-character name, a one-character separator and a
// version into CLIENT_NAME and CLIENT_VERSION, cutting client_name to the name, and returns
// whether it had a version. A client_name with no version is left alone.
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

// Whether client_name is a client some of whose versions support XTerm 256 colours.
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

// Records the colour support a TTYPE's client_name shows, and for Mudlet and DecafMUD the name
// and version it carries, which may cut client_name to the name.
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
        // Mudlet beta 15 and later support 256 colours, but every Mudlet before 1.1 reports
        // version 1.0.
        protocol->xterm_256_support = eSOMETIMES;

        constexpr std::size_t mudlet_name_length = std::char_traits<char>::length(mudlet_name);
        if (split_client_version(protocol, client_name, mudlet_name_length)) {
            // Mudlet 1.1 and later support 256 colours.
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

// Acts on one TTYPE subnegotiation's data: records the client name it carries, asks for the
// next one, and records what the name shows the client supports.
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

// The bytes a NAWS report carries: the width, then the height, each as two bytes.
constexpr int NAWS_REPORT_LENGTH = 4;

// Records the window size a NAWS subnegotiation's size bytes of data carry: the width, then the
// height, each as two bytes, high byte first. A report shorter than NAWS_REPORT_LENGTH leaves the
// size as it was.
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

// Acts on one complete subnegotiation for option. data is its NUL-terminated payload, size bytes
// long.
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
        // ISO-8859-1 is the only charset offered, and the server sends latin-1 whatever the
        // client answers, so the answer changes nothing.
        break;

    case static_cast<char>(TELOPT_MSDP):
        if (protocol->msdp_enabled) {
            const std::string_view payload(data, static_cast<std::size_t>(size));
            parse_msdp(descriptor, payload);
        }
        break;

    case static_cast<char>(TELOPT_ATCP):
        // A client with MSDP on speaks MSDP only.
        if (protocol->atcp_enabled && !protocol->msdp_enabled) {
            parse_atcp(descriptor, data);
        }
        break;

    default:
        break;
    }
}

static void send_negotiation_sequence(const descriptor_t* descriptor, char command, char option)
{
    // Sent with its length, since an option byte can be 0 (BINARY).
    const char sequence[] = { TELNET_IAC, command, option };

    send_to_client(descriptor, std::string_view(sequence, sizeof(sequence)));
}

// Records will_do as option's state and returns whether the state changed. When it changed and
// send_reply is set, sends the offer or answer: DO or DONT for an option the client performs,
// WILL or WONT for one the server performs. MCCP is never sent.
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
                // DO and DONT answer for an option the client performs; WILL and WONT for one
                // the server performs.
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

// Whether byte is an MSDP marker, MSDP_VAR to MSDP_ARRAY_CLOSE.
static constexpr bool is_msdp_marker(char byte)
{
    return byte >= MSDP_VAR && byte <= MSDP_ARRAY_CLOSE;
}

// The bytes of payload from in_out_position to the next MSDP marker or the payload's end, cut to
// MAX_MSDP_SIZE. Moves in_out_position to that marker or end.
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

// The position just past the MSDP table that opens at position in payload, nested tables
// included, or the payload's end when the table never closes.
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

// Sends the variables requests asks for, in variable order: each one SEND asked for as MSDPSend
// does, and each one REPORT newly reported that needs no character as MSDPFlush does. A variable
// both sent and reported is sent once, by SEND.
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

// Passes each value in an MSDP payload to execute_msdp_pair with the name before it, then sends
// the variables the payload asked for, each at most once. A value that is an array passes each
// element; a value that is a table is skipped whole. Names and values are cut to MAX_MSDP_SIZE
// bytes.
static void parse_msdp(const descriptor_t* descriptor, std::string_view payload)
{
    msdp_message_requests requests;
    // The name the values that follow belong to; empty until an MSDP_VAR names one.
    std::string_view name;
    std::size_t position = 0;

    // A value ends at the next marker of any kind, so each array element is a value of its own.
    // A byte outside a name or value, such as an array's open and close markers, is skipped.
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

// Whether no two variable names in VARIABLE_NAME_TABLE are equal, ignoring case.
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

// Another name a client may use for a variable, and the variable it means.
struct variable_alias_t {
    std::string_view name; // The name the client sends.
    variable_t variable; // The variable that name sets, sends or reports.
};

// Other names find_variable accepts for variables; LIST shows only VARIABLE_NAME_TABLE's names.
// Some older clients and web proxies send CLIENT_ID.
static constexpr std::array<variable_alias_t, 1> VARIABLE_ALIASES = { {
    { "CLIENT_ID", eMSDP_CLIENT_NAME },
} };

// Whether no alias in VARIABLE_ALIASES equals a name in VARIABLE_NAME_TABLE, ignoring case.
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

// The variable whose name or alias is name, ignoring case, or eMSDP_NONE.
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

// Carries out SEND: asks in requests for the variable named variable_name to be sent, if there is
// one, and then records that the client has asked for data.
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

// Whether LIST REPORTABLE_VARIABLES and LIST SENDABLE_VARIABLES name the variable at
// variable_index: every variable but the GUI layouts.
static bool is_listed_as_sendable(int variable_index)
{
    return !VARIABLE_NAME_TABLE[variable_index].gui;
}

// Whether a REPORT of name asks for every variable LIST REPORTABLE_VARIABLES names: the name is
// REPORTABLE_VARIABLES or ALL.
static bool names_every_reportable_variable(std::string_view name)
{
    if (ascii::equals_ignoring_case(name, "ALL")) {
        return true;
    }
    return ascii::equals_ignoring_case(name, "REPORTABLE_VARIABLES");
}

// Marks variable reported and due to be sent, even when it is already reported: a client that
// reloads its scripts reports again to get the current values. A variable that needs no character
// is asked for in requests, to send at once when it can be sent; any other waits for the next
// update.
static void report_variable(
    const descriptor_t* descriptor, variable_t variable, msdp_message_requests& requests)
{
    assert(descriptor != nullptr);
    assert(descriptor->pProtocol != nullptr);
    descriptor->pProtocol->variables.report(variable);
    // A character's value is left to the next update, which refreshes it from the character first.
    if (VARIABLE_NAME_TABLE[variable].needs_no_character) {
        requests.reports.set(variable);
    }
}

// Carries out REPORT: reports the variable named variable_name, if there is one, and then records
// that the client has asked for data. The name REPORTABLE_VARIABLES, or ALL, reports every
// variable LIST REPORTABLE_VARIABLES names.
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

// What a player in 'always' mode is told, once per connection, when its client sends UNREPORT or
// RESET.
constexpr char UNREPORT_IGNORED_NOTICE[]
    = "Your MUD client asked to stop receiving some MSDP data, but 'set msdp always' sends "
      "everything. Type 'set msdp standard' to let your client choose.\r\n";

// Tells descriptor's player, once per connection, that its client's UNREPORT or RESET changes
// nothing in 'always' mode.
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

// Carries out UNREPORT: stops reporting the variable named variable_name, if there is one. For a
// character in the game in 'always' mode the variable is still sent, with its dirty flag kept, and
// the player is told once per connection; the variable stays unreported for 'standard' mode.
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

// Carries out RESET: stops reporting every reported variable when list_name is
// REPORTABLE_VARIABLES, REPORTED_VARIABLES or VARIABLES. As with UNREPORT, for a character in the
// game in 'always' mode the variables are still sent, with their dirty flags kept, and the player
// is told once per connection.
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

// Sends, as the list list_name, the space-separated names of the variables for whose index
// includes returns true.
template <typename Includes>
static void send_variable_list(
    const descriptor_t* descriptor, std::string_view list_name, Includes includes)
{
    char name_list[MAX_OUTPUT_BUFFER];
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

// The name of each list LIST answers, indexed by msdp_list.
constexpr std::array<std::string_view, MSDP_LIST_COUNT> MSDP_LIST_NAMES = { "COMMANDS", "LISTS",
    "SENDABLE_VARIABLES", "REPORTABLE_VARIABLES", "REPORTED_VARIABLES", "CONFIGURABLE_VARIABLES",
    "GUI_VARIABLES" };

// The list list_name names, in any case, or msdp_list::count when it names none.
static msdp_list find_msdp_list(std::string_view list_name)
{
    for (std::size_t list_index = 0; list_index < MSDP_LIST_COUNT; ++list_index) {
        if (ascii::equals_ignoring_case(list_name, MSDP_LIST_NAMES[list_index])) {
            return static_cast<msdp_list>(list_index);
        }
    }
    return msdp_list::count;
}

// Sends list, which the client asked for as list_name.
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
        send_variable_list(descriptor, "CONFIGURABLE_VARIABLES", [](int variable_index) -> bool {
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

// Carries out LIST: sends the list list_name names, unless requests shows this message has already
// answered it. An unknown list sends nothing.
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

// Stores the printable bytes of value, cut to description's maximum, as variable's text when
// there are at least its minimum of them and the variable may still be written.
static void set_configurable_text(msdp_variables_t& variables, variable_t variable,
    const variable_name_t& description, std::string_view value)
{
    // A write-once variable, such as the client name, is set only while it is "Unknown": a
    // client may name itself but not replace a name already found.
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
        // stored_length counts the NUL.
        const std::size_t text_length = static_cast<std::size_t>(stored_length) - 1;
        stored.assign(stored_text, text_length);
    }
}

// Stores value, after any leading spaces, as variable's number when it is all digits and within
// description's minimum and maximum.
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

    // A number too large for an int is out of every variable's range.
    int number = 0;
    const std::from_chars_result parsed
        = std::from_chars(digits.data(), digits.data() + digits.size(), number);
    const bool in_range = parsed.ec == std::errc() && number >= description.minimum
        && number <= description.maximum;
    if (in_range) {
        variables.stored_number(variable) = number;
    }
}

// Sets the configurable variable named variable_name, if there is one, from value.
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

// Logs, once per connection, that a message from descriptor's client carried more commands than
// MAX_MSDP_COMMANDS_PER_MESSAGE.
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

// Carries out a client's MSDP command (SEND, REPORT, RESET, UNREPORT or LIST), or sets a
// configurable variable, as one of the commands of the message requests belongs to. An empty name
// or value does nothing; so does every command past MAX_MSDP_COMMANDS_PER_MESSAGE in one message,
// which is logged once per connection.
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
        // Otherwise name may be a configurable variable.
        set_configurable_variable(descriptor, name, value);
    }
}

// Passes each value in an ATCP payload to execute_msdp_pair with the name before it, then sends
// the variables the payload asked for, each at most once: '@' starts the name and a space the
// value. Names and values are cut to MAX_MSDP_SIZE characters.
static void parse_atcp(const descriptor_t* descriptor, const char* data)
{
    assert(data != nullptr);
    msdp_message_requests requests;
    char pair_parts[MSDP_PAIR_PARTS][MAX_MSDP_SIZE + 1] = { { '\0' }, { '\0' } };
    char* write_position = nullptr;
    char* part_start = nullptr;

    while (*data != '\0') {
        switch (*data) {
        case '@':
            part_start = pair_parts[0];
            write_position = part_start;
            data++;
            break;
        case ' ':
            part_start = pair_parts[1];
            write_position = part_start;
            data++;
            break;
        default:
            if (write_position != nullptr && write_position - part_start < MAX_MSDP_SIZE) {
                *write_position++ = *data;
                *write_position = '\0';
            }

            ++data;
            if (*data != '\0') {
                continue;
            }
        }

        execute_msdp_pair(
            descriptor, pair_parts[MSDP_VAR - 1], pair_parts[MSDP_VAL - 1], requests);
        pair_parts[MSDP_VAL - 1][0] = '\0';
    }

    send_requested_variables(descriptor, requests);
}

// Sends the MSSP status message.
static void send_mssp(const descriptor_t* descriptor)
{
    // IAC SB MSSP, and the room kept for IAC SE and the NUL.
    constexpr int mssp_header_length = 3;
    constexpr int mssp_trailer_room = 4;
    constexpr int pair_buffer_size = 128;
    char mssp_text[MAX_MSSP_BUFFER];
    char pair_text[pair_buffer_size];
    int mssp_length = mssp_header_length;

    // Names and values follow the MSSP specification, http://tintin.sourceforge.net/mssp/;
    // crawlers reject the data when one is misspelt.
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

        // A pair that does not fit is left out.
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

// The value after tag, such as "VERSION=", in text: letters, digits and dots, perhaps quoted. It
// is in a static buffer that the next call overwrites. Returns nullptr when tag is absent, or
// when its value runs to the end of text or reaches 60 characters.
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

// The ANSI colour nearest to the red, green and blue digits, each 0 to 5: the background colour
// when background is set, otherwise the bold or normal foreground colour.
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
        // Blue is the largest.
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

// The xterm 256-colour escape code for the red, green and blue digits, each 0 to 5, in a static
// buffer that the next call overwrites.
static const char* get_xterm_colour(bool background, int red, int green, int blue)
{
    static char escape_code[16];
    int xterm_colour_index = 16 + (red * 36) + (green * 6) + blue;
    std::snprintf(escape_code, sizeof(escape_code), "\033[%c8;5;%c%c%cm",
        '3' + background, // 3 sets the foreground, 4 the background.
        '0' + (xterm_colour_index / 100), // The palette index's hundreds,
        '0' + ((xterm_colour_index % 100) / 10), // tens
        '0' + (xterm_colour_index % 10)); // and units.
    return escape_code;
}

// Whether rgb_code starts with a colour code: 'F' or 'B' in either case, then three digits from
// 0 to 5. Characters after the fourth are ignored.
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

// Whether every character of text is a decimal digit; true for an empty string.
static bool is_all_digits(std::string_view text)
{
    return std::all_of(text.begin(), text.end(), ascii::is_digit);
}
