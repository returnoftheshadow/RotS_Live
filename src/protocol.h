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
// A connection. Its pProtocol member is the protocol state these functions read and change.
using descriptor_t = descriptor_data;

// The protocol snippet's version, sent to clients as MSDP SNIPPET_VERSION.
inline constexpr int SNIPPET_VERSION = 8;

// The most bytes one ProtocolInput call reads, the most characters it passes on, and the most
// bytes one subnegotiation may hold.
inline constexpr int MAX_PROTOCOL_BUFFER = 2048;
// The size of protocol_t::pending_input; ProtocolInput holds at most three bytes there.
inline constexpr int PENDING_INPUT_CAPACITY = 4;
// The limit on one MSDP or ATCP message, framing included; a longer one is logged and not sent.
inline constexpr int MAX_VARIABLE_LENGTH = 4096;
// The limit on ProtocolOutput's result and on the variable lists sent for MSDP LIST.
inline constexpr int MAX_OUTPUT_BUFFER = 8192;
// The size of the MSSP status message.
inline constexpr int MAX_MSSP_BUFFER = 4096;

// Telnet subnegotiation codes: SEND asks the client for a value, as in TTYPE SEND, and ACCEPTED
// answers a CHARSET request.
inline constexpr int SEND = 1;
inline constexpr int ACCEPTED = 2;

// Telnet option numbers for the MUD protocols.
inline constexpr int TELOPT_CHARSET = 42;
inline constexpr int TELOPT_MSDP = 69;
inline constexpr int TELOPT_MSSP = 70;
// MCCP version 2.
inline constexpr int TELOPT_MCCP = 86;
inline constexpr int TELOPT_MSP = 90;
inline constexpr int TELOPT_MXP = 91;
inline constexpr int TELOPT_ATCP = 200;

// MSDP's framing bytes: VAR comes before a name and VAL before a value, and the open and close
// bytes surround a table or an array.
inline constexpr int MSDP_VAR = 1;
inline constexpr int MSDP_VAL = 2;
inline constexpr int MSDP_TABLE_OPEN = 3;
inline constexpr int MSDP_TABLE_CLOSE = 4;
inline constexpr int MSDP_ARRAY_OPEN = 5;
inline constexpr int MSDP_ARRAY_CLOSE = 6;
// The most characters of a name or a value kept from a client's MSDP or ATCP message; the rest
// are dropped.
inline constexpr int MAX_MSDP_SIZE = 100;

// MSSP's framing bytes, before each name and each value.
inline constexpr int MSSP_VAR = 1;
inline constexpr int MSSP_VAL = 2;

// The telnet options whose state protocol_t::option_states records, one for each option except
// MXP, which has one for each way of offering it.
enum negotiated_t {
    eNEGOTIATED_TTYPE,
    eNEGOTIATED_ECHO,
    eNEGOTIATED_NAWS,
    eNEGOTIATED_CHARSET,
    eNEGOTIATED_MSDP,
    eNEGOTIATED_MSSP,
    eNEGOTIATED_ATCP,
    eNEGOTIATED_MSP,
    // MXP offered as DO MXP.
    eNEGOTIATED_MXP,
    // MXP offered as WILL MXP, after the client refuses DO MXP, or agreed when the client sends
    // DO MXP.
    eNEGOTIATED_MXP2,
    // Recorded, but never sent: the server neither offers nor answers MCCP.
    eNEGOTIATED_MCCP,
    eNEGOTIATED_EOR,
    eNEGOTIATED_SGA,

    // The number of options; not an option.
    eNEGOTIATED_MAX
};

// What the server knows of a client's support for a feature.
enum support_t {
    // Nothing is known yet.
    eUNKNOWN,
    // The client does not support it.
    eNO,
    // Some versions of the client support it, and this one's version cannot tell.
    eSOMETIMES,
    // The client supports it.
    eYES
};

// The MSDP variables, each named as on the wire without its eMSDP_ prefix. Adding one needs an
// entry at the same place in protocol.cpp's variable table.
enum variable_t {
    // No variable; below every valid one.
    eMSDP_NONE = -1,

    // The server, its time and the snippet's version.
    eMSDP_CHARACTER_NAME,
    eMSDP_SERVER_ID,
    eMSDP_SERVER_TIME,
    eMSDP_SNIPPET_VERSION,

    // The player's character.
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

    // The character's opponent.
    eMSDP_OPPONENT_HEALTH,
    eMSDP_OPPONENT_HEALTH_MAX,
    eMSDP_OPPONENT_LEVEL,
    eMSDP_OPPONENT_NAME,
    eMSDP_OPPONENT_AGE,

    // The character's room, and the game's time and weather.
    eMSDP_ROOM,
    eMSDP_ROOM_EXITS,
    eMSDP_ROOM_NAME,
    eMSDP_ROOM_VNUM,
    eMSDP_WORLD_TIME,
    eMSDP_WEATHER,

    // The client and its features, set by the client over MSDP or found by client detection.
    eMSDP_CLIENT_NAME,
    eMSDP_CLIENT_VERSION,
    eMSDP_PLUGIN_ID,
    eMSDP_ANSI_COLORS,
    eMSDP_XTERM_256_COLORS,
    eMSDP_UTF_8,
    eMSDP_SOUND,
    eMSDP_MXP,

    // Button and gauge layouts for clients that offer a generic GUI.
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

    // The character's group.
    eMSDP_GROUP,

    // The number of variables; not a variable.
    eMSDP_MAX
};

// The fixed description of one MSDP variable: its name, its kind and what a client may set it to.
struct variable_name_t {
    std::string_view name; // The variable's name on the wire.
    // A GUI variable's initial text; empty for every other variable.
    std::optional<std::string_view> default_text;
    variable_t variable; // The variable described, which is also the entry's table index.
    int minimum; // The least number, or the shortest text, a client may set.
    int maximum; // The greatest number, or the longest text, a client may set; -1 when it may not.
    int default_number; // The initial value of a number variable.
    bool is_string; // Whether the value is text rather than a number.
    bool configurable; // Whether a client may set the variable.
    bool write_once; // Whether a client may set it only while its value is "Unknown".
    bool gui; // Whether it is a GUI layout, listed under GUI_VARIABLES, not with the others.
    // Whether the value exists before a character enters the game, so SEND answers it outside the
    // game and REPORT sends it at once.
    bool needs_no_character;
};

// One MSDP variable's value: the std::string alternative for a string variable, the int for a
// number one, as the variable table's is_string says.
using msdp_value_t = std::variant<int, std::string>;

// One connection's MSDP variables: each one's value, whether the client reports it, and whether it
// has changed since it was last sent. The server's own changes, and what it detects about the
// client while negotiating, go through set_number and text_to_change, which mark the variable
// dirty. Values a client sets itself go through stored_number and stored_text, which do not.
// Every variable argument must satisfy MSDPIsValidVariable; it is not checked.
class msdp_variables_t {
public:
    // Every variable at its default value, none of them reported, as ProtocolCreate describes.
    msdp_variables_t();

    // The variable's value, whichever type it holds. Only the tests use it.
    const msdp_value_t& value(variable_t variable) const;
    // The text of a string variable.
    const std::string& text(variable_t variable) const;
    // The number of a number variable.
    int number(variable_t variable) const;

    // Stores value as a number variable's value and marks the variable dirty if it changed.
    void set_number(variable_t variable, int value);
    // The stored text of a string variable, to change. It marks the variable dirty whatever is
    // then written, so the caller first checks that the new text differs.
    std::string& text_to_change(variable_t variable);
    // The stored number of a number variable, to change without marking the variable dirty.
    int& stored_number(variable_t variable);
    // The stored text of a string variable, to change without marking the variable dirty.
    std::string& stored_text(variable_t variable);

    // Whether the client reports the variable.
    bool is_reported(variable_t variable) const;
    // Whether the variable has changed since it was last sent.
    bool is_dirty(variable_t variable) const;
    // Sets whether the client reports the variable, leaving its dirty flag alone.
    void set_reported(variable_t variable, bool reported);
    // Marks the variable changed since it was last sent. Only the tests use it.
    void mark_dirty(variable_t variable);
    // Marks the variable sent.
    void mark_clean(variable_t variable);

    // Carries out REPORT: the variable becomes reported and dirty.
    void report(variable_t variable);
    // Carries out UNREPORT: the variable becomes neither reported nor dirty.
    void unreport(variable_t variable);
    // Carries out RESET: every reported variable becomes unreported and clean; the dirty flags of
    // the others are left alone.
    void unreport_all();
    // Marks every reported variable dirty.
    void mark_reported_dirty();
    // Marks every variable the server fills in itself dirty: all but the client-set and GUI ones.
    // The constructor starts them dirty this way.
    void mark_server_variables_dirty();

private:
    std::array<msdp_value_t, eMSDP_MAX> m_values; // Each variable's value, indexed by variable_t.
    std::bitset<eMSDP_MAX> m_reported; // Set for each variable the client reports.
    std::bitset<eMSDP_MAX> m_dirty; // Set for each variable changed since it was last sent.
};

// One entry of the MSSP status message.
struct MSSP_t {
    std::string_view name; // The MSSP variable's name.
    std::string_view value; // Its value, as text.
};

// protocol_t::room_sight_sent before the connection's player has been sent a room.
constexpr int MSDP_ROOM_SIGHT_UNSENT = -1;
// protocol_t::room_sight_sent once a room was held back while the player wrote, so the periodic
// update sends the room when the writing ends.
constexpr int MSDP_ROOM_SIGHT_HELD = -2;

// The protocol state of one connection: what was negotiated, what the client is and its MSDP
// variables. ProtocolCreate makes it and ProtocolDestroy frees it.
struct protocol_t {
    msdp_variables_t variables; // The MSDP variables.
    std::string mxp_version; // The MXP version from the client's <VERSION> reply, or "Unknown".
    // The terminal type the client sent last, to see when its TTYPE list repeats; empty before the
    // first.
    std::optional<std::string> last_ttype;
    // Raised from a positive value to 2 by every send. It starts at 0 and the server never sets it,
    // so only a caller that sets it to 1 sees a change.
    int write_oob;
    int pending_input_length; // The bytes held in pending_input.
    int subnegotiation_input_length; // The bytes held in subnegotiation_input.
    // What client detection found about XTerm 256 colours; colour output follows the
    // XTERM_256_COLORS variable instead.
    support_t xterm_256_support;
    int screen_width; // The client's window width in characters from NAWS; 0 until it is sent.
    int screen_height; // The client's window height in lines from NAWS; 0 until it is sent.
    // What the player could see of its room when the server last sent the room, as
    // msdp_room_refresh() (act_move.h) summarises it, to resend the room when that changes.
    int room_sight_sent = MSDP_ROOM_SIGHT_UNSENT;
    // The MSDP pulses that have found this connection's character in the game since it last
    // entered it or switched into 'standard' mode, counted up to the hint's delay
    // (NOTHING_REPORTED_HINT_SECONDS).
    int in_game_updates = 0;
    // The MSDP mode the last update served the character in the game in. None before the
    // connection's first update in the game, which takes the mode without a snapshot, since
    // ProtocolCreate's dirty variables already are one. Once an update has served the character,
    // the client turning MSDP or ATCP on or off sets it to off, so the next update in 'always' mode
    // sends a snapshot.
    std::optional<msdp_mode> served_mode;
    // The start of a telnet command or MXP line tag that ended a read, put before the next read.
    std::array<char, PENDING_INPUT_CAPACITY> pending_input;
    // The subnegotiation collected so far, kept across reads until its IAC SE.
    std::array<char, MAX_PROTOCOL_BUFFER + 1> subnegotiation_input;
    // Each negotiated_t option's last offered or agreed state; an offer is sent only on a change.
    std::array<bool, eNEGOTIATED_MAX> option_states;
    bool in_subnegotiation; // Whether input is inside IAC SB ... IAC SE, which may span reads.
    bool negotiated; // Whether the client has answered TTYPE, so the other options were offered.
    // Set when the TTYPE answer starts negotiation and cleared when the client answers NAWS. While
    // it is set, MXPSendTag offers every option again, for clients such as MUSHclient that miss
    // the first offers when they connect automatically.
    bool renegotiate;
    bool needs_mxp_version; // Whether to send <VERSION> when MXP comes on; set by renegotiation.
    // Set by a ProtocolOutput \t[X...] code whose MXP version the client lacks; it suppresses the
    // next MXP link or tag.
    bool mxp_blocked;
    bool ttype_enabled; // The client agreed to send its terminal type.
    bool echo_enabled; // The client agreed that the server echoes its input (DO ECHO).
    bool naws_enabled; // The client agreed to send its window size.
    bool charset_enabled; // The client agreed to CHARSET and was offered ISO-8859-1.
    // The server may send and accept MSDP: from the client's DO until its DONT. Turning it on marks
    // every reported variable dirty, so updates send the client its reported values again.
    bool msdp_enabled;
    bool mssp_enabled; // The client asked for MSSP and was sent the status message.
    // The client agreed to ATCP, which carries MSDP variables while MSDP is off. Turning it on
    // marks every reported variable dirty, as for msdp_enabled.
    bool atcp_enabled;
    bool msp_enabled; // The client accepts MSP sound.
    bool mxp_enabled; // MXP is on for this connection.
    bool mccp_enabled; // The client sent DO MCCP; the server does not compress.
    bool eor_enabled; // The client agreed to IAC EOR after each prompt.
    bool sga_enabled; // The client asked the server to suppress go-ahead.
    // Whether this connection's player was told that UNREPORT and RESET change nothing in
    // 'always' mode.
    bool told_unreport_ignored = false;
    // Whether the client has sent a REPORT or SEND naming a variable the server knows, or a REPORT
    // of ALL or REPORTABLE_VARIABLES.
    bool client_asked_for_data = false;
    // Whether this connection's player was told that its client has asked for no data.
    bool told_nothing_asked = false;
    // Whether a message from this connection's client was logged for carrying more MSDP commands
    // than the server carries out in one message.
    bool logged_command_limit = false;
};

// The most commands one MSDP or ATCP message from a client carries out; the rest are ignored and
// logged once per connection. Real clients send far fewer: Mudlet's interface reports about 12
// variables, and Axmud each of about 82.
inline constexpr int MAX_MSDP_COMMANDS_PER_MESSAGE = 256;

// How long a character is in the game in 'standard' mode, with its client having asked for no
// data, before MSDPNoteInGamePulse tells the player how to get data.
inline constexpr int NOTHING_REPORTED_HINT_SECONDS = 10;

// Returns new protocol state for one connection, with nothing negotiated; free it with
// ProtocolDestroy. MSDP stays off until the client sends DO MSDP. No MSDP variable is reported
// until the client sends REPORT for it. The server's own variables start dirty, so the first update
// in 'always' mode sends them even at their default. SERVER_ID holds MUD_NAME.
protocol_t* ProtocolCreate();

// Frees protocol and everything it owns. protocol must not be null.
void ProtocolDestroy(protocol_t* protocol);

// Starts negotiation by offering TTYPE; the client's answer brings the offers of the other
// options. A repeated call sends nothing while the TTYPE offer stands. descriptor and its protocol
// must not be null.
void ProtocolNegotiate(const descriptor_t* descriptor);

// Acts on the telnet negotiation, subnegotiations and MXP <VERSION> replies in data, and appends
// the rest to out_text with a NUL. out_text must be NUL-terminated and have room for
// MAX_PROTOCOL_BUFFER more characters and the NUL. A sequence split across reads is held for the
// next call. A read of more than MAX_PROTOCOL_BUFFER bytes is logged and ignored whole, its
// negotiation included, and bytes held from an earlier read stay held. A read with more text or
// subnegotiation than MAX_PROTOCOL_BUFFER is logged, and its text is not appended. A null
// descriptor or out_text, or empty data, does nothing.
void ProtocolInput(const descriptor_t* descriptor, std::string_view data, char* out_text);

// ProtocolInput for the size bytes at data. A null data or a size of 0 or less does nothing.
void ProtocolInput(const descriptor_t* descriptor, const char* data, int size, char* out_text);

// Returns text with its codes applied for descriptor's client. The text ends at its first NUL or
// its size, whichever comes first, and nothing past that is read, even where it cuts off a code.
// The result views a static buffer and is valid until the next call. A result of
// MAX_OUTPUT_BUFFER characters or more is logged and comes back empty. With a null descriptor or
// protocol, returns text unchanged.
//
// A code is a tab followed by:
//   \t                  a tab.
//   n                   reset colour; sent even when colour is off.
//   r g y b m c w       dark red, green, yellow, blue, magenta, cyan or white.
//   a j l o p t v       dark azure, jade, lime, orange, pink, tan or violet.
//   R G Y B M C W A J L O P T V   the light version of the lowercase colour.
//   [F<rgb>] [B<rgb>]   a foreground or background colour, as for ColourRGB: \t[F010].
//   [U<number>/<text>]  the Unicode character with that decimal number, or for a client without
//                       UTF-8 the text, up to 7 characters: \t[U9814/C].
//   [X<version>]        blocks the next MXP link or tag unless the client's MXP version is at
//                       least version, compared as strings.
//   ( and )             start and end an MXP link that sends the text between them:
//                       \t(north\t).
//   <tag>               an MXP tag, up to its '>': \t<send href="buy pie">pie\t</send>.
//   !                   an MSP "!!" trigger.
// Any other code is dropped, and an unclosed or overlong [...] code is logged and dropped.
// Colours need the ANSI_COLORS variable on. MXP links and tags need MXP on, and are removed
// without it, so every tag must be closed. For a client with MSP or SOUND on, a literal
// "!!SOUND(" in text is sent as "!?SOUND(".
std::string_view ProtocolOutput(const descriptor_t* descriptor, std::string_view text);

// The MSDP and MXP functions below log a caller bug, such as an invalid variable or a null text,
// the first time it happens in the process and then ignore it silently, so a bug repeated every
// pulse costs one log line. That first log line may allocate, so "allocates nothing" below holds
// for calls without a caller bug. A null descriptor, protocol or character is not a bug and is
// never logged.

// Forgets the caller bugs already logged, so each is logged again the next time it happens. Only
// the tests use it.
void ProtocolClearLoggedCallerBugs();

// Sends every dirty variable that is due as MSDPSend does, and marks each one it sends clean. A
// variable is due when the client reports it, or, for a character in the game in 'always' mode,
// whether reported or not. A value too long to send is logged and marked clean too, so it is logged
// again only once something marks it dirty. Any other variable not sent stays dirty for a later
// call, and a failed write also ends the call, so the variables after it stay dirty as well. A
// null descriptor does nothing. When the character in the game is in 'always' mode and the last
// update served it in another mode, or the client has since turned MSDP or ATCP off and on, every
// variable the server fills in itself is marked dirty first, so the client gets a full snapshot,
// including values that will not change again. The connection's first update in the game takes
// the mode as it finds it, since ProtocolCreate's dirty variables already are a snapshot. The
// client turning MSDP or ATCP on also marks every reported variable dirty, so in 'standard' mode
// the next update sends the reported values again without the client reporting them again.
void MSDPUpdate(const descriptor_t* descriptor);

// Whether an update can send descriptor's character's values: the client has agreed to MSDP or
// ATCP, and the character is in the game in a mode other than 'off'. msdp_update (comm.cpp)
// computes the values only then. A null descriptor, or one without protocol state, cannot.
bool MSDPCanSendCharacterValues(const descriptor_t* descriptor);

// MSDPUpdate for one variable; an invalid variable is a caller bug. Call it after setting a
// variable to send it now rather than on the next update.
void MSDPFlush(const descriptor_t* descriptor, variable_t variable);

// Starts the hint's delay (NOTHING_REPORTED_HINT_SECONDS) again. Call it each time a character
// enters the game on descriptor. A null descriptor or one without protocol state is ignored.
void MSDPNoteGameEntry(const descriptor_t* descriptor);

// Counts one pulse of descriptor's character in the game. When the count reaches the hint's delay,
// a player in 'standard' mode whose client agreed to MSDP or ATCP but has asked for no variable
// (protocol_t::client_asked_for_data) is told how to get data; the hint comes at most once per
// connection. The count starts again when the pulse finds the character in 'standard' mode and the
// last update served it in another mode: after 'set msdp standard', its account-wide copy from
// another character, or the client turning MSDP or ATCP on or off. A null descriptor, one without
// protocol state, and one whose character is missing, not playing or an NPC are ignored.
void MSDPNoteInGamePulse(const descriptor_t* descriptor);

// Sends variable's value over MSDP, or over ATCP for a client without MSDP, and returns whether the
// whole message was written; a descriptor without a socket counts as written. In the game it sends
// nothing for a character in the 'off' MSDP mode; outside the game it sends only a variable whose
// variable_name_t::needs_no_character is set. It returns false, sending nothing, for a null
// descriptor, an invalid variable (a caller bug), a client with neither protocol, or a message too
// long for MAX_VARIABLE_LENGTH, which is logged; and it returns false when the write fails. The
// dirty flag is left alone.
bool MSDPSend(const descriptor_t* descriptor, variable_t variable);

// Sends name and value at once as an MSDP variable, or over ATCP for a client without MSDP, with
// value filtered as by MSDPSanitizeValue. Once the client has agreed to MSDP or ATCP it sends with
// no login or MSDP mode check, and nothing is stored. A null descriptor, or a client with neither
// protocol, sends nothing; so does a message too long for MAX_VARIABLE_LENGTH, which is logged.
// name must hold no NUL.
void MSDPSendPair(const descriptor_t* descriptor, std::string_view name, std::string_view value);

// MSDPSendPair for NUL-terminated text; a null name or value is a caller bug.
void MSDPSendPair(const descriptor_t* descriptor, const char* name, const char* value);

// MSDPSendPair for a list of values separated by spaces, which MSDP receives as an array. An empty
// value is sent as an empty array over MSDP, and as the name with an empty value over ATCP.
void MSDPSendList(const descriptor_t* descriptor, std::string_view name, std::string_view value);

// MSDPSendList for NUL-terminated text; a null name or value is a caller bug.
void MSDPSendList(const descriptor_t* descriptor, const char* name, const char* value);

// Stores value as a number variable's value, and marks the variable dirty if the value changed; an
// unchanged value stays clean. It allocates nothing. A null descriptor is ignored, and an invalid
// variable or a string variable is a caller bug. It suits any integral value, such as a bool or an
// enum.
void MSDPSetNumber(const descriptor_t* descriptor, variable_t variable, int value);

// Stores value, filtered as by MSDPSanitizeValue, as a string variable's value, and marks the
// variable dirty if the value changed. Storing the value already held allocates nothing and
// stays clean; a changed value is written into the stored string, which allocates only when it
// outgrows its capacity, so value must not point into it. There is no login or MSDP mode check:
// it only stores, and MSDPSend sends. A null descriptor changes nothing, and a null value, an
// invalid variable or a number variable is a caller bug.
void MSDPSetString(const descriptor_t* descriptor, variable_t variable, const char* value);

// MSDPSetString for a value that need not be NUL-terminated, such as a message without its line
// break.
void MSDPSetString(const descriptor_t* descriptor, variable_t variable, std::string_view value);

// Returns value without the bytes MSDP forbids in a value: NUL, the six MSDP marker bytes and IAC
// (255). Every other byte, quotes, backslashes and line breaks included, is kept as it is.
// MSDPSetString and MSDPSendPair apply it themselves. Call it for free text in a table or array
// value, since MSDPSetTable and MSDPSetArray store their value as it is.
std::string MSDPSanitizeValue(std::string_view value);

// MSDPSanitizeValue for NUL-terminated text; a null value gives an empty string.
std::string MSDPSanitizeValue(const char* value);

// Appends the MSDPSanitizeValue text for value to out_text, so a caller building a table in a
// reused string needs no copy of its own. value must not point into out_text.
void MSDPAppendSanitized(std::string& out_text, std::string_view value);

// MSDPAppendSanitized for NUL-terminated text; a null value appends nothing.
void MSDPAppendSanitized(std::string& out_text, const char* value);

// Stores value as a string variable's MSDP table, between MSDP_TABLE_OPEN and MSDP_TABLE_CLOSE,
// and marks the variable dirty if it changed; an unchanged value allocates nothing and stays
// clean, and a changed one is written in place as by MSDPSetString. value is stored as it is: the
// caller puts MSDP_VAR before each name and MSDP_VAL before each value. An empty value is stored
// empty, without the markers. A null descriptor is ignored, and an invalid variable or a number
// variable is a caller bug.
void MSDPSetTable(const descriptor_t* descriptor, variable_t variable, std::string_view value);

// MSDPSetTable for a NUL-terminated value; a null value is a caller bug.
void MSDPSetTable(const descriptor_t* descriptor, variable_t variable, const char* value);

// MSDPSetTable for an MSDP array, between MSDP_ARRAY_OPEN and MSDP_ARRAY_CLOSE: the caller puts
// MSDP_VAL before each element.
void MSDPSetArray(const descriptor_t* descriptor, variable_t variable, std::string_view value);

// MSDPSetArray for a NUL-terminated value; a null value is a caller bug.
void MSDPSetArray(const descriptor_t* descriptor, variable_t variable, const char* value);

// Whether variable is an MSDP variable: above eMSDP_NONE and below eMSDP_MAX.
bool MSDPIsValidVariable(variable_t variable);

// Sends tag, such as "<VERSION>", on a secure MXP line when the client has MXP on. A tag of 1000
// characters or more is a caller bug. When MXP is off and renegotiation is pending (see
// protocol_t::renegotiate), it offers every option except TTYPE again and sends <VERSION> once
// MXP comes on; tag itself is not sent. A null descriptor does nothing. tag must hold no NUL.
void MXPSendTag(const descriptor_t* descriptor, std::string_view tag);

// MXPSendTag for a NUL-terminated tag; a null tag is a caller bug.
void MXPSendTag(const descriptor_t* descriptor, const char* tag);

// Returns the escape code for an RGB colour code such as "F500": 'F' for foreground or 'B' for
// background, in either case, then red, green and blue digits from 0 to 5; characters after the
// fourth are ignored. With the XTERM_256_COLORS variable on, the result is an xterm colour that
// views a static buffer and is valid until the next call; otherwise it is the nearest ANSI colour.
// An invalid code gives the code that clears colour. When ANSI colour is off, or descriptor is
// null, it returns an empty view. To put colours in text, use ProtocolOutput.
std::string_view ColourRGB(const descriptor_t* descriptor, std::string_view rgb_code);

// ColourRGB for a NUL-terminated code; a null code is an invalid one.
std::string_view ColourRGB(const descriptor_t* descriptor, const char* rgb_code);

// Returns the UTF-8 encoding of code_point, which views a static buffer and is valid until the
// next call; the buffer holds a NUL after it. It ends at the first NUL byte, so 0, a value of
// 0x200000 or more, and a negative value whose low byte is 0 give an empty view.
std::string_view UnicodeGet(int code_point);

// Writes the UTF-8 encoding of code_point at *out_cursor, without a NUL, and moves the cursor
// past it: 1 to 4 bytes, which the caller must have room for. A value of 0x200000 or more writes
// nothing.
void UnicodeAdd(char** out_cursor, int code_point);

#endif // PROTOCOL_H
