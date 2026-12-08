// Protocol snippet by KaVir.  Released into the public domain in February 2011.
//
// In case this is not legally possible:
//
// The copyright holder grants any entity the right to use this work for any
// purpose, without any conditions, unless such conditions are required by law.

// The MSDP support here is based on the MUD Server Data Protocol specification:
// https://tintin.mudhalla.net/protocols/msdp/

#ifndef PROTOCOL_H
#define PROTOCOL_H

#include <array>
#include <bitset>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

#include "msdp_mode.h"

// The server's name, sent as MSDP SERVER_ID and MSSP NAME.
inline constexpr char MUD_NAME[] = "Return of the Shadow";

struct descriptor_data;
// Connection handle whose pProtocol member holds the per-connection protocol state.
using descriptor_t = descriptor_data;

// Version of this protocol implementation, reported via MSDP (SNIPPET_VERSION).
inline constexpr int SNIPPET_VERSION = 8;

// Byte limit for ProtocolInput reads, plain-text output, and subnegotiations (option byte
// included; reaching this limit drops the subnegotiation).
inline constexpr int MAX_PROTOCOL_BUFFER = 2048;
// Max bytes discarded after an oversized subnegotiation before ProtocolInput resumes normal text.
inline constexpr int MAX_DISCARDED_INPUT_LENGTH = 4 * MAX_PROTOCOL_BUFFER;
// Capacity of protocol_t::pending_input (ProtocolInput buffers at most 3 trailing bytes).
inline constexpr int PENDING_INPUT_CAPACITY = 4;
// Buffer limit (bytes) for an outbound MSDP or ATCP message, including framing (messages reaching
// this size are logged and dropped).
inline constexpr int MAX_VARIABLE_LENGTH = 4096;
// Buffer limit (bytes) for ProtocolOutput's result (output reaching this size is dropped).
inline constexpr int MAX_OUTPUT_BUFFER = 8192;
// Buffer size for the outbound MSSP status message.
inline constexpr int MAX_MSSP_BUFFER = 4096;

// Telnet subnegotiation command bytes: SEND requests a value (e.g., TTYPE SEND), and ACCEPTED
// acknowledges a CHARSET offer.
inline constexpr int SEND = 1;
inline constexpr int ACCEPTED = 2;

// Telnet option codes for MUD protocols.
inline constexpr int TELOPT_CHARSET = 42;
inline constexpr int TELOPT_MSDP = 69;
inline constexpr int TELOPT_MSSP = 70;
inline constexpr int TELOPT_MCCP = 86; // MCCP v2.
inline constexpr int TELOPT_MSP = 90;
inline constexpr int TELOPT_MXP = 91;
inline constexpr int TELOPT_ATCP = 200;

// MSDP wire framing bytes: VAR precedes a name, VAL precedes a value, and OPEN/CLOSE delimit
// nested tables and arrays.
inline constexpr int MSDP_VAR = 1;
inline constexpr int MSDP_VAL = 2;
inline constexpr int MSDP_TABLE_OPEN = 3;
inline constexpr int MSDP_TABLE_CLOSE = 4;
inline constexpr int MSDP_ARRAY_OPEN = 5;
inline constexpr int MSDP_ARRAY_CLOSE = 6;
// Max length kept for a client-sent MSDP or ATCP variable name or value; excess bytes are dropped.
inline constexpr int MAX_MSDP_SIZE = 100;

// MSSP wire framing bytes, preceding each variable name and value.
inline constexpr int MSSP_VAR = 1;
inline constexpr int MSSP_VAL = 2;

// Telnet options tracked in protocol_t::option_states. MXP has two entries because clients differ
// on whether the server should offer DO MXP or WILL MXP.
enum negotiated_t {
    eNEGOTIATED_TTYPE,
    eNEGOTIATED_ECHO,
    eNEGOTIATED_NAWS,
    eNEGOTIATED_CHARSET,
    eNEGOTIATED_MSDP,
    eNEGOTIATED_MSSP,
    eNEGOTIATED_ATCP,
    eNEGOTIATED_MSP,
    eNEGOTIATED_MXP, // Offered as DO MXP.
    eNEGOTIATED_MXP2, // Offered as WILL MXP (fallback after WONT MXP, or reply to DO MXP).
    eNEGOTIATED_MCCP, // Tracked only; the server never offers or enables compression.
    eNEGOTIATED_EOR,
    eNEGOTIATED_SGA,

    eNEGOTIATED_MAX // Sentinel count of tracked options.
};

// Known level of client support for an optional feature (such as 256 colours).
enum support_t {
    eUNKNOWN, // Not yet determined.
    eNO, // Client does not support the feature.
    eSOMETIMES, // Supported in some versions, and the client's version is unknown or ambiguous.
    eYES // Client supports the feature.
};

// All MSDP variables. Wire names match the enumerator without the eMSDP_ prefix.
// Keep in lockstep with VARIABLE_NAME_TABLE in protocol.cpp.
enum variable_t {
    eMSDP_NONE = -1, // Invalid/unset sentinel.

    // General server and connection info.
    eMSDP_CHARACTER_NAME,
    eMSDP_SERVER_ID,
    eMSDP_SERVER_TIME,
    eMSDP_SNIPPET_VERSION,

    // Character stats and status.
    eMSDP_ALIGNMENT,
    eMSDP_EXPERIENCE,
    eMSDP_EXPERIENCE_MAX,
    eMSDP_EXPERIENCE_TNL,
    eMSDP_EXPERIENCE_TNL_MAX,
    eMSDP_HEALTH,
    eMSDP_HEALTH_MAX,
    eMSDP_LEVEL,
    eMSDP_RACE,
    eMSDP_CLASS,
    eMSDP_MANA,
    eMSDP_MANA_MAX,
    eMSDP_WIMPY,
    eMSDP_PRACTICE,
    eMSDP_MONEY,
    eMSDP_MOVEMENT,
    eMSDP_MOVEMENT_MAX,
    eMSDP_SPIRIT,
    eMSDP_STR,
    eMSDP_INT,
    eMSDP_WILL,
    eMSDP_DEX,
    eMSDP_CON,
    eMSDP_LEA,
    eMSDP_STR_PERM,
    eMSDP_INT_PERM,
    eMSDP_WIL_PERM,
    eMSDP_DEX_PERM,
    eMSDP_CON_PERM,
    eMSDP_LEA_PERM,
    eMSDP_SPELL_SAVE,
    eMSDP_SPELL_PEN,
    eMSDP_SPELL_POWER,
    eMSDP_ARMOUR_ABS,
    eMSDP_OFFENSIVE_BONUS,
    eMSDP_PARRY,
    eMSDP_DODGE,
    eMSDP_ATTACK_SPEED,
    eMSDP_TACTIC,
    eMSDP_SPECIALIZATION,
    eMSDP_PERCEPTION,
    eMSDP_WILLPOWER,
    eMSDP_SKILL_ENCUMBRANCE,
    eMSDP_MOVEMENT_ENCUMBRANCE,
    eMSDP_CARRIED_WEIGHT,
    eMSDP_WARRIOR_LEVEL,
    eMSDP_WARRIOR_LEVEL_MAX,
    eMSDP_RANGER_LEVEL,
    eMSDP_RANGER_LEVEL_MAX,
    eMSDP_MYSTIC_LEVEL,
    eMSDP_MYSTIC_LEVEL_MAX,
    eMSDP_MAGE_LEVEL,
    eMSDP_MAGE_LEVEL_MAX,
    eMSDP_HEALTH_REGENERATION,
    eMSDP_STAMINA_REGENERATION,
    eMSDP_MOVEMENT_REGENERATION,

    // Current combat opponent.
    eMSDP_OPPONENT_HEALTH,
    eMSDP_OPPONENT_HEALTH_MAX,
    eMSDP_OPPONENT_LEVEL,
    eMSDP_OPPONENT_NAME,
    eMSDP_OPPONENT_AGE,

    // Room, time, and weather.
    eMSDP_ROOM,
    eMSDP_ROOM_EXITS,
    eMSDP_ROOM_NAME,
    eMSDP_ROOM_VNUM,
    eMSDP_WORLD_TIME,
    eMSDP_WEATHER,

    // Client metadata and capabilities (client-configurable or auto-detected).
    eMSDP_CLIENT_NAME,
    eMSDP_CLIENT_VERSION,
    eMSDP_PLUGIN_ID,
    eMSDP_ANSI_COLORS,
    eMSDP_XTERM_256_COLORS,
    eMSDP_UTF_8,
    eMSDP_SOUND,
    eMSDP_MXP,

    // Generic GUI button and gauge definitions.
    eMSDP_BUTTON_1,
    eMSDP_BUTTON_2,
    eMSDP_BUTTON_3,
    eMSDP_BUTTON_4,
    eMSDP_BUTTON_5,
    eMSDP_GAUGE_1,
    eMSDP_GAUGE_2,
    eMSDP_GAUGE_3,
    eMSDP_GAUGE_4,
    eMSDP_GAUGE_5,

    // Group members.
    eMSDP_GROUP,

    eMSDP_MAX // Sentinel count of MSDP variables.
};

// Static metadata for one MSDP variable (wire name, type, defaults, and client write rules).
struct variable_name_t {
    std::string_view name; // Wire name (e.g. "HEALTH").
    // Initial value for GUI variables; empty for all other variables.
    std::optional<std::string_view> default_text;
    variable_t variable; // Enumerator this metadata entry describes.
    int minimum; // Minimum value (numbers) or length (strings) a client may set.
    int maximum; // Maximum value or length a client may set, or -1 if read-only.
    int default_number; // Initial value for integer variables.
    bool is_string; // True for string variables; false for integer variables.
    bool configurable; // True if the client may write this variable over MSDP/ATCP.
    bool write_once; // True if the client may set this only while its value is "Unknown".
    bool gui; // True for GUI layout variables (listed under GUI_VARIABLES only).
    // True if valid without an in-game character (answerable before login; flushed on REPORT).
    bool needs_no_character;
};

// Value of one MSDP variable: std::string for string variables, int for integer variables.
using msdp_value_t = std::variant<int, std::string>;

// Per-connection MSDP variable store: tracks each variable's value, whether the client has
// reported it, and whether it has changed since last sent.
// Precondition: every `variable` argument must satisfy MSDPIsValidVariable() (unchecked).
class msdp_variables_t {
public:
    // Initializes all variables to their defaults with none reported and server variables dirty.
    msdp_variables_t();

    // Returns the underlying variant value (exposed for tests).
    const msdp_value_t& value(variable_t variable) const;
    // Returns the stored string of a string variable.
    const std::string& text(variable_t variable) const;
    // Returns the stored integer of a number variable.
    int number(variable_t variable) const;

    // Stores `value` for an integer variable, marking it dirty if it changed.
    void set_number(variable_t variable, int value);
    // Marks a string variable dirty and returns a mutable reference to it; caller must check for
    // an actual change first to avoid unnecessary dirtying.
    std::string& text_to_change(variable_t variable);
    // Returns a mutable integer reference without marking dirty.
    int& stored_number(variable_t variable);
    // Returns a mutable string reference without marking dirty.
    std::string& stored_text(variable_t variable);

    // Returns true if the client has subscribed to `variable` via REPORT.
    bool is_reported(variable_t variable) const;
    // Returns true if `variable` has changed since it was last sent.
    bool is_dirty(variable_t variable) const;
    // Sets `variable`'s reported flag without altering its dirty flag.
    void set_reported(variable_t variable, bool reported);
    // Marks `variable` dirty.
    void mark_dirty(variable_t variable);
    // Marks `variable` clean (already sent).
    void mark_clean(variable_t variable);

    // Handles REPORT: marks `variable` both reported and dirty.
    void report(variable_t variable);
    // Handles UNREPORT: clears both reported and dirty flags for `variable`.
    void unreport(variable_t variable);
    // Handles RESET: clears reported and dirty flags for all currently reported variables,
    // leaving unreported variables' dirty flags untouched.
    void unreport_all();
    // Marks all currently reported variables dirty.
    void mark_reported_dirty();
    // Marks all server-populated variables (everything except configurable/GUI variables) dirty.
    void mark_server_variables_dirty();

private:
    std::array<msdp_value_t, eMSDP_MAX> m_values; // Current values, indexed by variable_t.
    std::bitset<eMSDP_MAX> m_reported; // Variables the client subscribed to via REPORT.
    std::bitset<eMSDP_MAX> m_dirty; // Variables changed since last sent.
};

// Key/value pair in the outbound MSSP status message.
struct MSSP_t {
    std::string_view name; // MSSP variable name (e.g. "NAME").
    std::string_view value; // MSSP variable value as text.
};

// Sentinel for protocol_t::room_sight_sent before any room has been sent to the player.
constexpr int MSDP_ROOM_SIGHT_UNSENT = -1;
// Sentinel for protocol_t::room_sight_sent when a room update was deferred (e.g., while editing)
// so the next periodic update sends it.
constexpr int MSDP_ROOM_SIGHT_HELD = -2;

// Current byte-parsing state in ProtocolInput.
enum class input_mode : unsigned char {
    text, // Reading normal text, telnet commands, or the start of MXP line tags.
    subnegotiation, // Accumulating a telnet subnegotiation payload until IAC SE.
    discarding, // Dropping the remainder of an oversized subnegotiation.
    mxp_line_tag, // Accumulating an MXP line tag (a <VERSION> reply) until `>` or a line end.
};

// How ProtocolInput treats typed line ends around the client's reply to the MXP <VERSION>
// request. Clients wrap the reply in line ends (Mudlet sends "\n<reply>\n"), and a blank line at
// the name prompt disconnects the player, so those line ends must not reach the game.
enum class mxp_reply_wait : unsigned char {
    none, // No reply expected: line ends pass.
    awaiting_reply, // Request sent and nothing typed on this line: line ends are dropped.
    awaiting_reply_in_line, // Request sent and a line is being typed: its line end passes.
    // After a typed line while awaiting, or after a reply: line ends are dropped until other
    // text arrives, which ends the wait.
    dropping_line_ends,
};

// Per-connection telnet, MXP, colour, and MSDP protocol state.
// Allocate with ProtocolCreate() and free with ProtocolDestroy().
struct protocol_t {
    msdp_variables_t variables; // Stored MSDP variable values and dirty/reported flags.
    std::string mxp_version; // MXP version from client <VERSION> reply, or "Unknown".
    // MXP line tag text read so far (without its closing `>`) while in input_mode::mxp_line_tag.
    std::string mxp_tag_input;
    // Most recent TTYPE name seen; used to detect when the client's TTYPE list cycles.
    std::optional<std::string> last_ttype;
    // Out-of-band write indicator: starts at 0; if a caller sets it to 1, any protocol write
    // raises it to 2 so the caller can detect that out-of-band data was sent.
    int write_oob;
    int pending_input_length; // Number of valid bytes buffered in pending_input.
    int subnegotiation_input_length; // Number of valid bytes buffered in subnegotiation_input.
    int discarded_input_length; // Bytes dropped since entering input_mode::discarding.
    // Detected 256-colour support (actual output checks eMSDP_XTERM_256_COLORS).
    support_t xterm_256_support;
    int screen_width; // Client window width in columns from NAWS (0 if unknown).
    int screen_height; // Client window height in rows from NAWS (0 if unknown).
    // What the player could see of its room when the server last sent the room, as
    // msdp_room_refresh() (act_move.h) summarises it, to resend the room when that changes.
    int room_sight_sent = MSDP_ROOM_SIGHT_UNSENT;
    // In-game pulse counter for the silent-client hint; maintained by MSDPNoteGameEntry() and
    // MSDPNoteInGamePulse().
    int in_game_updates = 0;
    // MSDP mode served on the last in-game update (std::nullopt before the first); updated by
    // MSDPUpdate() and read by MSDPNoteInGamePulse().
    std::optional<msdp_mode> served_mode;
    // The start of a telnet command or MXP line tag that ended a read, put before the next read.
    std::array<char, PENDING_INPUT_CAPACITY> pending_input;
    // Subnegotiation payload accumulated across reads until IAC SE arrives.
    std::array<char, MAX_PROTOCOL_BUFFER + 1> subnegotiation_input;
    // Last offered/agreed state per negotiated_t option, used to suppress redundant offers/replies.
    std::array<bool, eNEGOTIATED_MAX> option_states;
    input_mode read_mode; // Current ProtocolInput parser state (persists across reads).
    // Line-end handling around the MXP <VERSION> reply; set when MXP starts.
    mxp_reply_wait reply_wait;
    bool input_overflow_logged; // True once an input overflow has been logged for this connection.
    bool negotiated; // True after the client answers TTYPE and remaining options are offered.
    // True when a \t[X<ver>] code suppresses the next MXP link/tag (unknown or low MXP version).
    bool mxp_blocked;
    bool ttype_enabled; // Client agreed to TTYPE (WILL TTYPE).
    bool echo_enabled; // The client agreed that the server echoes its input (DO ECHO).
    bool naws_enabled; // Client agreed to NAWS window-size reporting.
    bool charset_enabled; // Client agreed to CHARSET and was offered ISO-8859-1.
    bool msdp_enabled; // Client enabled MSDP (DO MSDP until DONT MSDP).
    bool mssp_enabled; // Client enabled MSSP and was sent the status payload.
    bool atcp_enabled; // Client enabled ATCP (fallback MSDP carrier while MSDP is off).
    bool msp_enabled; // Client accepts MSP sound triggers.
    // The client agreed to MXP; MXP is sent only while this and MSDP's MXP are both on.
    bool mxp_enabled;
    bool mccp_enabled; // Client sent DO MCCP (server does not compress).
    bool eor_enabled; // Client agreed to IAC EOR after prompts.
    bool sga_enabled; // Client asked the server to suppress go-ahead (DO SGA).
    // True once the player was warned that UNREPORT/RESET is ignored in `always` mode.
    bool told_unreport_ignored = false;
    // True once the client sends a valid REPORT/SEND (or REPORT ALL / REPORTABLE_VARIABLES).
    bool client_asked_for_data = false;
    bool told_nothing_asked = false; // True once the silent-client `standard` mode hint was sent.
    // True once a client message exceeding MAX_MSDP_COMMANDS_PER_MESSAGE was logged.
    bool logged_command_limit = false;
};

// Max MSDP/ATCP commands executed from a single client message; excess commands are dropped and
// logged once per connection. (Typical clients send ~12-82 commands.)
inline constexpr int MAX_MSDP_COMMANDS_PER_MESSAGE = 256;

// In-game delay (in seconds) before MSDPNoteInGamePulse() prints the silent-client hint.
inline constexpr int NOTHING_REPORTED_HINT_SECONDS = 10;

// Allocates fresh per-connection protocol state (nothing negotiated, MSDP off, default-initialized
// msdp_variables_t, SERVER_ID set to MUD_NAME). Free with ProtocolDestroy().
protocol_t* ProtocolCreate();

// Frees protocol state created by ProtocolCreate(). `protocol` must not be null.
void ProtocolDestroy(protocol_t* protocol);

// Begins telnet negotiation by offering TTYPE; remaining options are offered once the client
// responds. Calling again while TTYPE is already offered is a no-op.
// `descriptor` and `descriptor->pProtocol` must not be null.
void ProtocolNegotiate(const descriptor_t* descriptor);

// Parses telnet negotiation, subnegotiations, and (when MXP is on) MXP <VERSION> replies from
// `data`, appending NUL-terminated plain text (NUL bytes stripped) to `out_text`. Line ends around
// a <VERSION> reply are dropped (see mxp_reply_wait).
// `out_text` must be NUL-terminated with room for MAX_PROTOCOL_BUFFER more bytes plus NUL.
// Null descriptor/`out_text` or empty `data` is a no-op; incomplete trailing sequences carry over.
//
// Overflow limits (logged once per connection):
// - Reads > MAX_PROTOCOL_BUFFER bytes are ignored whole; buffered bytes stay buffered.
// - Any byte after MAX_PROTOCOL_BUFFER plain-text bytes (including buffered bytes) abandons the
//   read, discarding its gathered text and remaining bytes.
// - Subnegotiations reaching MAX_PROTOCOL_BUFFER bytes (option byte included) are dropped;
//   following bytes are discarded until IAC SE, another telnet command (which runs normally),
//   or MAX_DISCARDED_INPUT_LENGTH bytes (resuming text).
void ProtocolInput(const descriptor_t* descriptor, std::string_view data, char* out_text);

// Pointer + length overload of ProtocolInput(). Null `data` or `size <= 0` is a no-op.
void ProtocolInput(const descriptor_t* descriptor, const char* data, int size, char* out_text);

// Expands embedded `\t` formatting codes in `text` for `descriptor`'s client and returns a view
// into an internal static buffer (valid until the next call).
//
// Reads up to `text.size()` or the first NUL byte, whichever comes first, and never reads past
// that point even if it cuts off a code. Returns `text` unchanged if `descriptor` or its protocol
// state is null. If output reaches MAX_OUTPUT_BUFFER bytes, logs an error and returns "".
//
// Supported `\t` codes (unrecognized codes are stripped; malformed `[...]` codes are logged):
//   \t                  Literal tab.
//   n                   Reset colour (sent even when ANSI colour is off).
//   r g y b m c w       Dark red, green, yellow, blue, magenta, cyan, white.
//   a j l o p t v       Dark azure, jade, lime, orange, pink, tan, violet.
//   R G Y B M C W A J L O P T V   Bright versions of the above colours.
//   [F<rgb>] [B<rgb>]   Foreground/background RGB colour (see ColourRGB), e.g. \t[F010].
//   [U<code>/<alt>]     Unicode code point (decimal) if UTF-8 is on, else `<alt>` (<=7 chars).
//   [X<version>]        Blocks the next MXP link/tag unless client MXP version is known and
//                       >= `<version>` (string comparison).
//   ( and )             Start/end an MXP send link, e.g. \t(north\t).
//   <tag>               MXP tag up to `>`, e.g. \t<send href="buy pie">pie\t</send>.
//   !                   Emits an MSP "!!" trigger.
//
// Colours require ANSI_COLORS; MXP links/tags require the client to have agreed to MXP and MSDP's
// MXP to be on (stripped otherwise, so close all tags).
// When MSP or SOUND is enabled, literal "!!SOUND(" in plain text is rewritten to "!?SOUND(".
std::string_view ProtocolOutput(const descriptor_t* descriptor, std::string_view text);

// Caller-bug logging policy for the MSDP and MXP functions below:
// Invalid arguments (bad variable_t, wrong variable type, null string, oversized MXP tag) are
// logged once per process and silently ignored thereafter, avoiding per-pulse log spam.
// That first log may allocate; "allocates nothing" guarantees apply to valid calls.
// Passing a null descriptor, protocol, or character is valid and never logged.

// Resets the once-per-process caller-bug log tracker so bugs will log again (for tests only).
void ProtocolClearLoggedCallerBugs();

// Sends every dirty MSDP variable that is due (reported by the client, or any dirty variable for
// an in-game character in `always` mode) and marks sent ones clean. Null descriptor is ignored.
//
// - Oversized values are logged and marked clean until modified again.
// - Unsent variables stay dirty; a socket write failure stops the pass early.
// - Entering `always` mode from another served mode (or re-enabling MSDP/ATCP) triggers a full
//   server-variable snapshot; the first in-game update uses the initial dirty flags as-is.
// - Enabling MSDP/ATCP also marks reported variables dirty so `standard`-mode clients receive them.
void MSDPUpdate(const descriptor_t* descriptor);

// Returns true if an MSDP update can send character values on `descriptor` (client negotiated
// MSDP or ATCP, character is playing, and MSDP mode is not `off`). False for null descriptor.
bool MSDPCanSendCharacterValues(const descriptor_t* descriptor);

// Sends a single variable immediately if dirty and due (marking it clean on success or overflow,
// without updating served_mode or triggering a snapshot). Null descriptor is ignored; invalid
// `variable` is a caller bug.
void MSDPFlush(const descriptor_t* descriptor, variable_t variable);

// Resets the silent-client hint timer (NOTHING_REPORTED_HINT_SECONDS). Call whenever a character
// enters the game on `descriptor`. Null descriptor or protocol state is ignored.
void MSDPNoteGameEntry(const descriptor_t* descriptor);

// Advances the silent-client hint timer by one pulse for an in-game PC. After
// NOTHING_REPORTED_HINT_SECONDS in `standard` mode with an MSDP/ATCP client that has not asked
// for data, prints a one-time hint to the player. Restarts the timer after a transition into
// `standard` mode or an MSDP/ATCP toggle. Ignores null descriptor/protocol, non-playing, or NPCs.
void MSDPNoteInGamePulse(const descriptor_t* descriptor);

// Sends `variable`'s stored value over MSDP (or ATCP if MSDP is off) without changing its dirty
// flag. Returns true if written in full (a descriptor with no socket counts as written).
//
// Sends nothing (returning false) if:
// - `descriptor` is null, `variable` is invalid (caller bug), or client has neither MSDP nor ATCP;
// - in-game character's MSDP mode is `off`, or outside the game `needs_no_character` is false;
// - the formatted message reaches MAX_VARIABLE_LENGTH (logged), or the socket write fails.
bool MSDPSend(const descriptor_t* descriptor, variable_t variable);

// Sends an ad-hoc `name`/`value` pair immediately over MSDP (or ATCP if MSDP is off), sanitizing
// `value` without storing it and without checking login state or MSDP mode.
// Null descriptor, clients with neither protocol, or messages reaching MAX_VARIABLE_LENGTH
// (logged) send nothing. `name` must contain no embedded NUL (unchecked; truncates at NUL).
void MSDPSendPair(const descriptor_t* descriptor, std::string_view name, std::string_view value);

// NUL-terminated overload of MSDPSendPair(); null `name` or `value` is a caller bug.
void MSDPSendPair(const descriptor_t* descriptor, const char* name, const char* value);

// Like MSDPSendPair(), formatting space-separated items in `value` as an MSDP array (an empty
// `value` sends an empty MSDP array, or an empty ATCP value).
void MSDPSendList(const descriptor_t* descriptor, std::string_view name, std::string_view value);

// NUL-terminated overload of MSDPSendList(); null `name` or `value` is a caller bug.
void MSDPSendList(const descriptor_t* descriptor, const char* name, const char* value);

// Stores `value` for an integer variable, marking it dirty only if changed (allocates nothing).
// Null descriptor is ignored; invalid or string variable is a caller bug.
void MSDPSetNumber(const descriptor_t* descriptor, variable_t variable, int value);

// Stores sanitized `value` (see MSDPSanitizeValue()) for a string variable, marking it dirty only
// if changed (no login or MSDP mode check). Allocates nothing if unchanged; `value` must not
// point into the stored string. Null descriptor is ignored; null `value`, invalid, or integer
// variable is a caller bug.
void MSDPSetString(const descriptor_t* descriptor, variable_t variable, const char* value);

// string_view overload of MSDPSetString() (need not be NUL-terminated).
void MSDPSetString(const descriptor_t* descriptor, variable_t variable, std::string_view value);

// Strips bytes forbidden in an MSDP value: NUL, the 6 MSDP framing bytes (1..6), and IAC (255).
// All other bytes (quotes, backslashes, newlines, etc.) are preserved.
// Use for free text placed inside tables or arrays (MSDPSetTable(), MSDPSetArray()).
std::string MSDPSanitizeValue(std::string_view value);

// NUL-terminated overload of MSDPSanitizeValue(); returns "" for null `value`.
std::string MSDPSanitizeValue(const char* value);

// Appends the sanitized form of `value` directly to `out_text` (avoiding a temporary string).
// `value` must not alias `out_text`.
void MSDPAppendSanitized(std::string& out_text, std::string_view value);

// NUL-terminated overload of MSDPAppendSanitized(); null `value` is a no-op.
void MSDPAppendSanitized(std::string& out_text, const char* value);

// Stores `value` wrapped in MSDP_TABLE_OPEN / MSDP_TABLE_CLOSE as a string variable, marking it
// dirty only if changed. An empty `value` is stored empty (without wrapper bytes).
// The caller supplies MSDP_VAR/MSDP_VAL framing inside `value`; no sanitization is applied.
// Allocates nothing if unchanged; `value` must not alias the stored string. Null descriptor is
// ignored; invalid or integer variable is a caller bug.
void MSDPSetTable(const descriptor_t* descriptor, variable_t variable, std::string_view value);

// NUL-terminated overload of MSDPSetTable(); null `value` is a caller bug.
void MSDPSetTable(const descriptor_t* descriptor, variable_t variable, const char* value);

// Like MSDPSetTable(), but wraps non-empty `value` in MSDP_ARRAY_OPEN / MSDP_ARRAY_CLOSE.
// The caller supplies MSDP_VAL before each element.
void MSDPSetArray(const descriptor_t* descriptor, variable_t variable, std::string_view value);

// NUL-terminated overload of MSDPSetArray(); null `value` is a caller bug.
void MSDPSetArray(const descriptor_t* descriptor, variable_t variable, const char* value);

// Returns true if `variable` is a valid MSDP variable (between eMSDP_NONE and eMSDP_MAX).
bool MSDPIsValidVariable(variable_t variable);

// Sends `tag` (e.g. "<VERSION>") on a secure MXP line when `descriptor`'s client agreed to MXP and
// MSDP's MXP is on.
// Null descriptor is a no-op. Tags of 1000 bytes or more are a caller bug. `tag` must contain no
// embedded NUL (unchecked; truncates at NUL).
void MXPSendTag(const descriptor_t* descriptor, std::string_view tag);

// NUL-terminated overload of MXPSendTag(); null `tag` is a caller bug.
void MXPSendTag(const descriptor_t* descriptor, const char* tag);

// Returns the ANSI or xterm-256 escape sequence for an RGB code like "F500" ('F'/'B' for
// foreground/background, case-insensitive, followed by three digits 0-5; trailing chars ignored).
//
// - Returns "" if `descriptor` is null or ANSI_COLORS is off.
// - Returns the ANSI reset code for an invalid RGB code.
// - When XTERM_256_COLORS is on, returns a view into a static buffer valid until the next call.
// To embed colours in text, prefer ProtocolOutput().
std::string_view ColourRGB(const descriptor_t* descriptor, std::string_view rgb_code);

// NUL-terminated overload of ColourRGB(); null `rgb_code` is treated as invalid.
std::string_view ColourRGB(const descriptor_t* descriptor, const char* rgb_code);

// Encodes `code_point` as UTF-8 in a NUL-terminated static buffer (valid until the next call).
// Returns an empty view for 0, values >= 0x200000, and negative values whose low byte is 0.
std::string_view UnicodeGet(int code_point);

// Writes the UTF-8 bytes of `code_point` (1-4 bytes, no NUL) at `*out_cursor` and advances it.
// Caller must ensure at least 4 bytes of space. Values >= 0x200000 write nothing.
void UnicodeAdd(char** out_cursor, int code_point);

#endif // PROTOCOL_H
