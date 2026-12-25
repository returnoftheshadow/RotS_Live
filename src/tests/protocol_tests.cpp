#include "../act_move.h"
#include "../char_utils.h"
#include "../comm.h"
#include "../game_time_text.h"
#include "../interpre.h"
#include "../limits.h"
#include "../msdp_mode.h"
#include "../profession_points.h"
#include "../protocol.h"
#include "../standard_classes.h"
#include "../structs.h"
#include "../utils.h"

#include <arpa/telnet.h>

#include <gtest/gtest.h>

#include "ScopedGameClock.h"
#include "scripted_socket.h"
#include "scoped_exit_test_rooms.h"
#include "test_cleanup.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <ctime>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

extern descriptor_data* descriptor_list;
extern int top_of_world;
extern room_data world;
extern weather_data weather_info;
extern char* pc_races[];
extern char* pc_star_types[];
extern char* sector_types[];
extern int average_mob_life;

void clear_char(struct char_data* ch, int mode);
void msdp_update();
void do_gen_tog(
    char_data* character, char* argument, waiting_type* wait_list, int command, int subcommand);
void do_set(
    char_data* character, char* argument, waiting_type* wait_list, int command, int subcommand);
void another_hour(int mode);
int get_percent_absorb(const char_data* character);

namespace {

// Frees what these tests give a character: the name and short description they copy with strdup,
// and the arrays clear_char allocates.
void release_msdp_character(char_data* character)
{
    free(character->player.name);
    character->player.name = nullptr;
    free(character->player.short_descr);
    character->player.short_descr = nullptr;
    release_cleared_character(character);
}

// Releases a test's own character with release_msdp_character when the scope ends.
class MsdpCharacterRelease {
public:
    explicit MsdpCharacterRelease(char_data* character)
        : m_character(character)
    {
    }

    ~MsdpCharacterRelease() { release_msdp_character(m_character); }

    MsdpCharacterRelease(const MsdpCharacterRelease&) = delete;
    MsdpCharacterRelease& operator=(const MsdpCharacterRelease&) = delete;

private:
    // The character released on destruction; the test owns it.
    char_data* m_character;
};

// Whether a test's client has agreed to MSDP before the test starts.
enum class msdp_agreement {
    none, // The client has sent nothing, so MSDP is off.
    agreed, // The client has sent DO MSDP, so MSDP is on.
};

// A connection with protocol state whose socket is a scripted socket, so a test can read back
// exactly what the protocol layer wrote to it. Its character is in the 'standard' MSDP mode and
// its client reports nothing. With msdp_agreement::agreed the client's DO MSDP has been read and
// the server's WILL reply discarded.
class ProtocolDescriptor {
public:
    explicit ProtocolDescriptor(msdp_agreement agreement = msdp_agreement::agreed)
    {
        descriptor.descriptor = m_socket.handle();
        descriptor.pProtocol = ProtocolCreate();
        descriptor.character = &character;
        SET_BIT(character.specials2.pref, PRF_MSDP | PRF_MSDP_STANDARD);

        if (agreement == msdp_agreement::agreed) {
            const char do_msdp[] = { static_cast<char>(IAC), static_cast<char>(DO),
                static_cast<char>(TELOPT_MSDP) };
            char player_text[MAX_INPUT_LENGTH] = { '\0' };
            ProtocolInput(&descriptor, std::string_view(do_msdp, sizeof(do_msdp)), player_text);
            read_output();
        }
    }

    ~ProtocolDescriptor()
    {
        release_test_descriptor(&descriptor);
        release_msdp_character(&character);
    }

    // Makes every later write fail as a socket with a full send buffer does, or ends that.
    void set_send_buffer_full(bool full) { m_socket.set_send_buffer_full(full); }

    // What has been written to the socket since the last call.
    std::string read_output()
    {
        const std::string& written = m_socket.written();
        std::string output = written.substr(m_bytes_already_read);
        m_bytes_already_read = written.size();
        return output;
    }

    descriptor_data descriptor {};
    char_data character {};

private:
    // Stands in for the connection's socket for as long as the descriptor exists.
    socket_test_support::ScriptedSocket m_socket;
    // How much of the socket's output read_output() has already returned.
    size_t m_bytes_already_read = 0;
};

descriptor_data make_protocol_input_descriptor()
{
    descriptor_data descriptor {};
    descriptor.pProtocol = ProtocolCreate();
    return descriptor;
}

// The words in every line ProtocolInput logs when input is too long for its buffer.
constexpr std::string_view INPUT_OVERFLOW_LOG_WORDS = ") was too long for its buffer and dropped;";

// The start of the line ProtocolInput logs when input from descriptor 0 is too long for its
// buffer, cause naming what was too long.
std::string input_overflow_log_start(std::string_view cause)
{
    std::string log_start = "ProtocolInput: ";
    log_start += cause;
    log_start += " from descriptor 0 (";
    return log_start;
}

class ScopedDescriptorList {
public:
    ScopedDescriptorList()
        : m_previous_descriptor_list(descriptor_list)
    {
        descriptor_list = nullptr;
    }

    ~ScopedDescriptorList()
    {
        descriptor_list = m_previous_descriptor_list;
    }

private:
    descriptor_data* m_previous_descriptor_list;
};

class ScopedMSDPTestRoom {
public:
    ScopedMSDPTestRoom()
    {
        if (room_data::BASE_WORLD == nullptr)
            world.create_bulk(1);

        m_top_of_world = top_of_world;
        top_of_world = 0;
        room_data& room = world[0];
        m_number = room.number;
        m_name = room.name;
        m_description = room.description;
        m_room_flags = room.room_flags;
        m_sector_type = room.sector_type;
        m_light = room.light;

        room.number = 3001;
        room.name = const_cast<char*>("MSDP Test Room");
        room.description = const_cast<char*>("A room used for MSDP update tests.\n\r");
        room.room_flags = INDOORS;
        room.sector_type = SECT_INSIDE;
        room.light = 0;
    }

    ~ScopedMSDPTestRoom()
    {
        top_of_world = m_top_of_world;
        room_data& room = world[0];
        room.number = m_number;
        room.name = m_name;
        room.description = m_description;
        room.room_flags = m_room_flags;
        room.sector_type = m_sector_type;
        room.light = m_light;
    }

private:
    int m_top_of_world = 0;
    int m_number = 0;
    char* m_name = nullptr;
    char* m_description = nullptr;
    long m_room_flags = 0;
    int m_sector_type = 0;
    byte m_light = 0;
};

class ScopedSectorWeather {
public:
    ScopedSectorWeather(int sector, int sky)
        : m_sector(sector)
        , m_sky(weather_info.sky[sector])
    {
        weather_info.sky[sector] = sky;
    }

    ~ScopedSectorWeather()
    {
        weather_info.sky[m_sector] = m_sky;
    }

private:
    int m_sector = 0;
    int m_sky = 0;
};

void initialize_msdp_player(char_data* character, const char* name, int room = 0)
{
    clear_char(character, MOB_VOID);
    character->player.name = strdup(name);
    character->player.level = 10;
    character->player.race = RACE_HUMAN;
    character->in_room = room;
    character->abilities.hit = 150;
    character->tmpabilities.hit = 125;
    character->abilities.mana = 110;
    character->tmpabilities.mana = 90;
    character->abilities.move = 95;
    character->tmpabilities.move = 80;
    character->abilities.str = 16;
    character->tmpabilities.str = 14;
    character->abilities.intel = 15;
    character->tmpabilities.intel = 13;
    character->abilities.wil = 12;
    character->tmpabilities.wil = 11;
    character->abilities.dex = 17;
    character->tmpabilities.dex = 15;
    character->abilities.con = 18;
    character->tmpabilities.con = 16;
    character->abilities.lea = 9;
    character->tmpabilities.lea = 8;
    character->points.exp = xp_to_level(character->player.level) + 1234;
    character->points.gold = 543;
    character->points.spirit = 7;
    character->points.OB = 12;
    character->points.parry = 9;
    character->points.dodge = 6;
    character->points.ENE_regen = 45;
    character->points.willpower = 44;
    character->points.spell_pen = 5;
    character->points.spell_power = 6;
    character->specials2.alignment = 250;
    character->specials2.wimp_level = 33;
    character->specials2.saving_throw = -8;
    character->specials2.perception = 66;
    character->specials.position = POSITION_STANDING;
    character->specials.tactics = TACTICS_NORMAL;
    character->profs->prof_level[PROF_MAGE] = 4;
    character->profs->prof_level[PROF_CLERIC] = 3;
    character->profs->prof_level[PROF_RANGER] = 2;
    character->profs->prof_level[PROF_WARRIOR] = 5;
    SET_BIT(character->specials2.pref, PRF_MSDP | PRF_MSDP_STANDARD);
}

void disable_all_msdp_reports(protocol_t* protocol)
{
    for (int i = eMSDP_NONE + 1; i < eMSDP_MAX; ++i) {
        protocol->variables.set_reported(static_cast<variable_t>(i), false);
        protocol->variables.mark_clean(static_cast<variable_t>(i));
    }
}

void enable_msdp_reports(protocol_t* protocol, const std::vector<variable_t>& variables)
{
    disable_all_msdp_reports(protocol);
    for (variable_t variable : variables)
        protocol->variables.set_reported(variable, true);
}

// Reports each of variables as the client's REPORT does, marking it dirty; the other variables'
// reported state is left alone.
void report_msdp_variables(protocol_t* protocol, const std::vector<variable_t>& variables)
{
    for (variable_t variable : variables) {
        protocol->variables.report(variable);
    }
}

void seed_msdp_numbers(descriptor_data* descriptor, const std::vector<variable_t>& variables, int value)
{
    for (variable_t variable : variables)
        MSDPSetNumber(descriptor, variable, value);
}

// Every byte MSDP forbids in a value, in order: NUL, MSDP_VAR to MSDP_ARRAY_CLOSE, then IAC.
std::string forbidden_msdp_value_bytes()
{
    std::string bytes(1, '\0');
    for (int marker = MSDP_VAR; marker <= MSDP_ARRAY_CLOSE; ++marker) {
        bytes.push_back(static_cast<char>(marker));
    }
    bytes.push_back(static_cast<char>(IAC));
    return bytes;
}

std::string msdp_packet(const std::string& payload)
{
    std::string packet;
    packet.push_back(static_cast<char>(IAC));
    packet.push_back(static_cast<char>(SB));
    packet.push_back(static_cast<char>(TELOPT_MSDP));
    packet += payload;
    packet.push_back(static_cast<char>(IAC));
    packet.push_back(static_cast<char>(SE));
    return packet;
}

std::string msdp_pair_payload(const std::string& variable, const std::string& value)
{
    std::string payload;
    payload.push_back(static_cast<char>(MSDP_VAR));
    payload += variable;
    payload.push_back(static_cast<char>(MSDP_VAL));
    payload += value;
    return payload;
}

std::string telnet_sequence(unsigned char command, unsigned char option)
{
    std::string packet;
    packet.push_back(static_cast<char>(IAC));
    packet.push_back(static_cast<char>(command));
    packet.push_back(static_cast<char>(option));
    return packet;
}

std::string ttype_send_sequence()
{
    std::string packet;
    packet.push_back(static_cast<char>(IAC));
    packet.push_back(static_cast<char>(SB));
    packet.push_back(static_cast<char>(TELOPT_TTYPE));
    packet.push_back(static_cast<char>(SEND));
    packet.push_back(static_cast<char>(IAC));
    packet.push_back(static_cast<char>(SE));
    return packet;
}

std::string expected_msdp_pair(const std::string& variable, const std::string& value)
{
    return msdp_packet(msdp_pair_payload(variable, value));
}

std::string expected_msdp_array_pair(const std::string& variable, const std::vector<std::string>& values)
{
    std::string payload;
    payload.push_back(static_cast<char>(MSDP_VAR));
    payload += variable;
    payload.push_back(static_cast<char>(MSDP_VAL));
    payload.push_back(static_cast<char>(MSDP_ARRAY_OPEN));
    for (const std::string& value : values) {
        payload.push_back(static_cast<char>(MSDP_VAL));
        payload += value;
    }
    payload.push_back(static_cast<char>(MSDP_ARRAY_CLOSE));
    return msdp_packet(payload);
}

std::string msdp_table_value(const std::string& table_payload)
{
    std::string value;
    value.push_back(static_cast<char>(MSDP_TABLE_OPEN));
    value += table_payload;
    value.push_back(static_cast<char>(MSDP_TABLE_CLOSE));
    return value;
}

// values joined by MSDP_VAL: a pair's value that gives each value its own MSDP_VAL, without an
// array.
std::string msdp_repeated_values(const std::vector<std::string>& values)
{
    std::string joined;
    for (std::size_t value_index = 0; value_index < values.size(); ++value_index) {
        if (value_index != 0) {
            joined.push_back(static_cast<char>(MSDP_VAL));
        }
        joined += values[value_index];
    }
    return joined;
}

// An MSDP array value holding values.
std::string msdp_array_value(const std::vector<std::string>& values)
{
    std::string array;
    array.push_back(static_cast<char>(MSDP_ARRAY_OPEN));
    for (const std::string& value : values) {
        array.push_back(static_cast<char>(MSDP_VAL));
        array += value;
    }
    array.push_back(static_cast<char>(MSDP_ARRAY_CLOSE));
    return array;
}

std::string expected_msdp_table_pair(const std::string& variable, const std::string& table_payload)
{
    return expected_msdp_pair(variable, msdp_table_value(table_payload));
}

std::string expected_atcp_pair(const std::string& variable, const std::string& value)
{
    std::string packet;
    packet.push_back(static_cast<char>(IAC));
    packet.push_back(static_cast<char>(SB));
    packet.push_back(static_cast<char>(TELOPT_ATCP));
    packet += "MSDP.";
    packet += variable;
    packet.push_back(' ');
    packet += value;
    packet.push_back(static_cast<char>(IAC));
    packet.push_back(static_cast<char>(SE));
    return packet;
}

void feed_msdp_command(descriptor_data* descriptor, const std::string& variable, const std::string& value)
{
    std::string packet = msdp_packet(msdp_pair_payload(variable, value));
    char output[MAX_INPUT_LENGTH] = { '\0' };
    ProtocolInput(descriptor, packet.data(), static_cast<int>(packet.size()), output);
    EXPECT_STREQ(output, "");
}

void feed_protocol_input(descriptor_data* descriptor, const std::string& input, char* output)
{
    ProtocolInput(descriptor, const_cast<char*>(input.data()), static_cast<int>(input.size()), output);
}

bool output_contains_array_value(const std::string& output, const std::string& value)
{
    std::string marker;
    marker.push_back(static_cast<char>(MSDP_VAL));
    marker += value;
    const std::string terminal_marker = marker + static_cast<char>(MSDP_ARRAY_CLOSE);
    return output.find(marker + static_cast<char>(MSDP_VAL)) != std::string::npos
        || output.find(terminal_marker) != std::string::npos;
}

// The start of the MSDP frame that sets variable to an array whose first element is first_value,
// up to the separator before the second element.
std::string expected_msdp_array_start(const std::string& variable, const std::string& first_value)
{
    std::string start;
    start.push_back(static_cast<char>(IAC));
    start.push_back(static_cast<char>(SB));
    start.push_back(static_cast<char>(TELOPT_MSDP));
    start.push_back(static_cast<char>(MSDP_VAR));
    start += variable;
    start.push_back(static_cast<char>(MSDP_VAL));
    start.push_back(static_cast<char>(MSDP_ARRAY_OPEN));
    start.push_back(static_cast<char>(MSDP_VAL));
    start += first_value;
    start.push_back(static_cast<char>(MSDP_VAL));
    return start;
}

// Returns whether an MSDP array in output holds an empty element: two separators in a row, or a
// separator just before the array closes.
bool output_contains_empty_array_element(const std::string& output)
{
    const std::string separators = { static_cast<char>(MSDP_VAL), static_cast<char>(MSDP_VAL) };
    const std::string empty_last = { static_cast<char>(MSDP_VAL), static_cast<char>(MSDP_ARRAY_CLOSE) };
    return output.find(separators) != std::string::npos || output.find(empty_last) != std::string::npos;
}

void append_expected_table_value(std::string& payload, const std::string& name, const std::string& value)
{
    payload.push_back(static_cast<char>(MSDP_VAR));
    payload += name;
    payload.push_back(static_cast<char>(MSDP_VAL));
    payload += value;
}

void append_expected_table_value(std::string& payload, const std::string& name, int value)
{
    append_expected_table_value(payload, name, std::to_string(value));
}

std::string expected_group_member_table(
    const std::string& name, int health, int mana, int movement)
{
    std::string payload;
    payload.push_back(static_cast<char>(MSDP_TABLE_OPEN));
    append_expected_table_value(payload, "NAME", name);
    append_expected_table_value(payload, "HEALTH", health);
    append_expected_table_value(payload, "MANA", mana);
    append_expected_table_value(payload, "MOVEMENT", movement);
    payload.push_back(static_cast<char>(MSDP_TABLE_CLOSE));
    return payload;
}

std::string expected_group_table(const std::vector<std::string>& member_tables)
{
    std::string payload;
    payload.push_back(static_cast<char>(MSDP_VAR));
    payload += "MEMBERS";
    payload.push_back(static_cast<char>(MSDP_VAL));
    payload.push_back(static_cast<char>(MSDP_ARRAY_OPEN));
    for (const std::string& member_table : member_tables) {
        payload.push_back(static_cast<char>(MSDP_VAL));
        payload += member_table;
    }
    payload.push_back(static_cast<char>(MSDP_ARRAY_CLOSE));
    return payload;
}

TEST(ProtocolInput, IgnoresLoneIacByteOnFreshDescriptor)
{
    descriptor_data descriptor = make_protocol_input_descriptor();
    char output[MAX_INPUT_LENGTH] = { '\0' };
    char input[] = { static_cast<char>(IAC) };

    ProtocolInput(&descriptor, input, 1, output);

    EXPECT_STREQ(output, "");

    ProtocolDestroy(descriptor.pProtocol);
}

TEST(ProtocolInput, IgnoresTruncatedHandshakeVerbWithoutReadingPastBuffer)
{
    descriptor_data descriptor = make_protocol_input_descriptor();
    char output[MAX_INPUT_LENGTH] = { '\0' };
    char input[] = { static_cast<char>(IAC), static_cast<char>(DO) };

    ProtocolInput(&descriptor, input, 2, output);

    EXPECT_STREQ(output, "");
    EXPECT_EQ(descriptor.pProtocol->pending_input_length, 2);

    ProtocolDestroy(descriptor.pProtocol);
}

TEST(ProtocolInput, CompletesSplitHandshakeAcrossCallsWithoutLeakingTelnetBytes)
{
    descriptor_data descriptor = make_protocol_input_descriptor();
    char output[MAX_INPUT_LENGTH] = { '\0' };
    char partial[] = { static_cast<char>(IAC), static_cast<char>(WILL) };
    char option[] = { static_cast<char>(TELOPT_TTYPE) };

    ProtocolInput(&descriptor, partial, 2, output);

    EXPECT_STREQ(output, "");
    EXPECT_EQ(descriptor.pProtocol->pending_input_length, 2);

    output[0] = '\0';
    ProtocolInput(&descriptor, option, 1, output);

    EXPECT_STREQ(output, "");
    EXPECT_EQ(descriptor.pProtocol->pending_input_length, 0);
    EXPECT_TRUE(descriptor.pProtocol->ttype_enabled);

    ProtocolDestroy(descriptor.pProtocol);
}

TEST(ProtocolInput, BuffersTruncatedMxpSequenceWithoutReadingPastBuffer)
{
    descriptor_data descriptor = make_protocol_input_descriptor();
    descriptor.pProtocol->mxp_enabled = true;
    char output[MAX_INPUT_LENGTH] = { '\0' };
    std::string input = "\x1b[1";

    ProtocolInput(&descriptor, input.data(), static_cast<int>(input.size()), output);

    EXPECT_STREQ(output, "");
    EXPECT_EQ(descriptor.pProtocol->pending_input_length, static_cast<int>(input.size()));

    ProtocolDestroy(descriptor.pProtocol);
}

TEST(ProtocolInput, BuffersLoneEscapeByteUntilMxpPrefixContinues)
{
    descriptor_data descriptor = make_protocol_input_descriptor();
    descriptor.pProtocol->mxp_enabled = true;
    char output[MAX_INPUT_LENGTH] = { '\0' };
    std::string first = "\x1b";
    std::string second = "[1";

    ProtocolInput(&descriptor, first.data(), static_cast<int>(first.size()), output);

    EXPECT_STREQ(output, "");
    EXPECT_EQ(descriptor.pProtocol->pending_input_length, static_cast<int>(first.size()));

    output[0] = '\0';
    ProtocolInput(&descriptor, second.data(), static_cast<int>(second.size()), output);

    EXPECT_STREQ(output, "");
    EXPECT_EQ(descriptor.pProtocol->pending_input_length, 3);

    ProtocolDestroy(descriptor.pProtocol);
}

TEST(MSDPProtocol, SanitizeKeepsQuotesBackslashesAndLineBreaksAndDropsForbiddenBytes)
{
    EXPECT_EQ(MSDPSanitizeValue("plain"), "plain");
    EXPECT_EQ(MSDPSanitizeValue("quote\"slash\\\n\r\t"), "quote\"slash\\\n\r\t");
    // NUL, MSDP_VAR and IAC between the letters; the array's own terminating NUL is left out.
    constexpr char with_forbidden_bytes[] = "a\0b\001c\377d";
    EXPECT_EQ(MSDPSanitizeValue(
                  std::string_view(with_forbidden_bytes, sizeof(with_forbidden_bytes) - 1)),
        "abcd");
    EXPECT_EQ(MSDPSanitizeValue(nullptr), "");
}

TEST(MSDPProtocol, SanitizeDropsEveryForbiddenByteAndKeepsEveryOther)
{
    const std::string forbidden = forbidden_msdp_value_bytes();
    std::string every_byte;
    std::string allowed;
    for (int byte_value = 0; byte_value <= 255; ++byte_value) {
        const char byte = static_cast<char>(byte_value);
        every_byte.push_back(byte);
        if (forbidden.find(byte) == std::string::npos) {
            allowed.push_back(byte);
        }
    }

    EXPECT_EQ(MSDPSanitizeValue(std::string_view(every_byte)), allowed);
    EXPECT_EQ(MSDPSanitizeValue(std::string_view(forbidden)), "");
    EXPECT_EQ(MSDPSanitizeValue(std::string_view(forbidden + "x" + forbidden)), "x");
}

TEST(MSDPProtocol, AppendSanitizedAddsTheFilteredValueAfterExistingTextAndNothingForNull)
{
    std::string text = "NAME=";

    MSDPAppendSanitized(text, "orc \"guard\"\377\n");
    EXPECT_EQ(text, "NAME=orc \"guard\"\n");

    MSDPAppendSanitized(text, nullptr);
    EXPECT_EQ(text, "NAME=orc \"guard\"\n");
}

TEST(MSDPProtocol, ProtocolCreateInitializesExpectedDefaults)
{
    ProtocolDescriptor context(msdp_agreement::none);
    protocol_t* protocol = context.descriptor.pProtocol;

    EXPECT_FALSE(protocol->msdp_enabled);
    EXPECT_FALSE(protocol->negotiated);
    EXPECT_FALSE(protocol->ttype_enabled);
    EXPECT_FALSE(protocol->echo_enabled);
    EXPECT_FALSE(protocol->naws_enabled);
    EXPECT_FALSE(protocol->charset_enabled);
    EXPECT_FALSE(protocol->mssp_enabled);
    EXPECT_FALSE(protocol->atcp_enabled);
    EXPECT_FALSE(protocol->msp_enabled);
    EXPECT_FALSE(protocol->mxp_enabled);
    EXPECT_FALSE(protocol->mccp_enabled);
    EXPECT_FALSE(protocol->eor_enabled);
    EXPECT_FALSE(protocol->sga_enabled);
    EXPECT_EQ(protocol->xterm_256_support, eUNKNOWN);
    EXPECT_EQ(protocol->screen_width, 0);
    EXPECT_EQ(protocol->screen_height, 0);
    EXPECT_EQ(protocol->mxp_version, "Unknown");
    for (int i = eNEGOTIATED_TTYPE; i < eNEGOTIATED_MAX; ++i)
        EXPECT_FALSE(protocol->option_states[i]) << "negotiated enum " << i;
    EXPECT_EQ(protocol->pending_input_length, 0);
    EXPECT_EQ(protocol->subnegotiation_input_length, 0);

    for (int i = eMSDP_NONE + 1; i < eMSDP_MAX; ++i)
        EXPECT_FALSE(protocol->variables.is_reported(static_cast<variable_t>(i)))
            << "MSDP enum " << i;

    // Server-reported variables start dirty, so the first update in 'always' mode sends them even
    // at their default; client-set and GUI variables start clean.
    const std::vector<variable_t> primed = { eMSDP_CHARACTER_NAME, eMSDP_HEALTH, eMSDP_LEVEL,
        eMSDP_SPELL_PEN, eMSDP_SPELL_POWER, eMSDP_CARRIED_WEIGHT, eMSDP_MAGE_LEVEL,
        eMSDP_SPECIALIZATION, eMSDP_ROOM_NAME };
    for (variable_t variable : primed)
        EXPECT_TRUE(protocol->variables.is_dirty(variable)) << "MSDP enum " << variable;

    /* Client-owned configuration and GUI template variables are not primed. */
    const std::vector<variable_t> not_primed = { eMSDP_CLIENT_NAME, eMSDP_ANSI_COLORS,
        eMSDP_XTERM_256_COLORS, eMSDP_UTF_8, eMSDP_SOUND, eMSDP_MXP, eMSDP_BUTTON_1,
        eMSDP_GAUGE_1 };
    for (variable_t variable : not_primed)
        EXPECT_FALSE(protocol->variables.is_dirty(variable)) << "MSDP enum " << variable;

    EXPECT_EQ(protocol->variables.number(eMSDP_SNIPPET_VERSION), 8);
    EXPECT_EQ(protocol->variables.text(eMSDP_SERVER_ID), MUD_NAME);
    EXPECT_EQ(protocol->variables.text(eMSDP_CLIENT_NAME), "Unknown");
    EXPECT_EQ(protocol->variables.text(eMSDP_CLIENT_VERSION), "Unknown");
    EXPECT_EQ(protocol->variables.text(eMSDP_PLUGIN_ID), "Unknown");
    EXPECT_EQ(protocol->variables.number(eMSDP_ANSI_COLORS), 1);
    EXPECT_EQ(protocol->variables.number(eMSDP_XTERM_256_COLORS), 0);
    EXPECT_EQ(protocol->variables.number(eMSDP_UTF_8), 0);
    EXPECT_EQ(protocol->variables.number(eMSDP_SOUND), 0);
    EXPECT_EQ(protocol->variables.number(eMSDP_MXP), 0);
    EXPECT_EQ(protocol->variables.text(eMSDP_BUTTON_1), "\005\002Help\002help\006");
    EXPECT_EQ(protocol->variables.text(eMSDP_GAUGE_1),
        "\005\002Health\002red\002HEALTH\002HEALTH_MAX\006");
}

TEST(MSDPProtocol, ScoreButtonSendsScore)
{
    ProtocolDescriptor context;

    EXPECT_EQ(context.descriptor.pProtocol->variables.text(eMSDP_BUTTON_3),
        "\005\002Score\002score\006");
}

// #614 moved the Exp TNL gauge to EXPERIENCE_TNL and EXPERIENCE_TNL_MAX; before it, the gauge
// read EXPERIENCE and EXPERIENCE_MAX.
TEST(MSDPProtocol, ExperienceGaugeReadsExperienceToNextLevel)
{
    ProtocolDescriptor context;

    EXPECT_EQ(context.descriptor.pProtocol->variables.text(eMSDP_GAUGE_4),
        "\005\002Exp TNL\002yellow\002EXPERIENCE_TNL\002EXPERIENCE_TNL_MAX\006");
}

TEST(MSDPProtocol, TTypeNegotiationRequestsFullProtocolSet)
{
    ProtocolDescriptor context(msdp_agreement::none);
    char output[MAX_INPUT_LENGTH] = { '\0' };

    feed_protocol_input(&context.descriptor, telnet_sequence(WILL, TELOPT_TTYPE), output);

    std::string negotiation = context.read_output();
    EXPECT_STREQ(output, "");
    EXPECT_TRUE(context.descriptor.pProtocol->negotiated);
    EXPECT_TRUE(context.descriptor.pProtocol->ttype_enabled);
    EXPECT_TRUE(context.descriptor.pProtocol->option_states[eNEGOTIATED_TTYPE]);
    EXPECT_EQ(negotiation,
        telnet_sequence(DO, TELOPT_TTYPE)
            + ttype_send_sequence()
            + telnet_sequence(DO, TELOPT_NAWS)
            + telnet_sequence(DO, TELOPT_CHARSET)
            + telnet_sequence(WILL, TELOPT_MSDP)
            + telnet_sequence(WILL, TELOPT_MSSP)
            + telnet_sequence(DO, TELOPT_ATCP)
            + telnet_sequence(WILL, TELOPT_MSP)
            + telnet_sequence(DO, TELOPT_MXP)
            + telnet_sequence(WILL, TELOPT_EOR));
}

TEST(MSDPProtocol, NegotiatesAndRejectsMSDPSupport)
{
    ProtocolDescriptor context(msdp_agreement::none);
    char output[MAX_INPUT_LENGTH] = { '\0' };

    feed_protocol_input(&context.descriptor, telnet_sequence(DO, TELOPT_MSDP), output);

    EXPECT_STREQ(output, "");
    EXPECT_TRUE(context.descriptor.pProtocol->option_states[eNEGOTIATED_MSDP]);
    EXPECT_TRUE(context.descriptor.pProtocol->msdp_enabled);
    EXPECT_EQ(context.read_output(), telnet_sequence(WILL, TELOPT_MSDP));

    feed_protocol_input(&context.descriptor, telnet_sequence(DO, TELOPT_MSDP), output);

    EXPECT_STREQ(output, "");
    EXPECT_TRUE(context.descriptor.pProtocol->msdp_enabled);
    EXPECT_EQ(context.read_output(), "");

    feed_protocol_input(&context.descriptor, telnet_sequence(DONT, TELOPT_MSDP), output);

    EXPECT_STREQ(output, "");
    EXPECT_FALSE(context.descriptor.pProtocol->option_states[eNEGOTIATED_MSDP]);
    EXPECT_FALSE(context.descriptor.pProtocol->msdp_enabled);
    EXPECT_EQ(context.read_output(), telnet_sequence(WONT, TELOPT_MSDP));

    feed_protocol_input(&context.descriptor, telnet_sequence(DO, TELOPT_MSDP), output);

    EXPECT_STREQ(output, "");
    EXPECT_TRUE(context.descriptor.pProtocol->option_states[eNEGOTIATED_MSDP]);
    EXPECT_TRUE(context.descriptor.pProtocol->msdp_enabled);
    EXPECT_EQ(context.read_output(), telnet_sequence(WILL, TELOPT_MSDP));
}

TEST(MSDPProtocol, AcceptsOfferedEndOfRecordWithoutAnotherOffer)
{
    ProtocolDescriptor context;
    char output[MAX_INPUT_LENGTH] = { '\0' };
    feed_protocol_input(&context.descriptor, telnet_sequence(WILL, TELOPT_TTYPE), output);
    context.read_output();

    feed_protocol_input(&context.descriptor, telnet_sequence(DO, TELOPT_EOR), output);

    EXPECT_STREQ(output, "");
    EXPECT_TRUE(context.descriptor.pProtocol->option_states[eNEGOTIATED_EOR]);
    EXPECT_TRUE(context.descriptor.pProtocol->eor_enabled);
    EXPECT_EQ(context.read_output(), "");
}

TEST(MSDPProtocol, NegotiatesAndRejectsEndOfRecord)
{
    ProtocolDescriptor context;
    char output[MAX_INPUT_LENGTH] = { '\0' };

    feed_protocol_input(&context.descriptor, telnet_sequence(DO, TELOPT_EOR), output);

    EXPECT_STREQ(output, "");
    EXPECT_TRUE(context.descriptor.pProtocol->option_states[eNEGOTIATED_EOR]);
    EXPECT_TRUE(context.descriptor.pProtocol->eor_enabled);
    EXPECT_EQ(context.read_output(), telnet_sequence(WILL, TELOPT_EOR));

    feed_protocol_input(&context.descriptor, telnet_sequence(DONT, TELOPT_EOR), output);

    EXPECT_STREQ(output, "");
    EXPECT_FALSE(context.descriptor.pProtocol->option_states[eNEGOTIATED_EOR]);
    EXPECT_FALSE(context.descriptor.pProtocol->eor_enabled);
    EXPECT_EQ(context.read_output(), telnet_sequence(WONT, TELOPT_EOR));
}

TEST(MSDPProtocol, RefusesAClientOfferingEndOfRecord)
{
    ProtocolDescriptor context;
    char output[MAX_INPUT_LENGTH] = { '\0' };

    feed_protocol_input(&context.descriptor, telnet_sequence(WILL, TELOPT_EOR), output);

    EXPECT_STREQ(output, "");
    EXPECT_FALSE(context.descriptor.pProtocol->eor_enabled);
    EXPECT_EQ(context.read_output(), telnet_sequence(DONT, TELOPT_EOR));
}

TEST(MSDPProtocol, SuppressesAndRestoresGoAhead)
{
    ProtocolDescriptor context;
    char output[MAX_INPUT_LENGTH] = { '\0' };

    feed_protocol_input(&context.descriptor, telnet_sequence(DO, TELOPT_SGA), output);

    EXPECT_STREQ(output, "");
    EXPECT_TRUE(context.descriptor.pProtocol->option_states[eNEGOTIATED_SGA]);
    EXPECT_TRUE(context.descriptor.pProtocol->sga_enabled);
    EXPECT_EQ(context.read_output(), telnet_sequence(WILL, TELOPT_SGA));

    feed_protocol_input(&context.descriptor, telnet_sequence(DONT, TELOPT_SGA), output);

    EXPECT_STREQ(output, "");
    EXPECT_FALSE(context.descriptor.pProtocol->option_states[eNEGOTIATED_SGA]);
    EXPECT_FALSE(context.descriptor.pProtocol->sga_enabled);
    EXPECT_EQ(context.read_output(), telnet_sequence(WONT, TELOPT_SGA));
}

TEST(MSDPProtocol, RefusesAClientOfferingToSuppressItsGoAhead)
{
    ProtocolDescriptor context;
    char output[MAX_INPUT_LENGTH] = { '\0' };

    feed_protocol_input(&context.descriptor, telnet_sequence(WILL, TELOPT_SGA), output);

    EXPECT_STREQ(output, "");
    EXPECT_FALSE(context.descriptor.pProtocol->sga_enabled);
    EXPECT_EQ(context.read_output(), telnet_sequence(DONT, TELOPT_SGA));
}

TEST(MSDPProtocol, SetNumberMarksDirtyOnlyWhenValueChanges)
{
    ProtocolDescriptor context;

    /* HEALTH is primed dirty by ProtocolCreate; clear it to test change detection. */
    EXPECT_TRUE(context.descriptor.pProtocol->variables.is_dirty(eMSDP_HEALTH));
    context.descriptor.pProtocol->variables.mark_clean(eMSDP_HEALTH);

    MSDPSetNumber(&context.descriptor, eMSDP_HEALTH, 42);
    EXPECT_TRUE(context.descriptor.pProtocol->variables.is_dirty(eMSDP_HEALTH));
    EXPECT_EQ(context.descriptor.pProtocol->variables.number(eMSDP_HEALTH), 42);

    context.descriptor.pProtocol->variables.mark_clean(eMSDP_HEALTH);
    MSDPSetNumber(&context.descriptor, eMSDP_HEALTH, 42);
    EXPECT_FALSE(context.descriptor.pProtocol->variables.is_dirty(eMSDP_HEALTH));
}

TEST(MSDPProtocol, SetStringSanitizesAndMarksDirtyOnlyWhenValueChanges)
{
    ProtocolDescriptor context;

    MSDPSetString(&context.descriptor, eMSDP_CHARACTER_NAME, "A \"B\"\001\n");

    EXPECT_TRUE(context.descriptor.pProtocol->variables.is_dirty(eMSDP_CHARACTER_NAME));
    EXPECT_EQ(context.descriptor.pProtocol->variables.text(eMSDP_CHARACTER_NAME), "A \"B\"\n");

    context.descriptor.pProtocol->variables.mark_clean(eMSDP_CHARACTER_NAME);
    MSDPSetString(&context.descriptor, eMSDP_CHARACTER_NAME, "A \"B\"\001\n");
    EXPECT_FALSE(context.descriptor.pProtocol->variables.is_dirty(eMSDP_CHARACTER_NAME));
}

// A descriptor with MSDP state and no socket, for tests that read only what the setters store.
class MsdpSetterDescriptor {
public:
    MsdpSetterDescriptor()
        : m_release(&descriptor)
    {
        descriptor.pProtocol = ProtocolCreate();
    }

    // The stored MSDP variables of the descriptor.
    msdp_variables_t& variables() const { return descriptor.pProtocol->variables; }

    // The descriptor the setters are given.
    descriptor_data descriptor {};

private:
    // Gives back the descriptor's protocol state when the test ends.
    TestDescriptorRelease m_release;
};

// The bytes MSDPSetTable stores for payload, or MSDPSetArray when given the array markers.
std::string msdp_wrapped_value(unsigned char open_marker, std::string_view payload,
    unsigned char close_marker)
{
    std::string value;
    value.push_back(static_cast<char>(open_marker));
    value += payload;
    value.push_back(static_cast<char>(close_marker));
    return value;
}

// A one-pair NAME table payload for room_name; tables store it as it is.
std::string msdp_test_table_payload(std::string_view room_name)
{
    std::string payload;
    payload.push_back(static_cast<char>(MSDP_VAR));
    payload += "NAME";
    payload.push_back(static_cast<char>(MSDP_VAL));
    payload += room_name;
    return payload;
}

TEST(MSDPProtocol, SetStringKeepsAnUnchangedValueInPlace)
{
    MsdpSetterDescriptor context;
    msdp_variables_t& msdp_variables = context.variables();

    MSDPSetString(&context.descriptor, eMSDP_ROOM_NAME, "The Common Room of the Prancing Pony");
    EXPECT_TRUE(msdp_variables.is_dirty(eMSDP_ROOM_NAME));
    EXPECT_EQ(msdp_variables.text(eMSDP_ROOM_NAME), "The Common Room of the Prancing Pony");

    msdp_variables.mark_clean(eMSDP_ROOM_NAME);
    const char* stored = msdp_variables.text(eMSDP_ROOM_NAME).data();
    MSDPSetString(&context.descriptor, eMSDP_ROOM_NAME, "The Common Room of the Prancing Pony");
    EXPECT_FALSE(msdp_variables.is_dirty(eMSDP_ROOM_NAME));
    EXPECT_EQ(msdp_variables.text(eMSDP_ROOM_NAME).data(), stored)
        << "An unchanged value keeps its stored string.";
    EXPECT_EQ(msdp_variables.text(eMSDP_ROOM_NAME), "The Common Room of the Prancing Pony");
}

TEST(MSDPProtocol, SetStringReplacesAValueThatDiffersAnywhere)
{
    MsdpSetterDescriptor context;
    msdp_variables_t& msdp_variables = context.variables();
    const char* const values[] = {
        "The Common Room of the Prancing Pony",
        "The Common Room of the Prancing Pon", // a prefix of the stored value
        "The Common Room of the Prancing Pony", // the stored value is a prefix of this
        "the Common Room of the Prancing Pony", // the first byte differs
        "The Common Room of the Prancing Ponies",
    };

    for (const char* value : values) {
        msdp_variables.mark_clean(eMSDP_ROOM_NAME);
        MSDPSetString(&context.descriptor, eMSDP_ROOM_NAME, value);
        EXPECT_TRUE(msdp_variables.is_dirty(eMSDP_ROOM_NAME)) << value;
        EXPECT_EQ(msdp_variables.text(eMSDP_ROOM_NAME), value);
    }
}

TEST(MSDPProtocol, SetStringComparesTheFilteredFormOfAValue)
{
    MsdpSetterDescriptor context;
    msdp_variables_t& msdp_variables = context.variables();
    const std::string raw
        = "say \"hi\" \\ \n\r\t" + forbidden_msdp_value_bytes() + " caf\xc3\xa9 \x7f";
    const std::string filtered = "say \"hi\" \\ \n\r\t caf\xc3\xa9 \x7f";

    MSDPSetString(&context.descriptor, eMSDP_ROOM_NAME, std::string_view(raw));
    EXPECT_TRUE(msdp_variables.is_dirty(eMSDP_ROOM_NAME));
    EXPECT_EQ(msdp_variables.text(eMSDP_ROOM_NAME), filtered);

    msdp_variables.mark_clean(eMSDP_ROOM_NAME);
    const char* stored = msdp_variables.text(eMSDP_ROOM_NAME).data();
    MSDPSetString(&context.descriptor, eMSDP_ROOM_NAME, std::string_view(raw));
    EXPECT_FALSE(msdp_variables.is_dirty(eMSDP_ROOM_NAME));
    EXPECT_EQ(msdp_variables.text(eMSDP_ROOM_NAME).data(), stored);

    // The stored text itself, set as a value, filters to the same text and so is unchanged.
    MSDPSetString(&context.descriptor, eMSDP_ROOM_NAME, std::string_view(filtered));
    EXPECT_FALSE(msdp_variables.is_dirty(eMSDP_ROOM_NAME));
    EXPECT_EQ(msdp_variables.text(eMSDP_ROOM_NAME).data(), stored);

    const struct {
        // The value set.
        const char* value;
        // The text stored for it.
        const char* stored;
        // Whether that text differs from the text the case before it stored, so the variable
        // turns dirty.
        bool changes;
    } filter_cases[] = {
        { "a\001", "a", true },
        { "a\002b", "ab", true },
        { "a\377", "a", true },
        { "a\n", "a\n", true },
        { "a\\n", "a\\n", true },
        { "\005a\006\\n\003", "a\\n", false },
    };
    for (const auto& filter_case : filter_cases) {
        msdp_variables.mark_clean(eMSDP_ROOM_NAME);
        MSDPSetString(&context.descriptor, eMSDP_ROOM_NAME, filter_case.value);
        EXPECT_EQ(msdp_variables.is_dirty(eMSDP_ROOM_NAME), filter_case.changes)
            << filter_case.stored;
        EXPECT_EQ(msdp_variables.text(eMSDP_ROOM_NAME), filter_case.stored);
    }
}

TEST(MSDPProtocol, SetStringStoresAndKeepsAnEmptyValue)
{
    MsdpSetterDescriptor context;
    msdp_variables_t& msdp_variables = context.variables();

    MSDPSetString(
        &context.descriptor, eMSDP_OPPONENT_AGE, "An orc has just arrived to this place.");
    msdp_variables.mark_clean(eMSDP_OPPONENT_AGE);
    MSDPSetString(&context.descriptor, eMSDP_OPPONENT_AGE, "");
    EXPECT_TRUE(msdp_variables.is_dirty(eMSDP_OPPONENT_AGE));
    EXPECT_EQ(msdp_variables.text(eMSDP_OPPONENT_AGE), "");

    msdp_variables.mark_clean(eMSDP_OPPONENT_AGE);
    MSDPSetString(&context.descriptor, eMSDP_OPPONENT_AGE, "");
    EXPECT_FALSE(msdp_variables.is_dirty(eMSDP_OPPONENT_AGE));
    EXPECT_EQ(msdp_variables.text(eMSDP_OPPONENT_AGE), "");
}

TEST(MSDPProtocol, SetStringTakesAValueThatIsNotNulTerminated)
{
    MsdpSetterDescriptor context;
    msdp_variables_t& msdp_variables = context.variables();
    constexpr std::string_view weather_message = "Clouds \"race\" by.\n\r";
    const std::string_view without_break = weather_message.substr(0, weather_message.size() - 2);

    MSDPSetString(&context.descriptor, eMSDP_WEATHER, without_break);
    EXPECT_TRUE(msdp_variables.is_dirty(eMSDP_WEATHER));
    EXPECT_EQ(msdp_variables.text(eMSDP_WEATHER), "Clouds \"race\" by.");

    msdp_variables.mark_clean(eMSDP_WEATHER);
    const char* stored = msdp_variables.text(eMSDP_WEATHER).data();
    MSDPSetString(&context.descriptor, eMSDP_WEATHER, without_break);
    EXPECT_FALSE(msdp_variables.is_dirty(eMSDP_WEATHER));
    EXPECT_EQ(msdp_variables.text(eMSDP_WEATHER).data(), stored);

    MSDPSetString(&context.descriptor, eMSDP_WEATHER, "Clouds \"race\" by.");
    EXPECT_FALSE(msdp_variables.is_dirty(eMSDP_WEATHER))
        << "The view and the same NUL-terminated text compare alike.";
}

TEST(MSDPProtocol, SetTableWrapsThePayloadAndKeepsAnUnchangedTable)
{
    MsdpSetterDescriptor context;
    msdp_variables_t& msdp_variables = context.variables();
    const std::string payload = msdp_test_table_payload("The \"Pony\" \\ Inn");

    MSDPSetTable(&context.descriptor, eMSDP_ROOM, payload.c_str());
    EXPECT_TRUE(msdp_variables.is_dirty(eMSDP_ROOM));
    EXPECT_EQ(msdp_variables.text(eMSDP_ROOM),
        msdp_wrapped_value(MSDP_TABLE_OPEN, payload, MSDP_TABLE_CLOSE));

    msdp_variables.mark_clean(eMSDP_ROOM);
    const char* stored = msdp_variables.text(eMSDP_ROOM).data();
    MSDPSetTable(&context.descriptor, eMSDP_ROOM, payload.c_str());
    EXPECT_FALSE(msdp_variables.is_dirty(eMSDP_ROOM));
    EXPECT_EQ(msdp_variables.text(eMSDP_ROOM).data(), stored);

    const std::string payloads[] = {
        msdp_test_table_payload("The \"Pony\" \\ In"),
        msdp_test_table_payload("The \"Pony\" \\ Inn"),
        msdp_test_table_payload("The \"Pony\" \\ Inns"),
        msdp_test_table_payload("the \"Pony\" \\ Inn"),
    };
    for (const std::string& changed : payloads) {
        msdp_variables.mark_clean(eMSDP_ROOM);
        MSDPSetTable(&context.descriptor, eMSDP_ROOM, changed.c_str());
        EXPECT_TRUE(msdp_variables.is_dirty(eMSDP_ROOM));
        EXPECT_EQ(msdp_variables.text(eMSDP_ROOM),
            msdp_wrapped_value(MSDP_TABLE_OPEN, changed, MSDP_TABLE_CLOSE));
    }

    // The same payload as an array differs in its markers.
    msdp_variables.mark_clean(eMSDP_ROOM);
    MSDPSetArray(&context.descriptor, eMSDP_ROOM, payloads[3].c_str());
    EXPECT_TRUE(msdp_variables.is_dirty(eMSDP_ROOM));
    EXPECT_EQ(msdp_variables.text(eMSDP_ROOM),
        msdp_wrapped_value(MSDP_ARRAY_OPEN, payloads[3], MSDP_ARRAY_CLOSE));
}

TEST(MSDPProtocol, SetTableStoresAnEmptyValueUnwrappedAndSetArrayAsAnEmptyArray)
{
    MsdpSetterDescriptor context;
    msdp_variables_t& msdp_variables = context.variables();
    const std::string payload = msdp_test_table_payload("Bree");

    MSDPSetTable(&context.descriptor, eMSDP_ROOM, payload.c_str());
    msdp_variables.mark_clean(eMSDP_ROOM);
    MSDPSetTable(&context.descriptor, eMSDP_ROOM, "");
    EXPECT_TRUE(msdp_variables.is_dirty(eMSDP_ROOM));
    EXPECT_EQ(msdp_variables.text(eMSDP_ROOM), "");
    msdp_variables.mark_clean(eMSDP_ROOM);
    MSDPSetTable(&context.descriptor, eMSDP_ROOM, "");
    EXPECT_FALSE(msdp_variables.is_dirty(eMSDP_ROOM));

    MSDPSetArray(&context.descriptor, eMSDP_ROOM_EXITS, "\001n");
    msdp_variables.mark_clean(eMSDP_ROOM_EXITS);
    MSDPSetArray(&context.descriptor, eMSDP_ROOM_EXITS, "");
    EXPECT_TRUE(msdp_variables.is_dirty(eMSDP_ROOM_EXITS));
    EXPECT_EQ(msdp_variables.text(eMSDP_ROOM_EXITS),
        msdp_wrapped_value(MSDP_ARRAY_OPEN, "", MSDP_ARRAY_CLOSE));
    msdp_variables.mark_clean(eMSDP_ROOM_EXITS);
    MSDPSetArray(&context.descriptor, eMSDP_ROOM_EXITS, "");
    EXPECT_FALSE(msdp_variables.is_dirty(eMSDP_ROOM_EXITS));
}

TEST(MSDPProtocol, SetArrayWrapsThePayloadAndKeepsAnUnchangedArray)
{
    MsdpSetterDescriptor context;
    msdp_variables_t& msdp_variables = context.variables();
    std::string payload;
    payload.push_back(static_cast<char>(MSDP_VAL));
    payload += "north";
    payload.push_back(static_cast<char>(MSDP_VAL));
    payload += "east";

    MSDPSetArray(&context.descriptor, eMSDP_ROOM_EXITS, payload.c_str());
    EXPECT_TRUE(msdp_variables.is_dirty(eMSDP_ROOM_EXITS));
    EXPECT_EQ(msdp_variables.text(eMSDP_ROOM_EXITS),
        msdp_wrapped_value(MSDP_ARRAY_OPEN, payload, MSDP_ARRAY_CLOSE));

    msdp_variables.mark_clean(eMSDP_ROOM_EXITS);
    const char* stored = msdp_variables.text(eMSDP_ROOM_EXITS).data();
    MSDPSetArray(&context.descriptor, eMSDP_ROOM_EXITS, payload.c_str());
    EXPECT_FALSE(msdp_variables.is_dirty(eMSDP_ROOM_EXITS));
    EXPECT_EQ(msdp_variables.text(eMSDP_ROOM_EXITS).data(), stored);

    const std::string shorter = payload.substr(0, payload.size() - 1);
    const std::string longer = payload + "s";
    for (const std::string& changed : { shorter, payload, longer }) {
        msdp_variables.mark_clean(eMSDP_ROOM_EXITS);
        MSDPSetArray(&context.descriptor, eMSDP_ROOM_EXITS, changed.c_str());
        EXPECT_TRUE(msdp_variables.is_dirty(eMSDP_ROOM_EXITS));
        EXPECT_EQ(msdp_variables.text(eMSDP_ROOM_EXITS),
            msdp_wrapped_value(MSDP_ARRAY_OPEN, changed, MSDP_ARRAY_CLOSE));
    }

    // The same payload as a table differs in its markers.
    msdp_variables.mark_clean(eMSDP_ROOM_EXITS);
    MSDPSetTable(&context.descriptor, eMSDP_ROOM_EXITS, longer.c_str());
    EXPECT_TRUE(msdp_variables.is_dirty(eMSDP_ROOM_EXITS));
    EXPECT_EQ(msdp_variables.text(eMSDP_ROOM_EXITS),
        msdp_wrapped_value(MSDP_TABLE_OPEN, longer, MSDP_TABLE_CLOSE));
}

TEST(MSDPProtocol, SendsTheStoredBytesOfFilteredStringsAndTables)
{
    ProtocolDescriptor context;
    protocol_t* protocol = context.descriptor.pProtocol;
    disable_all_msdp_reports(protocol);

    MSDPSetString(&context.descriptor, eMSDP_ROOM_NAME, "The \"Pony\"\t\001");
    MSDPSend(&context.descriptor, eMSDP_ROOM_NAME);
    EXPECT_EQ(context.read_output(), expected_msdp_pair("ROOM_NAME", "The \"Pony\"\t"));

    const std::string payload = msdp_test_table_payload("The \"Pony\" \\ Inn");
    MSDPSetTable(&context.descriptor, eMSDP_ROOM, payload.c_str());
    MSDPSend(&context.descriptor, eMSDP_ROOM);
    EXPECT_EQ(context.read_output(), expected_msdp_table_pair("ROOM", payload));
}

TEST(MSDPProtocol, SendsStringAndNumberVariablesAsMSDPPackets)
{
    ProtocolDescriptor context;

    MSDPSetString(&context.descriptor, eMSDP_CHARACTER_NAME, "Aragorn");
    MSDPSend(&context.descriptor, eMSDP_CHARACTER_NAME);
    EXPECT_EQ(context.read_output(), expected_msdp_pair("CHARACTER_NAME", "Aragorn"));

    MSDPSetNumber(&context.descriptor, eMSDP_HEALTH, 87);
    MSDPSend(&context.descriptor, eMSDP_HEALTH);
    EXPECT_EQ(context.read_output(), expected_msdp_pair("HEALTH", "87"));
}

TEST(MSDPProtocol, DoesNotSendMSDPWhenPlayerPreferenceIsDisabled)
{
    ProtocolDescriptor context;
    REMOVE_BIT(context.character.specials2.pref, PRF_MSDP);

    MSDPSetNumber(&context.descriptor, eMSDP_HEALTH, 87);
    MSDPSend(&context.descriptor, eMSDP_HEALTH);

    EXPECT_EQ(context.read_output(), "");
}

TEST(MSDPProtocol, SendHelpersIgnoreMissingDescriptorProtocolOrCharacter)
{
    MSDPSend(nullptr, eMSDP_HEALTH);
    MSDPFlush(nullptr, eMSDP_HEALTH);
    MSDPSendPair(nullptr, "HEALTH", "1");
    MSDPSendList(nullptr, "COMMANDS", "LIST REPORT");

    descriptor_data descriptor_without_protocol {};
    MSDPSend(&descriptor_without_protocol, eMSDP_HEALTH);
    MSDPFlush(&descriptor_without_protocol, eMSDP_HEALTH);
    MSDPSendPair(&descriptor_without_protocol, "HEALTH", "1");
    MSDPSendList(&descriptor_without_protocol, "COMMANDS", "LIST REPORT");

    ProtocolDescriptor context;
    context.descriptor.character = nullptr;
    MSDPSetNumber(&context.descriptor, eMSDP_HEALTH, 87);
    MSDPSend(&context.descriptor, eMSDP_HEALTH);
    feed_msdp_command(&context.descriptor, "SEND", "HEALTH");
    EXPECT_EQ(context.read_output(), "");
}

TEST(MSDPProtocol, SendsATCPFallbackWhenMSDPIsUnavailable)
{
    ProtocolDescriptor context;
    context.descriptor.pProtocol->msdp_enabled = false;
    context.descriptor.pProtocol->atcp_enabled = true;

    MSDPSetNumber(&context.descriptor, eMSDP_HEALTH, 87);
    MSDPSend(&context.descriptor, eMSDP_HEALTH);

    EXPECT_EQ(context.read_output(), expected_atcp_pair("HEALTH", "87"));
}

TEST(MSDPProtocol, SendsListsTablesAndArraysWithMSDPMarkers)
{
    ProtocolDescriptor context;

    MSDPSendList(&context.descriptor, "COMMANDS", "LIST REPORT RESET");
    EXPECT_EQ(context.read_output(),
        expected_msdp_array_pair("COMMANDS", { "LIST", "REPORT", "RESET" }));

    std::string table_payload;
    table_payload.push_back(static_cast<char>(MSDP_VAR));
    table_payload += "VNUM";
    table_payload.push_back(static_cast<char>(MSDP_VAL));
    table_payload += "3001";
    MSDPSetTable(&context.descriptor, eMSDP_ROOM, table_payload.c_str());
    MSDPSend(&context.descriptor, eMSDP_ROOM);

    EXPECT_EQ(context.read_output(), expected_msdp_table_pair("ROOM", table_payload));

    std::string array_payload;
    array_payload.push_back(static_cast<char>(MSDP_VAL));
    array_payload += "n";
    array_payload.push_back(static_cast<char>(MSDP_VAL));
    array_payload += "e";
    MSDPSetArray(&context.descriptor, eMSDP_ROOM_EXITS, array_payload.c_str());
    MSDPSend(&context.descriptor, eMSDP_ROOM_EXITS);

    std::string expected_array;
    expected_array.push_back(static_cast<char>(MSDP_ARRAY_OPEN));
    expected_array += array_payload;
    expected_array.push_back(static_cast<char>(MSDP_ARRAY_CLOSE));
    EXPECT_EQ(context.read_output(), expected_msdp_pair("ROOM_EXITS", expected_array));
}

TEST(MSDPProtocol, SendPairAndListRejectOversizedPayloads)
{
    ProtocolDescriptor context;
    std::string huge_value(MAX_VARIABLE_LENGTH, 'X');

    MSDPSendPair(&context.descriptor, "HEALTH", huge_value.c_str());
    MSDPSendList(&context.descriptor, "COMMANDS", huge_value.c_str());

    EXPECT_EQ(context.read_output(), "");
}

TEST(MSDPProtocol, SendPairAndListDropForbiddenBytesForMSDPAndATCP)
{
    ProtocolDescriptor context;

    MSDPSendPair(&context.descriptor, "PLAY_SOUND", "say \"hi\"\377\n");
    EXPECT_EQ(context.read_output(), expected_msdp_pair("PLAY_SOUND", "say \"hi\"\n"));

    MSDPSendList(&context.descriptor, "COMMANDS", "LIST \"RE\005PORT\"");
    EXPECT_EQ(
        context.read_output(), expected_msdp_array_pair("COMMANDS", { "LIST", "\"REPORT\"" }));

    context.descriptor.pProtocol->msdp_enabled = false;
    context.descriptor.pProtocol->atcp_enabled = true;

    MSDPSendPair(&context.descriptor, "PLAY_SOUND", "say \"hi\"\377\n");
    EXPECT_EQ(context.read_output(), expected_atcp_pair("PLAY_SOUND", "say \"hi\"\n"));

    MSDPSendList(&context.descriptor, "COMMANDS", "LIST \"RE\005PORT\"");
    EXPECT_EQ(context.read_output(), expected_atcp_pair("COMMANDS", "LIST \"REPORT\""));
}

TEST(MSDPProtocol, SendListSendsAnEmptyListAsAnArrayWithNoElementOrAnEmptyAtcpValue)
{
    ProtocolDescriptor context;

    MSDPSendList(&context.descriptor, "REPORTED_VARIABLES", "");
    EXPECT_EQ(context.read_output(), expected_msdp_array_pair("REPORTED_VARIABLES", {}));

    // Nothing is left once the forbidden bytes are dropped, so the list is empty.
    MSDPSendList(&context.descriptor, "REPORTED_VARIABLES", "\005\377");
    EXPECT_EQ(context.read_output(), expected_msdp_array_pair("REPORTED_VARIABLES", {}));

    context.descriptor.pProtocol->msdp_enabled = false;
    context.descriptor.pProtocol->atcp_enabled = true;

    MSDPSendList(&context.descriptor, "REPORTED_VARIABLES", "");
    EXPECT_EQ(context.read_output(), expected_atcp_pair("REPORTED_VARIABLES", ""));
}

TEST(MSDPProtocol, SendPairMeasuresItsLimitWithTheFilteredValue)
{
    ProtocolDescriptor context;
    // The framing allowance MSDPSendPair's limit adds to the variable and value lengths.
    constexpr std::size_t packet_overhead = 12;
    const std::string variable = "HEALTH";
    const std::size_t largest_filtered_value
        = MAX_VARIABLE_LENGTH - 1 - variable.size() - packet_overhead;
    // The forbidden bytes are dropped, so the raw value is longer than what is sent.
    const std::string padding(largest_filtered_value, 'X');
    const std::string largest_value = padding + "\001\377";

    MSDPSendPair(&context.descriptor, variable.c_str(), largest_value.c_str());
    EXPECT_EQ(context.read_output(), expected_msdp_pair(variable, padding));

    const std::string one_too_long = "X" + largest_value;
    MSDPSendPair(&context.descriptor, variable.c_str(), one_too_long.c_str());
    EXPECT_EQ(context.read_output(), "");
}

TEST(MSDPProtocol, AValueHoldingByte255IsSentWithoutIt)
{
    ProtocolDescriptor context;
    disable_all_msdp_reports(context.descriptor.pProtocol);
    // A latin-1 name holding y with diaeresis, byte 255, which is IAC on the wire.
    const std::string latin1_name = "Th\xffoden";

    MSDPSetString(&context.descriptor, eMSDP_ROOM_NAME, latin1_name.c_str());
    MSDPSend(&context.descriptor, eMSDP_ROOM_NAME);
    EXPECT_EQ(context.read_output(), expected_msdp_pair("ROOM_NAME", "Thoden"));

    std::string table_payload;
    table_payload.push_back(static_cast<char>(MSDP_VAR));
    table_payload += "NAME";
    table_payload.push_back(static_cast<char>(MSDP_VAL));
    MSDPAppendSanitized(table_payload, latin1_name.c_str());
    MSDPSetTable(&context.descriptor, eMSDP_ROOM, table_payload.c_str());
    MSDPSend(&context.descriptor, eMSDP_ROOM);
    EXPECT_EQ(context.read_output(),
        expected_msdp_table_pair("ROOM", msdp_test_table_payload("Thoden")));

    MSDPSendList(&context.descriptor, "GROUP_NAMES", ("Aragorn " + latin1_name).c_str());
    EXPECT_EQ(context.read_output(),
        expected_msdp_array_pair("GROUP_NAMES", { "Aragorn", "Thoden" }));
}

TEST(MSDPProtocol, PublicSetHelpersIgnoreInvalidVariables)
{
    ProtocolDescriptor context;

    /* Clear the priming flag so a dirty CHARACTER_NAME below could only come
       from one of the invalid-variable calls. */
    context.descriptor.pProtocol->variables.mark_clean(eMSDP_CHARACTER_NAME);

    EXPECT_FALSE(MSDPIsValidVariable(eMSDP_NONE));
    EXPECT_FALSE(MSDPIsValidVariable(eMSDP_MAX));

    MSDPSetNumber(&context.descriptor, eMSDP_MAX, 99);
    MSDPSetNumber(&context.descriptor, eMSDP_NONE, 99);
    MSDPSetString(&context.descriptor, eMSDP_MAX, "ignored");
    MSDPSetString(&context.descriptor, eMSDP_NONE, "ignored");
    MSDPSetTable(&context.descriptor, eMSDP_MAX, "ignored");
    MSDPSetTable(&context.descriptor, eMSDP_NONE, "ignored");
    MSDPSetArray(&context.descriptor, eMSDP_MAX, "ignored");
    MSDPSetArray(&context.descriptor, eMSDP_NONE, "ignored");

    EXPECT_EQ(context.read_output(), "");
    EXPECT_EQ(context.descriptor.pProtocol->variables.text(eMSDP_CHARACTER_NAME), "");
    EXPECT_FALSE(context.descriptor.pProtocol->variables.is_dirty(eMSDP_CHARACTER_NAME));
}

// What one caller bug logged on its first and its second call.
struct CallerBugLogs {
    std::string first; // The stderr text the first call wrote.
    std::string second; // The stderr text the second call wrote.
};

// Forgets the caller bugs already logged, then makes call twice with stderr captured each time.
template <typename Call>
CallerBugLogs log_two_calls(Call call)
{
    ProtocolClearLoggedCallerBugs();
    CallerBugLogs logs;
    testing::internal::CaptureStderr();
    call();
    logs.first = testing::internal::GetCapturedStderr();
    testing::internal::CaptureStderr();
    call();
    logs.second = testing::internal::GetCapturedStderr();
    return logs;
}

// Expects the first call to have logged one line holding bug_text, and the second nothing.
void expect_logged_once(const CallerBugLogs& logs, const std::string& bug_text)
{
    EXPECT_EQ(std::count(logs.first.begin(), logs.first.end(), '\n'), 1) << logs.first;
    EXPECT_NE(logs.first.find(bug_text), std::string::npos) << logs.first;
    EXPECT_EQ(logs.second, "");
}

// The text a caller bug about a valid variable logs: its name and index, then the problem.
std::string variable_bug_text(
    std::string_view function, std::string_view name, variable_t variable, std::string_view problem)
{
    std::string text(function);
    text += ": ";
    text += name;
    text += " (" + std::to_string(variable) + ") ";
    text += problem;
    return text;
}

TEST(MSDPCallerBugs, SetNumberLogsAnInvalidOrStringVariableOnce)
{
    ScopedDescriptorList descriptor_list_scope;
    MsdpSetterDescriptor context;

    const CallerBugLogs invalid_logs = log_two_calls(
        [&context]() -> void { MSDPSetNumber(&context.descriptor, eMSDP_MAX, 1); });
    expect_logged_once(invalid_logs,
        "MSDPSetNumber: variable " + std::to_string(eMSDP_MAX) + " is not an MSDP variable.");

    const CallerBugLogs string_logs = log_two_calls(
        [&context]() -> void { MSDPSetNumber(&context.descriptor, eMSDP_CHARACTER_NAME, 1); });
    expect_logged_once(string_logs,
        variable_bug_text("MSDPSetNumber", "CHARACTER_NAME", eMSDP_CHARACTER_NAME,
            "holds text, not a number."));
}

TEST(MSDPCallerBugs, EachVariableIsLoggedOnceButInvalidVariablesShareOneLog)
{
    ScopedDescriptorList descriptor_list_scope;
    MsdpSetterDescriptor context;
    ProtocolClearLoggedCallerBugs();
    MSDPSetNumber(&context.descriptor, eMSDP_CHARACTER_NAME, 1);
    MSDPSetNumber(&context.descriptor, eMSDP_MAX, 1);

    testing::internal::CaptureStderr();
    MSDPSetNumber(&context.descriptor, eMSDP_SERVER_ID, 1);
    MSDPSetNumber(&context.descriptor, eMSDP_NONE, 1);
    const std::string logged = testing::internal::GetCapturedStderr();

    EXPECT_EQ(std::count(logged.begin(), logged.end(), '\n'), 1) << logged;
    EXPECT_NE(logged.find(variable_bug_text("MSDPSetNumber", "SERVER_ID", eMSDP_SERVER_ID,
                  "holds text, not a number.")),
        std::string::npos)
        << logged;
}

TEST(MSDPCallerBugs, SetStringLogsAnInvalidOrNumberVariableOrANullValueOnce)
{
    ScopedDescriptorList descriptor_list_scope;
    MsdpSetterDescriptor context;

    const CallerBugLogs invalid_logs = log_two_calls(
        [&context]() -> void { MSDPSetString(&context.descriptor, eMSDP_NONE, "text"); });
    expect_logged_once(invalid_logs,
        "MSDPSetString: variable " + std::to_string(eMSDP_NONE) + " is not an MSDP variable.");

    const CallerBugLogs number_logs = log_two_calls(
        [&context]() -> void { MSDPSetString(&context.descriptor, eMSDP_HEALTH, "text"); });
    expect_logged_once(number_logs,
        variable_bug_text("MSDPSetString", "HEALTH", eMSDP_HEALTH, "holds a number, not text."));

    const char* null_value = nullptr;
    const CallerBugLogs null_logs = log_two_calls([&context, null_value]() -> void {
        MSDPSetString(&context.descriptor, eMSDP_CHARACTER_NAME, null_value);
    });
    expect_logged_once(null_logs,
        variable_bug_text("MSDPSetString", "CHARACTER_NAME", eMSDP_CHARACTER_NAME,
            "was given a null value."));
}

TEST(MSDPCallerBugs, SetTableAndArrayLogAnInvalidOrNumberVariableOrANullValueOnce)
{
    ScopedDescriptorList descriptor_list_scope;
    MsdpSetterDescriptor context;
    const char* null_value = nullptr;

    const CallerBugLogs table_invalid_logs = log_two_calls(
        [&context]() -> void { MSDPSetTable(&context.descriptor, eMSDP_MAX, "table"); });
    expect_logged_once(table_invalid_logs,
        "MSDPSetTable: variable " + std::to_string(eMSDP_MAX) + " is not an MSDP variable.");

    const CallerBugLogs table_number_logs = log_two_calls(
        [&context]() -> void { MSDPSetTable(&context.descriptor, eMSDP_HEALTH, ""); });
    expect_logged_once(table_number_logs,
        variable_bug_text("MSDPSetTable", "HEALTH", eMSDP_HEALTH, "holds a number, not text."));

    const CallerBugLogs table_null_logs = log_two_calls([&context, null_value]() -> void {
        MSDPSetTable(&context.descriptor, eMSDP_ROOM, null_value);
    });
    expect_logged_once(table_null_logs,
        variable_bug_text("MSDPSetTable", "ROOM", eMSDP_ROOM, "was given a null value."));

    const CallerBugLogs array_invalid_logs = log_two_calls(
        [&context]() -> void { MSDPSetArray(&context.descriptor, eMSDP_NONE, "array"); });
    expect_logged_once(array_invalid_logs,
        "MSDPSetArray: variable " + std::to_string(eMSDP_NONE) + " is not an MSDP variable.");

    const CallerBugLogs array_number_logs = log_two_calls(
        [&context]() -> void { MSDPSetArray(&context.descriptor, eMSDP_HEALTH, "array"); });
    expect_logged_once(array_number_logs,
        variable_bug_text("MSDPSetArray", "HEALTH", eMSDP_HEALTH, "holds a number, not text."));

    const CallerBugLogs array_null_logs = log_two_calls([&context, null_value]() -> void {
        MSDPSetArray(&context.descriptor, eMSDP_ROOM_EXITS, null_value);
    });
    expect_logged_once(array_null_logs,
        variable_bug_text(
            "MSDPSetArray", "ROOM_EXITS", eMSDP_ROOM_EXITS, "was given a null value."));
}

TEST(MSDPCallerBugs, FlushAndSendLogAnInvalidVariableOnce)
{
    ScopedDescriptorList descriptor_list_scope;
    MsdpSetterDescriptor context;

    const CallerBugLogs flush_logs
        = log_two_calls([&context]() -> void { MSDPFlush(&context.descriptor, eMSDP_MAX); });
    expect_logged_once(flush_logs,
        "MSDPFlush: variable " + std::to_string(eMSDP_MAX) + " is not an MSDP variable.");

    const CallerBugLogs send_logs = log_two_calls(
        [&context]() -> void { EXPECT_FALSE(MSDPSend(&context.descriptor, eMSDP_NONE)); });
    expect_logged_once(send_logs,
        "MSDPSend: variable " + std::to_string(eMSDP_NONE) + " is not an MSDP variable.");
}

TEST(MSDPCallerBugs, SendPairAndListLogANullNameOrValueOnce)
{
    ScopedDescriptorList descriptor_list_scope;
    MsdpSetterDescriptor context;
    const char* null_text = nullptr;

    const CallerBugLogs pair_logs = log_two_calls([&context, null_text]() -> void {
        MSDPSendPair(&context.descriptor, null_text, "1");
        MSDPSendPair(&context.descriptor, "HEALTH", null_text);
    });
    expect_logged_once(pair_logs, "MSDPSendPair: null name or value.");

    const CallerBugLogs list_logs = log_two_calls([&context, null_text]() -> void {
        MSDPSendList(&context.descriptor, null_text, "LIST");
        MSDPSendList(&context.descriptor, "COMMANDS", null_text);
    });
    expect_logged_once(list_logs, "MSDPSendList: null name or value.");
}

TEST(MSDPCallerBugs, MxpSendTagLogsANullOrOverlongTagOnce)
{
    ScopedDescriptorList descriptor_list_scope;
    MsdpSetterDescriptor context;
    const char* null_tag = nullptr;

    const CallerBugLogs null_logs = log_two_calls(
        [&context, null_tag]() -> void { MXPSendTag(&context.descriptor, null_tag); });
    expect_logged_once(null_logs, "MXPSendTag: null tag.");

    const std::string too_long_tag = "<" + std::string(998, 'B') + ">";
    const CallerBugLogs long_logs = log_two_calls(
        [&context, &too_long_tag]() -> void { MXPSendTag(&context.descriptor, too_long_tag); });
    expect_logged_once(long_logs, "MXPSendTag: tag of 1000 characters (limit 999).");
}

TEST(MSDPCallerBugs, AMissingDescriptorProtocolOrCharacterLogsNothing)
{
    ScopedDescriptorList descriptor_list_scope;
    descriptor_data descriptor_without_protocol { };
    // A descriptor with a protocol and no character; with no socket, a send counts as written.
    MsdpSetterDescriptor without_character;
    ProtocolClearLoggedCallerBugs();

    const descriptor_data* const descriptors[]
        = { nullptr, &descriptor_without_protocol, &without_character.descriptor };

    testing::internal::CaptureStderr();
    for (const descriptor_data* descriptor : descriptors) {
        MSDPSetNumber(descriptor, eMSDP_HEALTH, 1);
        MSDPSetString(descriptor, eMSDP_CHARACTER_NAME, "Aragorn");
        MSDPSetTable(descriptor, eMSDP_ROOM, "table");
        MSDPSetArray(descriptor, eMSDP_ROOM_EXITS, "array");
        MSDPFlush(descriptor, eMSDP_HEALTH);
        MSDPSend(descriptor, eMSDP_HEALTH);
        MSDPSendPair(descriptor, "HEALTH", "1");
        MSDPSendList(descriptor, "COMMANDS", "LIST");
        MXPSendTag(descriptor, "<B>");
    }
    const std::string logged = testing::internal::GetCapturedStderr();

    EXPECT_EQ(logged, "");
}

TEST(MSDPProtocol, UpdateFlushesOnlyDirtyReportedVariables)
{
    ProtocolDescriptor context;

    for (int i = eMSDP_NONE + 1; i < eMSDP_MAX; ++i)
        context.descriptor.pProtocol->variables.set_reported(static_cast<variable_t>(i), false);

    context.descriptor.pProtocol->variables.set_reported(eMSDP_HEALTH, true);
    context.descriptor.pProtocol->variables.set_reported(eMSDP_MANA, true);
    MSDPSetNumber(&context.descriptor, eMSDP_HEALTH, 45);
    MSDPSetNumber(&context.descriptor, eMSDP_MANA, 12);
    MSDPSetNumber(&context.descriptor, eMSDP_MOVEMENT, 77);

    MSDPUpdate(&context.descriptor);

    EXPECT_EQ(context.read_output(),
        expected_msdp_pair("HEALTH", "45") + expected_msdp_pair("MANA", "12"));
    EXPECT_FALSE(context.descriptor.pProtocol->variables.is_dirty(eMSDP_HEALTH));
    EXPECT_FALSE(context.descriptor.pProtocol->variables.is_dirty(eMSDP_MANA));
    EXPECT_TRUE(context.descriptor.pProtocol->variables.is_dirty(eMSDP_MOVEMENT));
}

TEST(MSDPProtocol, FlushSendsOnlyTheRequestedDirtyReportedVariable)
{
    ProtocolDescriptor context;
    report_msdp_variables(context.descriptor.pProtocol, { eMSDP_HEALTH, eMSDP_MANA });

    MSDPSetNumber(&context.descriptor, eMSDP_HEALTH, 45);
    MSDPSetNumber(&context.descriptor, eMSDP_MANA, 12);

    MSDPFlush(&context.descriptor, eMSDP_HEALTH);

    EXPECT_EQ(context.read_output(), expected_msdp_pair("HEALTH", "45"));
    EXPECT_FALSE(context.descriptor.pProtocol->variables.is_dirty(eMSDP_HEALTH));
    EXPECT_TRUE(context.descriptor.pProtocol->variables.is_dirty(eMSDP_MANA));
}

TEST(MSDPProtocol, ParsesReportUnreportResetAndSendCommands)
{
    ProtocolDescriptor context;

    context.descriptor.pProtocol->variables.set_reported(eMSDP_HEALTH, false);
    feed_msdp_command(&context.descriptor, "REPORT", "HEALTH");
    EXPECT_TRUE(context.descriptor.pProtocol->variables.is_reported(eMSDP_HEALTH));
    EXPECT_TRUE(context.descriptor.pProtocol->variables.is_dirty(eMSDP_HEALTH));

    context.read_output();
    MSDPSetNumber(&context.descriptor, eMSDP_HEALTH, 75);
    feed_msdp_command(&context.descriptor, "SEND", "HEALTH");
    EXPECT_EQ(context.read_output(), expected_msdp_pair("HEALTH", "75"));

    feed_msdp_command(&context.descriptor, "UNREPORT", "HEALTH");
    EXPECT_FALSE(context.descriptor.pProtocol->variables.is_reported(eMSDP_HEALTH));
    EXPECT_FALSE(context.descriptor.pProtocol->variables.is_dirty(eMSDP_HEALTH));

    const char* reset_targets[] = { "REPORTED_VARIABLES", "REPORTABLE_VARIABLES", "VARIABLES" };
    for (const char* reset_target : reset_targets) {
        context.descriptor.pProtocol->variables.set_reported(eMSDP_HEALTH, true);
        context.descriptor.pProtocol->variables.set_reported(eMSDP_MANA, true);
        context.descriptor.pProtocol->variables.mark_dirty(eMSDP_HEALTH);
        context.descriptor.pProtocol->variables.mark_dirty(eMSDP_MANA);
        feed_msdp_command(&context.descriptor, "RESET", reset_target);
        EXPECT_FALSE(context.descriptor.pProtocol->variables.is_reported(eMSDP_HEALTH))
            << reset_target;
        EXPECT_FALSE(context.descriptor.pProtocol->variables.is_reported(eMSDP_MANA))
            << reset_target;
        EXPECT_FALSE(context.descriptor.pProtocol->variables.is_dirty(eMSDP_HEALTH))
            << reset_target;
        EXPECT_FALSE(context.descriptor.pProtocol->variables.is_dirty(eMSDP_MANA)) << reset_target;
    }
}

TEST(MSDPProtocol, ListsCommandsAndReportedVariables)
{
    ProtocolDescriptor context;

    feed_msdp_command(&context.descriptor, "LIST", "COMMANDS");
    EXPECT_EQ(context.read_output(),
        expected_msdp_array_pair("COMMANDS", { "LIST", "REPORT", "RESET", "SEND", "UNREPORT" }));

    for (int i = eMSDP_NONE + 1; i < eMSDP_MAX; ++i)
        context.descriptor.pProtocol->variables.set_reported(static_cast<variable_t>(i), false);
    context.descriptor.pProtocol->variables.set_reported(eMSDP_HEALTH, true);
    context.descriptor.pProtocol->variables.set_reported(eMSDP_MANA, true);

    feed_msdp_command(&context.descriptor, "LIST", "REPORTED_VARIABLES");
    EXPECT_EQ(context.read_output(),
        expected_msdp_array_pair("REPORTED_VARIABLES", { "HEALTH", "MANA" }));
}

TEST(MSDPProtocol, ANewConnectionAndAResetListNoReportedVariable)
{
    ProtocolDescriptor context;
    const std::string no_reported_variable = expected_msdp_array_pair("REPORTED_VARIABLES", {});

    feed_msdp_command(&context.descriptor, "LIST", "REPORTED_VARIABLES");
    EXPECT_EQ(context.read_output(), no_reported_variable);

    feed_msdp_command(&context.descriptor, "REPORT", "HEALTH");
    feed_msdp_command(&context.descriptor, "RESET", "REPORTED_VARIABLES");
    feed_msdp_command(&context.descriptor, "LIST", "REPORTED_VARIABLES");
    EXPECT_EQ(context.read_output(), no_reported_variable);
}

TEST(MSDPProtocol, ListsReportableAndSendableVariablesWithoutAnEmptyName)
{
    ProtocolDescriptor context;

    for (const std::string list_name : { "REPORTABLE_VARIABLES", "SENDABLE_VARIABLES" }) {
        feed_msdp_command(&context.descriptor, "LIST", list_name);
        const std::string list_output = context.read_output();
        const std::string expected_start = expected_msdp_array_start(list_name, "CHARACTER_NAME");

        const std::string list_start = list_output.substr(0, expected_start.size());
        EXPECT_EQ(list_start, expected_start) << list_output;
        EXPECT_FALSE(output_contains_empty_array_element(list_output)) << list_output;
    }
}

TEST(MSDPProtocol, ListsConfigurableAndGuiVariables)
{
    ProtocolDescriptor context;

    feed_msdp_command(&context.descriptor, "LIST", "LISTS");
    EXPECT_EQ(context.read_output(),
        expected_msdp_array_pair("LISTS",
            { "COMMANDS", "LISTS", "CONFIGURABLE_VARIABLES", "REPORTABLE_VARIABLES",
                "REPORTED_VARIABLES", "SENDABLE_VARIABLES", "GUI_VARIABLES" }));

    feed_msdp_command(&context.descriptor, "LIST", "SENDABLE_VARIABLES");
    std::string sendable_output = context.read_output();
    EXPECT_TRUE(output_contains_array_value(sendable_output, "CHARACTER_NAME")) << sendable_output;
    EXPECT_TRUE(output_contains_array_value(sendable_output, "HEALTH")) << sendable_output;
    EXPECT_TRUE(output_contains_array_value(sendable_output, "GROUP")) << sendable_output;
    EXPECT_FALSE(output_contains_array_value(sendable_output, "BUTTON_1")) << sendable_output;

    feed_msdp_command(&context.descriptor, "LIST", "REPORTABLE_VARIABLES");
    std::string reportable_output = context.read_output();
    EXPECT_TRUE(output_contains_array_value(reportable_output, "CHARACTER_NAME")) << reportable_output;
    EXPECT_TRUE(output_contains_array_value(reportable_output, "HEALTH")) << reportable_output;
    EXPECT_TRUE(output_contains_array_value(reportable_output, "GROUP")) << reportable_output;
    EXPECT_FALSE(output_contains_array_value(reportable_output, "BUTTON_1")) << reportable_output;

    feed_msdp_command(&context.descriptor, "LIST", "CONFIGURABLE_VARIABLES");
    EXPECT_EQ(context.read_output(),
        expected_msdp_array_pair("CONFIGURABLE_VARIABLES",
            { "CLIENT_NAME", "CLIENT_VERSION", "PLUGIN_ID", "ANSI_COLORS",
                "XTERM_256_COLORS", "UTF_8", "SOUND", "MXP" }));

    feed_msdp_command(&context.descriptor, "LIST", "GUI_VARIABLES");
    EXPECT_EQ(context.read_output(),
        expected_msdp_array_pair("GUI_VARIABLES",
            { "BUTTON_1", "BUTTON_2", "BUTTON_3", "BUTTON_4", "BUTTON_5",
                "GAUGE_1", "GAUGE_2", "GAUGE_3", "GAUGE_4", "GAUGE_5" }));
}

TEST(MSDPProtocol, ConfigurableVariablesValidateRangeLengthAndWriteOnceRules)
{
    ProtocolDescriptor context;

    feed_msdp_command(&context.descriptor, "XTERM_256_COLORS", "1");
    EXPECT_EQ(context.descriptor.pProtocol->variables.number(eMSDP_XTERM_256_COLORS), 1);

    feed_msdp_command(&context.descriptor, "XTERM_256_COLORS", "abc");
    EXPECT_EQ(context.descriptor.pProtocol->variables.number(eMSDP_XTERM_256_COLORS), 1);

    feed_msdp_command(&context.descriptor, "XTERM_256_COLORS", "-1");
    EXPECT_EQ(context.descriptor.pProtocol->variables.number(eMSDP_XTERM_256_COLORS), 1);

    feed_msdp_command(&context.descriptor, "XTERM_256_COLORS", "");
    EXPECT_EQ(context.descriptor.pProtocol->variables.number(eMSDP_XTERM_256_COLORS), 1);

    feed_msdp_command(&context.descriptor, "XTERM_256_COLORS", "2");
    EXPECT_EQ(context.descriptor.pProtocol->variables.number(eMSDP_XTERM_256_COLORS), 1);

    std::string hostile_plugin_id;
    hostile_plugin_id.push_back(static_cast<char>(0xff));
    hostile_plugin_id += "\007RotS";
    feed_msdp_command(&context.descriptor, "PLUGIN_ID", hostile_plugin_id);
    EXPECT_EQ(context.descriptor.pProtocol->variables.text(eMSDP_PLUGIN_ID), "RotS");
    feed_msdp_command(&context.descriptor, "PLUGIN_ID", "\007");
    EXPECT_EQ(context.descriptor.pProtocol->variables.text(eMSDP_PLUGIN_ID), "RotS");

    feed_msdp_command(&context.descriptor, "PLUGIN_ID", std::string(48, 'A'));
    EXPECT_EQ(context.descriptor.pProtocol->variables.text(eMSDP_PLUGIN_ID),
        "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA");

    feed_msdp_command(&context.descriptor, "CLIENT_NAME", "Mudlet");
    EXPECT_EQ(context.descriptor.pProtocol->variables.text(eMSDP_CLIENT_NAME), "Mudlet");
    feed_msdp_command(&context.descriptor, "CLIENT_NAME", "TinTin");
    EXPECT_EQ(context.descriptor.pProtocol->variables.text(eMSDP_CLIENT_NAME), "Mudlet");
}

TEST(MSDPProtocol, UnknownCommandsAndVariablesDoNotChangeKnownState)
{
    ProtocolDescriptor context;

    context.descriptor.pProtocol->variables.set_reported(eMSDP_HEALTH, false);
    context.descriptor.pProtocol->variables.mark_clean(eMSDP_HEALTH);
    feed_msdp_command(&context.descriptor, "REPORT", "NOT_A_VARIABLE");
    feed_msdp_command(&context.descriptor, "NOT_A_COMMAND", "HEALTH");

    EXPECT_FALSE(context.descriptor.pProtocol->variables.is_reported(eMSDP_HEALTH));
    EXPECT_FALSE(context.descriptor.pProtocol->variables.is_dirty(eMSDP_HEALTH));
    EXPECT_EQ(context.read_output(), "");
}

TEST(MSDPProtocol, IgnoresMalformedAndOversizedSubnegotiationInput)
{
    ProtocolDescriptor context;
    char output[MAX_INPUT_LENGTH] = { '\0' };

    context.descriptor.pProtocol->variables.set_reported(eMSDP_HEALTH, false);
    feed_msdp_command(&context.descriptor, "REPORT", "");
    EXPECT_FALSE(context.descriptor.pProtocol->variables.is_reported(eMSDP_HEALTH));

    std::string oversized_value = "HEALTH";
    oversized_value.append(120, 'X');
    feed_msdp_command(&context.descriptor, "REPORT", oversized_value);
    EXPECT_FALSE(context.descriptor.pProtocol->variables.is_reported(eMSDP_HEALTH));

    std::string truncated = msdp_packet(msdp_pair_payload("REPORT", "HEALTH"));
    truncated.resize(truncated.size() - 2);
    feed_protocol_input(&context.descriptor, truncated, output);

    EXPECT_STREQ(output, "");
    EXPECT_EQ(context.descriptor.pProtocol->read_mode, input_mode::subnegotiation);
    EXPECT_FALSE(context.descriptor.pProtocol->variables.is_reported(eMSDP_HEALTH));
    EXPECT_EQ(context.read_output(), "");

    std::string terminator;
    terminator.push_back(static_cast<char>(IAC));
    terminator.push_back(static_cast<char>(SE));
    feed_protocol_input(&context.descriptor, terminator, output);

    EXPECT_STREQ(output, "");
    EXPECT_EQ(context.descriptor.pProtocol->read_mode, input_mode::text);
    EXPECT_TRUE(context.descriptor.pProtocol->variables.is_reported(eMSDP_HEALTH));
}

TEST(MSDPProtocol, IgnoresMalformedMarkerOrderWithoutUsingStalePairs)
{
    ProtocolDescriptor context;

    context.descriptor.pProtocol->variables.set_reported(eMSDP_HEALTH, false);

    std::string value_without_variable;
    value_without_variable.push_back(static_cast<char>(MSDP_VAL));
    value_without_variable += "HEALTH";
    char output[MAX_INPUT_LENGTH] = { '\0' };
    feed_protocol_input(&context.descriptor, msdp_packet(value_without_variable), output);
    EXPECT_FALSE(context.descriptor.pProtocol->variables.is_reported(eMSDP_HEALTH));

    output[0] = '\0';
    std::string repeated_variable;
    repeated_variable.push_back(static_cast<char>(MSDP_VAR));
    repeated_variable += "REPORT";
    repeated_variable.push_back(static_cast<char>(MSDP_VAR));
    repeated_variable += "UNREPORT";
    repeated_variable.push_back(static_cast<char>(MSDP_VAL));
    repeated_variable += "HEALTH";
    feed_protocol_input(&context.descriptor, msdp_packet(repeated_variable), output);

    EXPECT_STREQ(output, "");
    EXPECT_FALSE(context.descriptor.pProtocol->variables.is_reported(eMSDP_HEALTH));
    EXPECT_FALSE(context.descriptor.pProtocol->variables.is_dirty(eMSDP_HEALTH));
    EXPECT_EQ(context.read_output(), "");
}

TEST(MSDPProtocol, AnArrayArgumentActsOnEveryElement)
{
    ProtocolDescriptor context;
    msdp_variables_t& variables = context.descriptor.pProtocol->variables;
    disable_all_msdp_reports(context.descriptor.pProtocol);
    const std::string health_and_mana = msdp_array_value({ "HEALTH", "MANA" });

    feed_msdp_command(&context.descriptor, "REPORT", health_and_mana);
    EXPECT_TRUE(variables.is_reported(eMSDP_HEALTH));
    EXPECT_TRUE(variables.is_reported(eMSDP_MANA));

    feed_msdp_command(&context.descriptor, "UNREPORT", health_and_mana);
    EXPECT_FALSE(variables.is_reported(eMSDP_HEALTH));
    EXPECT_FALSE(variables.is_reported(eMSDP_MANA));

    MSDPSetNumber(&context.descriptor, eMSDP_HEALTH, 45);
    MSDPSetNumber(&context.descriptor, eMSDP_MANA, 12);
    feed_msdp_command(&context.descriptor, "SEND", health_and_mana);
    const std::string expected_health = expected_msdp_pair("HEALTH", "45");
    const std::string expected_mana = expected_msdp_pair("MANA", "12");
    EXPECT_EQ(context.read_output(), expected_health + expected_mana);

    const std::string two_lists = msdp_array_value({ "COMMANDS", "LISTS" });
    feed_msdp_command(&context.descriptor, "LIST", two_lists);
    const std::string list_output = context.read_output();
    const std::string commands_start = expected_msdp_array_start("COMMANDS", "LIST");
    const std::string lists_start = expected_msdp_array_start("LISTS", "COMMANDS");
    EXPECT_EQ(list_output.find(commands_start), 0U) << list_output;
    EXPECT_NE(list_output.find(lists_start), std::string::npos) << list_output;

    variables.set_reported(eMSDP_HEALTH, true);
    const std::string reset_lists = msdp_array_value({ "NOT_A_LIST", "REPORTED_VARIABLES" });
    feed_msdp_command(&context.descriptor, "RESET", reset_lists);
    EXPECT_FALSE(variables.is_reported(eMSDP_HEALTH));
}

TEST(MSDPProtocol, ClientNameNamesTheClient)
{
    ProtocolDescriptor context;

    feed_msdp_command(&context.descriptor, "CLIENT_NAME", "Mudlet");

    EXPECT_EQ(context.descriptor.pProtocol->variables.text(eMSDP_CLIENT_NAME), "Mudlet");
}

TEST(MSDPProtocol, ClientIdNamesTheClient)
{
    ProtocolDescriptor context;

    feed_msdp_command(&context.descriptor, "CLIENT_ID", "Mudlet");

    EXPECT_EQ(context.descriptor.pProtocol->variables.text(eMSDP_CLIENT_NAME), "Mudlet");
}

TEST(MSDPProtocol, ClientIdIsAnotherNameForClientNameInSendReportAndUnreport)
{
    ProtocolDescriptor context;
    msdp_variables_t& variables = context.descriptor.pProtocol->variables;
    disable_all_msdp_reports(context.descriptor.pProtocol);
    feed_msdp_command(&context.descriptor, "CLIENT_NAME", "Mudlet");

    feed_msdp_command(&context.descriptor, "SEND", "CLIENT_ID");
    EXPECT_EQ(context.read_output(), expected_msdp_pair("CLIENT_NAME", "Mudlet"));

    feed_msdp_command(&context.descriptor, "REPORT", "CLIENT_ID");
    EXPECT_TRUE(variables.is_reported(eMSDP_CLIENT_NAME));
    EXPECT_EQ(context.read_output(), expected_msdp_pair("CLIENT_NAME", "Mudlet"));

    feed_msdp_command(&context.descriptor, "UNREPORT", "CLIENT_ID");
    EXPECT_FALSE(variables.is_reported(eMSDP_CLIENT_NAME));
}

TEST(MSDPProtocol, CommandAndVariableNamesAreMatchedIgnoringCase)
{
    ProtocolDescriptor context;
    disable_all_msdp_reports(context.descriptor.pProtocol);

    feed_msdp_command(&context.descriptor, "report", "health");
    EXPECT_TRUE(context.descriptor.pProtocol->variables.is_reported(eMSDP_HEALTH));

    feed_msdp_command(&context.descriptor, "Client_Id", "Mudlet");
    EXPECT_EQ(context.descriptor.pProtocol->variables.text(eMSDP_CLIENT_NAME), "Mudlet");
}

TEST(MSDPProtocol, KnownNamesAreCarriedOutAmongUnknownOnes)
{
    const std::vector<std::string> names = { "FOO", "HEALTH", "BAR", "MANA" };
    const std::pair<const char*, std::string> value_forms[] = {
        { "repeated MSDP_VAL", msdp_repeated_values(names) },
        { "an array", msdp_array_value(names) },
    };

    for (const std::pair<const char*, std::string>& value_form : value_forms) {
        SCOPED_TRACE(value_form.first);
        const std::string& values = value_form.second;
        ProtocolDescriptor context;
        msdp_variables_t& variables = context.descriptor.pProtocol->variables;
        disable_all_msdp_reports(context.descriptor.pProtocol);

        feed_msdp_command(&context.descriptor, "REPORT", values);

        EXPECT_TRUE(variables.is_reported(eMSDP_HEALTH));
        EXPECT_TRUE(variables.is_reported(eMSDP_MANA));
    }
}

TEST(MSDPProtocol, ATableValueIsSkippedWholeAndTheValuesAfterItAreCarriedOut)
{
    ProtocolDescriptor context;
    msdp_variables_t& variables = context.descriptor.pProtocol->variables;
    disable_all_msdp_reports(context.descriptor.pProtocol);

    const std::string health_payload = msdp_pair_payload("NAME", "HEALTH");
    const std::string health_table = msdp_table_value(health_payload);
    const std::string movement_array = msdp_array_value({ "MOVEMENT" });
    const std::string nested_payload = msdp_pair_payload("VALUES", health_table + movement_array);
    const std::string nested_table = msdp_table_value(nested_payload);
    std::string values = health_table;
    values.push_back(static_cast<char>(MSDP_VAL));
    values += nested_table;
    values.push_back(static_cast<char>(MSDP_VAL));
    values += "MANA";
    feed_msdp_command(&context.descriptor, "REPORT", values);

    EXPECT_FALSE(variables.is_reported(eMSDP_HEALTH));
    EXPECT_FALSE(variables.is_reported(eMSDP_MOVEMENT));
    EXPECT_TRUE(variables.is_reported(eMSDP_MANA));

    const std::string client_payload = msdp_pair_payload("NAME", "Mudlet");
    const std::string client_table = msdp_table_value(client_payload);
    feed_msdp_command(&context.descriptor, "CLIENT_NAME", client_table);
    EXPECT_EQ(variables.text(eMSDP_CLIENT_NAME), "Unknown");
}

TEST(MSDPProtocol, MalformedArraysAndTablesAreReadWithinThePayloadWithoutStalePairs)
{
    ProtocolDescriptor context;
    msdp_variables_t& variables = context.descriptor.pProtocol->variables;
    disable_all_msdp_reports(context.descriptor.pProtocol);
    char output[MAX_INPUT_LENGTH] = { '\0' };

    // A table that never closes takes the rest of the payload with it.
    std::string unclosed_table = msdp_pair_payload("REPORT", "");
    unclosed_table.push_back(static_cast<char>(MSDP_TABLE_OPEN));
    unclosed_table += msdp_pair_payload("REPORT", "HEALTH");
    feed_protocol_input(&context.descriptor, msdp_packet(unclosed_table), output);
    EXPECT_FALSE(variables.is_reported(eMSDP_HEALTH));

    // Closes with nothing open are skipped.
    std::string stray_closes;
    stray_closes.push_back(static_cast<char>(MSDP_ARRAY_CLOSE));
    stray_closes.push_back(static_cast<char>(MSDP_TABLE_CLOSE));
    stray_closes += msdp_pair_payload("REPORT", "MANA");
    stray_closes.push_back(static_cast<char>(MSDP_ARRAY_CLOSE));
    stray_closes.push_back(static_cast<char>(MSDP_TABLE_CLOSE));
    feed_protocol_input(&context.descriptor, msdp_packet(stray_closes), output);
    EXPECT_TRUE(variables.is_reported(eMSDP_MANA));

    // A name and values belong to their own subnegotiation only.
    feed_protocol_input(
        &context.descriptor, msdp_packet(msdp_pair_payload("UNREPORT", "")), output);
    std::string value_without_name;
    value_without_name.push_back(static_cast<char>(MSDP_VAL));
    value_without_name += "MANA";
    feed_protocol_input(&context.descriptor, msdp_packet(value_without_name), output);
    EXPECT_TRUE(variables.is_reported(eMSDP_MANA));

    // An array open with no MSDP_VAL before it, at the end of the payload.
    std::string trailing_array_open = msdp_pair_payload("UNREPORT", "MANA");
    trailing_array_open.push_back(static_cast<char>(MSDP_ARRAY_OPEN));
    feed_protocol_input(&context.descriptor, msdp_packet(trailing_array_open), output);
    EXPECT_FALSE(variables.is_reported(eMSDP_MANA));

    EXPECT_STREQ(output, "");
    EXPECT_EQ(context.read_output(), "");
}

TEST(MSDPProtocol, CompletesSplitMSDPSubnegotiationAcrossProtocolInputCalls)
{
    ProtocolDescriptor context;
    char output[MAX_INPUT_LENGTH] = { '\0' };
    std::string packet = msdp_packet(msdp_pair_payload("REPORT", "HEALTH"));

    context.descriptor.pProtocol->variables.set_reported(eMSDP_HEALTH, false);
    feed_protocol_input(&context.descriptor, packet.substr(0, 5), output);

    EXPECT_STREQ(output, "");
    EXPECT_EQ(context.descriptor.pProtocol->read_mode, input_mode::subnegotiation);
    EXPECT_FALSE(context.descriptor.pProtocol->variables.is_reported(eMSDP_HEALTH));

    feed_protocol_input(&context.descriptor, packet.substr(5), output);

    EXPECT_STREQ(output, "");
    EXPECT_EQ(context.descriptor.pProtocol->read_mode, input_mode::text);
    EXPECT_TRUE(context.descriptor.pProtocol->variables.is_reported(eMSDP_HEALTH));
    EXPECT_TRUE(context.descriptor.pProtocol->variables.is_dirty(eMSDP_HEALTH));
}

TEST(MSDPProtocol, CompletesMSDPSubnegotiationSplitBetweenIacAndSe)
{
    ProtocolDescriptor context;
    char output[MAX_INPUT_LENGTH] = { '\0' };
    std::string packet = msdp_packet(msdp_pair_payload("REPORT", "HEALTH"));

    context.descriptor.pProtocol->variables.set_reported(eMSDP_HEALTH, false);
    feed_protocol_input(&context.descriptor, packet.substr(0, packet.size() - 1), output);

    EXPECT_STREQ(output, "");
    EXPECT_EQ(context.descriptor.pProtocol->read_mode, input_mode::subnegotiation);
    EXPECT_EQ(context.descriptor.pProtocol->pending_input_length, 1);
    EXPECT_FALSE(context.descriptor.pProtocol->variables.is_reported(eMSDP_HEALTH));

    output[0] = '\0';
    feed_protocol_input(&context.descriptor, packet.substr(packet.size() - 1), output);

    EXPECT_STREQ(output, "");
    EXPECT_EQ(context.descriptor.pProtocol->read_mode, input_mode::text);
    EXPECT_EQ(context.descriptor.pProtocol->pending_input_length, 0);
    EXPECT_TRUE(context.descriptor.pProtocol->variables.is_reported(eMSDP_HEALTH));
    EXPECT_TRUE(context.descriptor.pProtocol->variables.is_dirty(eMSDP_HEALTH));
}

TEST(MSDPProtocol, RecoversAfterOversizedUnterminatedSubnegotiation)
{
    ProtocolDescriptor context;
    char output[MAX_INPUT_LENGTH] = { '\0' };
    std::string oversized;
    oversized.push_back(static_cast<char>(IAC));
    oversized.push_back(static_cast<char>(SB));
    oversized.push_back(static_cast<char>(TELOPT_MSDP));
    oversized.append(MAX_PROTOCOL_BUFFER, 'X');

    feed_protocol_input(&context.descriptor, oversized, output);

    EXPECT_STREQ(output, "");
    EXPECT_EQ(context.descriptor.pProtocol->read_mode, input_mode::text);
    EXPECT_EQ(context.descriptor.pProtocol->subnegotiation_input_length, 0);

    std::string terminator;
    terminator.push_back(static_cast<char>(IAC));
    terminator.push_back(static_cast<char>(SE));
    output[0] = '\0';
    feed_protocol_input(&context.descriptor, terminator, output);

    EXPECT_STREQ(output, "");
    EXPECT_EQ(context.descriptor.pProtocol->read_mode, input_mode::text);
    EXPECT_EQ(context.descriptor.pProtocol->subnegotiation_input_length, 0);

    output[0] = '\0';
    feed_protocol_input(&context.descriptor, "look", output);

    EXPECT_STREQ(output, "look");
}

TEST(MSDPProtocol, AbandonsASubnegotiationThatFillsItsBufferAcrossReads)
{
    ScopedDescriptorList descriptor_list_scope;
    descriptor_data descriptor = make_protocol_input_descriptor();
    char output[MAX_INPUT_LENGTH] = { '\0' };
    std::string first_read;
    first_read.push_back(static_cast<char>(IAC));
    first_read.push_back(static_cast<char>(SB));
    first_read.push_back(static_cast<char>(TELOPT_MSDP));
    first_read.append(MAX_PROTOCOL_BUFFER / 2, 'X');
    const std::string second_read(MAX_PROTOCOL_BUFFER / 2, 'X');

    feed_protocol_input(&descriptor, first_read, output);
    ASSERT_EQ(descriptor.pProtocol->read_mode, input_mode::subnegotiation);
    testing::internal::CaptureStderr();
    feed_protocol_input(&descriptor, second_read, output);
    const std::string logged = testing::internal::GetCapturedStderr();

    EXPECT_STREQ(output, "");
    EXPECT_NE(logged.find(input_overflow_log_start("a subnegotiation")),
        std::string::npos)
        << logged;
    EXPECT_EQ(descriptor.pProtocol->read_mode, input_mode::discarding);
    EXPECT_EQ(descriptor.pProtocol->subnegotiation_input_length, 0);

    feed_protocol_input(&descriptor, "look", output);

    EXPECT_STREQ(output, "") << "the rest of the subnegotiation is discarded";

    std::string end_then_text;
    end_then_text.push_back(static_cast<char>(IAC));
    end_then_text.push_back(static_cast<char>(SE));
    end_then_text += "look";
    feed_protocol_input(&descriptor, end_then_text, output);

    EXPECT_STREQ(output, "look");

    ProtocolDestroy(descriptor.pProtocol);
}

TEST(MSDPProtocol, MsdpUpdateSkipsInvalidDescriptorsWithoutStoppingList)
{
    ScopedDescriptorList descriptor_list_scope;
    ScopedMSDPTestRoom room_scope;

    descriptor_data no_character {};
    ProtocolDescriptor npc_context;
    ProtocolDescriptor nowhere_context;
    ProtocolDescriptor valid_context;
    descriptor_data missing_protocol {};
    char_data missing_protocol_character {};
    MsdpCharacterRelease missing_protocol_character_release(&missing_protocol_character);

    clear_char(&missing_protocol_character, MOB_VOID);
    missing_protocol_character.player.name = strdup("NoProtocol");
    missing_protocol_character.in_room = 0;
    missing_protocol.character = &missing_protocol_character;

    initialize_msdp_player(&npc_context.character, "IgnoredNpc");
    SET_BIT(npc_context.character.specials2.act, MOB_ISNPC);
    npc_context.character.player.short_descr = strdup("ignored npc");

    initialize_msdp_player(&nowhere_context.character, "Nowhere");
    nowhere_context.character.in_room = NOWHERE;

    initialize_msdp_player(&valid_context.character, "Updated");
    enable_msdp_reports(valid_context.descriptor.pProtocol, { eMSDP_CHARACTER_NAME, eMSDP_HEALTH });

    no_character.next = &npc_context.descriptor;
    npc_context.descriptor.next = &missing_protocol;
    missing_protocol.next = &nowhere_context.descriptor;
    nowhere_context.descriptor.next = &valid_context.descriptor;
    descriptor_list = &no_character;

    msdp_update();

    EXPECT_EQ(valid_context.descriptor.pProtocol->variables.text(eMSDP_CHARACTER_NAME),
        "Updated");
    EXPECT_EQ(valid_context.descriptor.pProtocol->variables.number(eMSDP_HEALTH), 125);
    EXPECT_EQ(valid_context.read_output(),
        expected_msdp_pair("CHARACTER_NAME", "Updated") + expected_msdp_pair("HEALTH", "125"));
    EXPECT_EQ(npc_context.read_output(), "");
    EXPECT_EQ(nowhere_context.read_output(), "");
    EXPECT_FALSE(valid_context.descriptor.pProtocol->variables.is_dirty(eMSDP_CHARACTER_NAME));
    EXPECT_FALSE(valid_context.descriptor.pProtocol->variables.is_dirty(eMSDP_HEALTH));
}

TEST(MSDPProtocol, MsdpUpdateSkipsOutOfRangeRoomsWithoutStoppingList)
{
    ScopedDescriptorList descriptor_list_scope;
    ScopedMSDPTestRoom room_scope;
    ProtocolDescriptor negative_room_context;
    ProtocolDescriptor high_room_context;
    ProtocolDescriptor valid_context;

    initialize_msdp_player(&negative_room_context.character, "NegativeRoom", -2);
    initialize_msdp_player(&high_room_context.character, "HighRoom", top_of_world + 1);
    initialize_msdp_player(&valid_context.character, "StillUpdated");

    enable_msdp_reports(negative_room_context.descriptor.pProtocol,
        { eMSDP_CHARACTER_NAME, eMSDP_ROOM_NAME, eMSDP_WEATHER });
    enable_msdp_reports(high_room_context.descriptor.pProtocol,
        { eMSDP_CHARACTER_NAME, eMSDP_ROOM_NAME, eMSDP_WEATHER });
    enable_msdp_reports(valid_context.descriptor.pProtocol,
        { eMSDP_CHARACTER_NAME, eMSDP_ROOM_NAME, eMSDP_ROOM_VNUM });

    MSDPSetString(&negative_room_context.descriptor, eMSDP_ROOM_NAME, "stale negative room");
    MSDPSetString(&negative_room_context.descriptor, eMSDP_WEATHER, "stale negative weather");
    MSDPSetString(&high_room_context.descriptor, eMSDP_ROOM_NAME, "stale high room");
    MSDPSetString(&high_room_context.descriptor, eMSDP_WEATHER, "stale high weather");

    negative_room_context.descriptor.next = &high_room_context.descriptor;
    high_room_context.descriptor.next = &valid_context.descriptor;
    descriptor_list = &negative_room_context.descriptor;

    msdp_update();

    EXPECT_EQ(negative_room_context.read_output(), "");
    EXPECT_EQ(high_room_context.read_output(), "");
    EXPECT_EQ(negative_room_context.descriptor.pProtocol->variables.text(eMSDP_ROOM_NAME),
        "stale negative room");
    EXPECT_EQ(negative_room_context.descriptor.pProtocol->variables.text(eMSDP_WEATHER),
        "stale negative weather");
    EXPECT_EQ(negative_room_context.descriptor.pProtocol->variables.text(eMSDP_CHARACTER_NAME),
        "");
    EXPECT_EQ(high_room_context.descriptor.pProtocol->variables.text(eMSDP_ROOM_NAME),
        "stale high room");
    EXPECT_EQ(high_room_context.descriptor.pProtocol->variables.text(eMSDP_WEATHER),
        "stale high weather");
    EXPECT_EQ(high_room_context.descriptor.pProtocol->variables.text(eMSDP_CHARACTER_NAME),
        "");
    EXPECT_EQ(valid_context.read_output(),
        expected_msdp_pair("CHARACTER_NAME", "StillUpdated")
            + expected_msdp_pair("ROOM_NAME", "MSDP Test Room")
            + expected_msdp_pair("ROOM_VNUM", "3001"));
}

TEST(MSDPProtocol, MsdpUpdateEmitsMinimalPlayerState)
{
    ScopedDescriptorList descriptor_list_scope;
    ScopedMSDPTestRoom room_scope;
    ProtocolDescriptor context;

    initialize_msdp_player(&context.character, "Aragorn");
    enable_msdp_reports(context.descriptor.pProtocol,
        { eMSDP_CHARACTER_NAME, eMSDP_LEVEL, eMSDP_HEALTH, eMSDP_HEALTH_MAX,
            eMSDP_ROOM_NAME, eMSDP_ROOM_VNUM, eMSDP_RACE, eMSDP_TACTIC, eMSDP_SPIRIT });
    descriptor_list = &context.descriptor;

    msdp_update();

    protocol_t* protocol = context.descriptor.pProtocol;
    EXPECT_EQ(protocol->variables.text(eMSDP_CHARACTER_NAME), "Aragorn");
    EXPECT_EQ(protocol->variables.number(eMSDP_LEVEL), 10);
    EXPECT_EQ(protocol->variables.number(eMSDP_HEALTH), 125);
    EXPECT_EQ(protocol->variables.number(eMSDP_HEALTH_MAX), 150);
    EXPECT_EQ(protocol->variables.text(eMSDP_ROOM_NAME), "MSDP Test Room");
    EXPECT_EQ(protocol->variables.number(eMSDP_ROOM_VNUM), 3001);
    EXPECT_EQ(protocol->variables.text(eMSDP_RACE), pc_races[RACE_HUMAN]);
    EXPECT_EQ(protocol->variables.text(eMSDP_TACTIC), "normal");
    EXPECT_EQ(protocol->variables.number(eMSDP_SPIRIT), 7);
    EXPECT_EQ(context.read_output(),
        expected_msdp_pair("CHARACTER_NAME", "Aragorn") + expected_msdp_pair("HEALTH", "125")
            + expected_msdp_pair("HEALTH_MAX", "150") + expected_msdp_pair("LEVEL", "10")
            + expected_msdp_pair("RACE", pc_races[RACE_HUMAN])
            + expected_msdp_pair("SPIRIT", "7") + expected_msdp_pair("TACTIC", "normal")
            + expected_msdp_pair("ROOM_NAME", "MSDP Test Room")
            + expected_msdp_pair("ROOM_VNUM", "3001"));
    EXPECT_FALSE(protocol->variables.is_dirty(eMSDP_CHARACTER_NAME));
    EXPECT_FALSE(protocol->variables.is_dirty(eMSDP_HEALTH));
    EXPECT_FALSE(protocol->variables.is_dirty(eMSDP_ROOM_NAME));
}

TEST(MSDPProtocol, MsdpUpdateEmitsZeroValuedStatsOnFirstUpdate)
{
    ScopedDescriptorList descriptor_list_scope;
    ScopedMSDPTestRoom room_scope;
    ProtocolDescriptor context;

    // A character in 'always' mode with no spell-pen/power gear and nothing carried. Without the
    // priming in ProtocolCreate these variables never reach the client at all, because
    // MSDPSetNumber only marks a variable dirty when its value changes and they are already 0.
    initialize_msdp_player(&context.character, "Aragorn");
    REMOVE_BIT(context.character.specials2.pref, PRF_MSDP_STANDARD);
    context.character.points.spell_pen = 0;
    context.character.points.spell_power = 0;
    context.character.specials.carry_weight = 0;
    descriptor_list = &context.descriptor;

    msdp_update();

    const std::string output = context.read_output();
    EXPECT_NE(output.find(expected_msdp_pair("SPELL_PEN", "0")), std::string::npos);
    EXPECT_NE(output.find(expected_msdp_pair("SPELL_POWER", "0")), std::string::npos);
    EXPECT_NE(output.find(expected_msdp_pair("CARRIED_WEIGHT", "0")), std::string::npos);

    // Client-owned configuration variables stay out of the primed burst.
    EXPECT_EQ(output.find(expected_msdp_pair("ANSI_COLORS", "1")), std::string::npos);
    EXPECT_EQ(output.find(expected_msdp_pair("SOUND", "0")), std::string::npos);

    // Priming is a one-shot: an unchanged value is not resent.
    msdp_update();
    EXPECT_EQ(context.read_output(), "");
}

TEST(MSDPProtocol, MsdpUpdateEmitsCarriedWeightProfessionLevelsAndSpecialization)
{
    ScopedDescriptorList descriptor_list_scope;
    ScopedMSDPTestRoom room_scope;
    ProtocolDescriptor context;

    initialize_msdp_player(&context.character, "Aragorn");
    context.character.specials.carry_weight = 2550;
    context.character.profs->specialization = game_types::PS_Archery;
    /* square_root[n] is 100*sqrt(n), so these give coefficients of 1000, 700,
       400 and 500 -- i.e. max profession levels of 30, 21, 12 and 15. */
    context.character.profs->prof_coof[PROF_WARRIOR] = 100;
    context.character.profs->prof_coof[PROF_RANGER] = 49;
    context.character.profs->prof_coof[PROF_CLERIC] = 16;
    context.character.profs->prof_coof[PROF_MAGE] = 25;

    enable_msdp_reports(context.descriptor.pProtocol,
        { eMSDP_CARRIED_WEIGHT, eMSDP_SPECIALIZATION, eMSDP_WARRIOR_LEVEL,
            eMSDP_WARRIOR_LEVEL_MAX, eMSDP_RANGER_LEVEL, eMSDP_RANGER_LEVEL_MAX,
            eMSDP_MYSTIC_LEVEL, eMSDP_MYSTIC_LEVEL_MAX, eMSDP_MAGE_LEVEL,
            eMSDP_MAGE_LEVEL_MAX });
    descriptor_list = &context.descriptor;

    msdp_update();

    protocol_t* protocol = context.descriptor.pProtocol;
    EXPECT_EQ(protocol->variables.number(eMSDP_CARRIED_WEIGHT), 2550);
    EXPECT_EQ(protocol->variables.text(eMSDP_SPECIALIZATION), "archery");
    EXPECT_EQ(protocol->variables.number(eMSDP_WARRIOR_LEVEL), 5);
    EXPECT_EQ(protocol->variables.number(eMSDP_WARRIOR_LEVEL_MAX), 30);
    EXPECT_EQ(protocol->variables.number(eMSDP_RANGER_LEVEL), 2);
    EXPECT_EQ(protocol->variables.number(eMSDP_RANGER_LEVEL_MAX), 21);
    EXPECT_EQ(protocol->variables.number(eMSDP_MYSTIC_LEVEL), 3);
    EXPECT_EQ(protocol->variables.number(eMSDP_MYSTIC_LEVEL_MAX), 12);
    EXPECT_EQ(protocol->variables.number(eMSDP_MAGE_LEVEL), 4);
    EXPECT_EQ(protocol->variables.number(eMSDP_MAGE_LEVEL_MAX), 15);
}

TEST(MSDPProtocol, MsdpUpdateClampsNegativeProfessionMaximumForUrukWithoutMagePoints)
{
    ScopedDescriptorList descriptor_list_scope;
    ScopedMSDPTestRoom room_scope;
    ProtocolDescriptor context;

    /* GET_PROF_COOF applies a flat -100 mage penalty to Uruks with no floor at
       zero, so an Uruk that spent no points on mage has a negative coefficient. */
    initialize_msdp_player(&context.character, "Uglook");
    context.character.player.race = RACE_URUK;
    context.character.profs->prof_coof[PROF_MAGE] = 0;
    context.character.profs->prof_coof[PROF_WARRIOR] = 100;
    enable_msdp_reports(
        context.descriptor.pProtocol, { eMSDP_MAGE_LEVEL_MAX, eMSDP_WARRIOR_LEVEL_MAX });
    descriptor_list = &context.descriptor;

    msdp_update();

    protocol_t* protocol = context.descriptor.pProtocol;
    EXPECT_EQ(protocol->variables.number(eMSDP_MAGE_LEVEL_MAX), 0);
    EXPECT_EQ(protocol->variables.number(eMSDP_WARRIOR_LEVEL_MAX), 30);
}

// #613 made the lists leave out variables the game never sends; before it, they named AFFECTS,
// AREA_NAME, AC, HITROLL and DAMROLL.
TEST(MSDPProtocol, VariableListsLeaveOutVariablesTheGameNeverSends)
{
    ProtocolDescriptor context;

    for (const char* list_name : { "REPORTABLE_VARIABLES", "SENDABLE_VARIABLES" }) {
        feed_msdp_command(&context.descriptor, "LIST", list_name);
        const std::string list_output = context.read_output();

        for (const char* never_sent : { "AFFECTS", "AREA_NAME", "AC", "HITROLL", "DAMROLL" }) {
            EXPECT_FALSE(output_contains_array_value(list_output, never_sent))
                << never_sent << " in " << list_name << ": " << list_output;
        }

        for (const char* filled : { "CLASS", "PRACTICE", "SERVER_TIME" }) {
            EXPECT_TRUE(output_contains_array_value(list_output, filled))
                << filled << " missing from " << list_name << ": " << list_output;
        }
    }
}

// #613 made msdp_update fill CLASS, PRACTICE and SERVER_TIME; before it, they stayed "", 0 and 0.
TEST(MSDPProtocol, MsdpUpdateSendsClassPracticeAndServerTime)
{
    ScopedDescriptorList descriptor_list_scope;
    ScopedMSDPTestRoom room_scope;
    ProtocolDescriptor context;

    initialize_msdp_player(&context.character, "Aragorn");
    context.character.specials2.spells_to_learn = 7;
    const StandardClass* const barbarian = find_standard_class('b');
    ASSERT_NE(barbarian, nullptr);
    set_profession_points(context.character, barbarian->points);
    enable_msdp_reports(
        context.descriptor.pProtocol, { eMSDP_CLASS, eMSDP_PRACTICE, eMSDP_SERVER_TIME });
    descriptor_list = &context.descriptor;

    msdp_update();

    protocol_t* protocol = context.descriptor.pProtocol;
    EXPECT_EQ(protocol->variables.text(eMSDP_CLASS), "Barbarian");
    EXPECT_EQ(protocol->variables.number(eMSDP_PRACTICE), 7);
    const std::string server_time = protocol->variables.text(eMSDP_SERVER_TIME);
    ASSERT_EQ(server_time.size(), 5U) << server_time;
    EXPECT_TRUE(std::isdigit(static_cast<unsigned char>(server_time[0]))) << server_time;
    EXPECT_TRUE(std::isdigit(static_cast<unsigned char>(server_time[1]))) << server_time;
    EXPECT_EQ(server_time[2], ':') << server_time;
    EXPECT_TRUE(std::isdigit(static_cast<unsigned char>(server_time[3]))) << server_time;
    EXPECT_TRUE(std::isdigit(static_cast<unsigned char>(server_time[4]))) << server_time;
}

TEST(MSDPProtocol, RemovedVariablesGetNoReplyToSendOrReport)
{
    ProtocolDescriptor context;

    for (const char* removed : { "AFFECTS", "AREA_NAME", "AC", "HITROLL", "DAMROLL" }) {
        feed_msdp_command(&context.descriptor, "SEND", removed);
        EXPECT_EQ(context.read_output(), "") << "SEND " << removed;

        feed_msdp_command(&context.descriptor, "REPORT", removed);
        EXPECT_EQ(context.read_output(), "") << "REPORT " << removed;
    }

    feed_msdp_command(&context.descriptor, "LIST", "REPORTED_VARIABLES");
    const std::string reported_output = context.read_output();
    for (const char* removed : { "AFFECTS", "AREA_NAME", "AC", "HITROLL", "DAMROLL" }) {
        EXPECT_FALSE(output_contains_array_value(reported_output, removed))
            << removed << " in " << reported_output;
    }
}

TEST(MSDPProtocol, ClassValueIsEmptyAndLoggedOnceWithoutProfessionData)
{
    ProtocolDescriptor context;
    initialize_msdp_player(&context.character, "Aragorn");
    char_prof_data* const profession_data = context.character.profs;
    context.character.profs = nullptr;

    testing::internal::CaptureStderr();
    const std::array<char, MSDP_CLASS_VALUE_SIZE> first_value = msdp_class_value(context.character);
    const std::array<char, MSDP_CLASS_VALUE_SIZE> second_value = msdp_class_value(context.character);
    const std::string log_output = testing::internal::GetCapturedStderr();
    context.character.profs = profession_data;

    EXPECT_STREQ(first_value.data(), "");
    EXPECT_STREQ(second_value.data(), "");
    const std::string log_line = "SYSERR: a character has no profession data";
    const std::size_t first_log = log_output.find(log_line);
    ASSERT_NE(first_log, std::string::npos) << log_output;
    EXPECT_EQ(log_output.find(log_line, first_log + 1), std::string::npos) << log_output;
}

TEST(MSDPProtocol, ClassValueListsProfessionLevelsForACustomSplit)
{
    ProtocolDescriptor context;

    initialize_msdp_player(&context.character, "Aragorn");
    // A 149-point split a player can build, and the example in man msdp class. square_root[n]
    // is 100*sqrt(n): coefficients of 900, 600, 400 and 400, so levels 27, 18, 12 and 12 at the
    // cap.
    context.character.profs->prof_coof[PROF_WARRIOR] = 81;
    context.character.profs->prof_coof[PROF_RANGER] = 36;
    context.character.profs->prof_coof[PROF_CLERIC] = 16;
    context.character.profs->prof_coof[PROF_MAGE] = 16;

    EXPECT_STREQ(msdp_class_value(context.character).data(), "27w 18r 12t 12m");
}

TEST(MSDPProtocol, ClassValueFloorsAnUruksNegativeMageLevelAtZero)
{
    ProtocolDescriptor context;

    initialize_msdp_player(&context.character, "Uglook");
    context.character.player.race = RACE_URUK;
    context.character.profs->prof_coof[PROF_WARRIOR] = 100;
    context.character.profs->prof_coof[PROF_RANGER] = 0;
    context.character.profs->prof_coof[PROF_CLERIC] = 0;
    context.character.profs->prof_coof[PROF_MAGE] = 0;

    EXPECT_STREQ(msdp_class_value(context.character).data(), "30w 0r 0t 0m");
}

TEST(MSDPProtocol, ServerTimeValueIsTheTwentyFourHourClock)
{
    std::tm morning {};
    morning.tm_hour = 9;
    morning.tm_min = 5;
    std::tm late_evening {};
    late_evening.tm_hour = 23;
    late_evening.tm_min = 59;

    EXPECT_STREQ(msdp_server_time_value(morning).data(), "09:05");
    EXPECT_STREQ(msdp_server_time_value(late_evening).data(), "23:59");
}

TEST(MSDPProtocol, MsdpUpdateReportsNoSpecializationAsNothing)
{
    ScopedDescriptorList descriptor_list_scope;
    ScopedMSDPTestRoom room_scope;
    ProtocolDescriptor context;

    initialize_msdp_player(&context.character, "Aragorn");
    context.character.profs->specialization = game_types::PS_None;
    enable_msdp_reports(context.descriptor.pProtocol, { eMSDP_SPECIALIZATION });
    descriptor_list = &context.descriptor;

    msdp_update();

    EXPECT_EQ(
        context.descriptor.pProtocol->variables.text(eMSDP_SPECIALIZATION), "nothing");
}

// #614 made EXPERIENCE the total experience and EXPERIENCE_MAX the next level's total; before it,
// they carried what EXPERIENCE_TNL and EXPERIENCE_TNL_MAX now carry.
TEST(MSDPProtocol, MsdpUpdateEmitsBroadCharacterStats)
{
    ScopedDescriptorList descriptor_list_scope;
    ScopedMSDPTestRoom room_scope;
    ProtocolDescriptor context;
    const std::vector<variable_t> variables = {
        eMSDP_ALIGNMENT, eMSDP_EXPERIENCE, eMSDP_EXPERIENCE_MAX, eMSDP_EXPERIENCE_TNL,
        eMSDP_EXPERIENCE_TNL_MAX, eMSDP_MANA,
        eMSDP_MANA_MAX, eMSDP_WIMPY, eMSDP_MONEY, eMSDP_MOVEMENT, eMSDP_MOVEMENT_MAX,
        eMSDP_STR, eMSDP_INT, eMSDP_WILL, eMSDP_DEX, eMSDP_CON, eMSDP_LEA,
        eMSDP_STR_PERM, eMSDP_INT_PERM, eMSDP_WIL_PERM, eMSDP_DEX_PERM,
        eMSDP_CON_PERM, eMSDP_LEA_PERM, eMSDP_SPELL_SAVE, eMSDP_SPELL_PEN,
        eMSDP_SPELL_POWER, eMSDP_ARMOUR_ABS, eMSDP_OFFENSIVE_BONUS, eMSDP_PARRY,
        eMSDP_DODGE, eMSDP_ATTACK_SPEED, eMSDP_PERCEPTION, eMSDP_WILLPOWER,
        eMSDP_SKILL_ENCUMBRANCE, eMSDP_MOVEMENT_ENCUMBRANCE, eMSDP_HEALTH_REGENERATION,
        eMSDP_STAMINA_REGENERATION, eMSDP_MOVEMENT_REGENERATION
    };

    initialize_msdp_player(&context.character, "Aragorn");
    enable_msdp_reports(context.descriptor.pProtocol, variables);
    seed_msdp_numbers(&context.descriptor, variables, -999);
    descriptor_list = &context.descriptor;

    msdp_update();

    protocol_t* protocol = context.descriptor.pProtocol;
    const int next_level_xp = xp_to_level(GET_LEVEL(&context.character) + 1);
    const int current_level_xp = xp_to_level(GET_LEVEL(&context.character));
    EXPECT_EQ(protocol->variables.number(eMSDP_ALIGNMENT), 250);
    EXPECT_EQ(protocol->variables.number(eMSDP_EXPERIENCE), GET_EXP(&context.character));
    EXPECT_EQ(protocol->variables.number(eMSDP_EXPERIENCE_MAX), next_level_xp);
    EXPECT_EQ(protocol->variables.number(eMSDP_EXPERIENCE_TNL),
        next_level_xp - GET_EXP(&context.character));
    EXPECT_EQ(protocol->variables.number(eMSDP_EXPERIENCE_TNL_MAX),
        next_level_xp - current_level_xp);
    EXPECT_EQ(protocol->variables.number(eMSDP_MANA), 90);
    EXPECT_EQ(protocol->variables.number(eMSDP_MANA_MAX), 110);
    EXPECT_EQ(protocol->variables.number(eMSDP_MOVEMENT), 80);
    EXPECT_EQ(protocol->variables.number(eMSDP_MOVEMENT_MAX), 95);
    EXPECT_EQ(protocol->variables.number(eMSDP_MONEY), 543);
    EXPECT_EQ(protocol->variables.number(eMSDP_STR), 14);
    EXPECT_EQ(protocol->variables.number(eMSDP_INT), 13);
    EXPECT_EQ(protocol->variables.number(eMSDP_WILL), 11);
    EXPECT_EQ(protocol->variables.number(eMSDP_DEX), 15);
    EXPECT_EQ(protocol->variables.number(eMSDP_CON), 16);
    EXPECT_EQ(protocol->variables.number(eMSDP_LEA), 8);
    EXPECT_EQ(protocol->variables.number(eMSDP_STR_PERM), 16);
    EXPECT_EQ(protocol->variables.number(eMSDP_INT_PERM), 15);
    EXPECT_EQ(protocol->variables.number(eMSDP_WIL_PERM), 12);
    EXPECT_EQ(protocol->variables.number(eMSDP_DEX_PERM), 17);
    EXPECT_EQ(protocol->variables.number(eMSDP_CON_PERM), 18);
    EXPECT_EQ(protocol->variables.number(eMSDP_LEA_PERM), 9);
    EXPECT_EQ(protocol->variables.number(eMSDP_WIMPY), 33);
    EXPECT_EQ(protocol->variables.number(eMSDP_SPELL_SAVE), -8);
    EXPECT_EQ(protocol->variables.number(eMSDP_SPELL_PEN), 5);
    EXPECT_EQ(protocol->variables.number(eMSDP_SPELL_POWER), 6);
    EXPECT_EQ(protocol->variables.number(eMSDP_ARMOUR_ABS),
        get_percent_absorb(&context.character));
    EXPECT_EQ(protocol->variables.number(eMSDP_OFFENSIVE_BONUS),
        get_real_OB(&context.character));
    EXPECT_EQ(protocol->variables.number(eMSDP_PARRY), get_real_parry(&context.character));
    EXPECT_EQ(protocol->variables.number(eMSDP_DODGE), get_real_dodge(&context.character));
    EXPECT_EQ(protocol->variables.number(eMSDP_ATTACK_SPEED),
        utils::get_energy_regen(context.character) / 5);
    EXPECT_EQ(protocol->variables.number(eMSDP_PERCEPTION), 66);
    EXPECT_EQ(protocol->variables.number(eMSDP_WILLPOWER), 44);
    EXPECT_EQ(protocol->variables.number(eMSDP_SKILL_ENCUMBRANCE),
        utils::get_encumbrance(context.character));
    EXPECT_EQ(protocol->variables.number(eMSDP_MOVEMENT_ENCUMBRANCE),
        utils::get_leg_encumbrance(context.character));
    EXPECT_EQ(protocol->variables.number(eMSDP_HEALTH_REGENERATION),
        static_cast<int>(hit_gain(&context.character)));
    EXPECT_EQ(protocol->variables.number(eMSDP_STAMINA_REGENERATION),
        static_cast<int>(mana_gain(&context.character)));
    EXPECT_EQ(protocol->variables.number(eMSDP_MOVEMENT_REGENERATION),
        static_cast<int>(move_gain(&context.character)));

    EXPECT_EQ(context.read_output(),
        expected_msdp_pair("ALIGNMENT", "250")
            + expected_msdp_pair("EXPERIENCE", std::to_string(GET_EXP(&context.character)))
            + expected_msdp_pair("EXPERIENCE_MAX", std::to_string(next_level_xp))
            + expected_msdp_pair("EXPERIENCE_TNL",
                std::to_string(next_level_xp - GET_EXP(&context.character)))
            + expected_msdp_pair("EXPERIENCE_TNL_MAX",
                std::to_string(next_level_xp - current_level_xp))
            + expected_msdp_pair("MANA", "90") + expected_msdp_pair("MANA_MAX", "110")
            + expected_msdp_pair("WIMPY", "33") + expected_msdp_pair("MONEY", "543")
            + expected_msdp_pair("MOVEMENT", "80")
            + expected_msdp_pair("MOVEMENT_MAX", "95") + expected_msdp_pair("STR", "14")
            + expected_msdp_pair("INT", "13") + expected_msdp_pair("WILL", "11")
            + expected_msdp_pair("DEX", "15") + expected_msdp_pair("CON", "16")
            + expected_msdp_pair("LEA", "8") + expected_msdp_pair("STR_PERM", "16")
            + expected_msdp_pair("INT_PERM", "15") + expected_msdp_pair("WIL_PERM", "12")
            + expected_msdp_pair("DEX_PERM", "17") + expected_msdp_pair("CON_PERM", "18")
            + expected_msdp_pair("LEA_PERM", "9") + expected_msdp_pair("SPELL_SAVE", "-8")
            + expected_msdp_pair("SPELL_PEN", "5") + expected_msdp_pair("SPELL_POWER", "6")
            + expected_msdp_pair("ARMOUR_ABS",
                std::to_string(get_percent_absorb(&context.character)))
            + expected_msdp_pair("OFFENSIVE_BONUS", std::to_string(get_real_OB(&context.character)))
            + expected_msdp_pair("PARRY", std::to_string(get_real_parry(&context.character)))
            + expected_msdp_pair("DODGE", std::to_string(get_real_dodge(&context.character)))
            + expected_msdp_pair("ATTACK_SPEED",
                std::to_string(utils::get_energy_regen(context.character) / 5))
            + expected_msdp_pair("PERCEPTION", "66") + expected_msdp_pair("WILLPOWER", "44")
            + expected_msdp_pair("SKILL_ENCUMBRANCE",
                std::to_string(utils::get_encumbrance(context.character)))
            + expected_msdp_pair("MOVEMENT_ENCUMBRANCE",
                std::to_string(utils::get_leg_encumbrance(context.character)))
            + expected_msdp_pair("HEALTH_REGENERATION",
                std::to_string(static_cast<int>(hit_gain(&context.character))))
            + expected_msdp_pair("STAMINA_REGENERATION",
                std::to_string(static_cast<int>(mana_gain(&context.character))))
            + expected_msdp_pair("MOVEMENT_REGENERATION",
                std::to_string(static_cast<int>(move_gain(&context.character)))));
    for (variable_t variable : variables)
        EXPECT_FALSE(protocol->variables.is_dirty(variable));
}

TEST(MSDPProtocol, MsdpUpdateEmitsIndoorAndOutdoorWeather)
{
    ScopedDescriptorList descriptor_list_scope;
    ScopedMSDPTestRoom room_scope;
    ProtocolDescriptor indoor_context;
    ProtocolDescriptor outdoor_context;

    initialize_msdp_player(&indoor_context.character, "Indoor");
    enable_msdp_reports(indoor_context.descriptor.pProtocol, { eMSDP_WEATHER });
    descriptor_list = &indoor_context.descriptor;

    msdp_update();

    EXPECT_EQ(indoor_context.descriptor.pProtocol->variables.text(eMSDP_WEATHER),
        "You can have no feeling about the weather here.");
    EXPECT_EQ(indoor_context.read_output(),
        expected_msdp_pair("WEATHER", "You can have no feeling about the weather here."));
    EXPECT_FALSE(indoor_context.descriptor.pProtocol->variables.is_dirty(eMSDP_WEATHER));

    world[0].room_flags = 0;
    world[0].sector_type = SECT_FIELD;
    ScopedSectorWeather field_weather(SECT_FIELD, SKY_CLOUDLESS);
    initialize_msdp_player(&outdoor_context.character, "Outdoor");
    enable_msdp_reports(outdoor_context.descriptor.pProtocol, { eMSDP_WEATHER });
    descriptor_list = &outdoor_context.descriptor;

    msdp_update();

    EXPECT_EQ(outdoor_context.descriptor.pProtocol->variables.text(eMSDP_WEATHER),
        "Above the fields, not a cloud can be seen in the sky.");
    EXPECT_EQ(outdoor_context.read_output(),
        expected_msdp_pair("WEATHER", "Above the fields, not a cloud can be seen in the sky."));
    EXPECT_FALSE(outdoor_context.descriptor.pProtocol->variables.is_dirty(eMSDP_WEATHER));
}

TEST(MSDPProtocol, MsdpUpdateClearsGroupWhenUngrouped)
{
    ScopedDescriptorList descriptor_list_scope;
    ScopedMSDPTestRoom room_scope;
    ProtocolDescriptor context;

    initialize_msdp_player(&context.character, "Aragorn");
    enable_msdp_reports(context.descriptor.pProtocol, { eMSDP_GROUP });
    MSDPSetTable(&context.descriptor, eMSDP_GROUP,
        expected_group_table({ expected_group_member_table("stale member", 75, 60, 50) }).c_str());
    descriptor_list = &context.descriptor;

    msdp_update();

    const std::string expected_group = expected_group_table({});
    EXPECT_EQ(context.descriptor.pProtocol->variables.text(eMSDP_GROUP),
        msdp_table_value(expected_group).c_str());
    EXPECT_EQ(context.read_output(), expected_msdp_table_pair("GROUP", expected_group));
    EXPECT_FALSE(context.descriptor.pProtocol->variables.is_dirty(eMSDP_GROUP));
}

TEST(MSDPProtocol, MsdpUpdateGivesEachPlayerOnlyTheirOwnGroup)
{
    ScopedDescriptorList descriptor_list_scope;
    ScopedMSDPTestRoom room_scope;
    // Both clients agreed to MSDP but report nothing, so the update stores each value without
    // sending it.
    MsdpSetterDescriptor grouped_context;
    MsdpSetterDescriptor ungrouped_context;
    char_data grouped_player {};
    MsdpCharacterRelease grouped_player_release(&grouped_player);
    char_data group_member {};
    MsdpCharacterRelease group_member_release(&group_member);
    char_data ungrouped_player {};
    MsdpCharacterRelease ungrouped_player_release(&ungrouped_player);

    initialize_msdp_player(&grouped_player, "Aragorn");
    initialize_msdp_player(&group_member, "Boromir");
    initialize_msdp_player(&ungrouped_player, "Faramir");
    group_data group(&grouped_player);
    group.add_member(&group_member);

    grouped_context.descriptor.character = &grouped_player;
    ungrouped_context.descriptor.character = &ungrouped_player;
    grouped_context.descriptor.next = &ungrouped_context.descriptor;
    descriptor_list = &grouped_context.descriptor;
    // Stand in for each client's DO MSDP.
    grouped_context.descriptor.pProtocol->msdp_enabled = true;
    ungrouped_context.descriptor.pProtocol->msdp_enabled = true;

    msdp_update();

    // The health, mana and movement percentages that initialize_msdp_player's stats give.
    const std::string expected_group = expected_group_table({
        expected_group_member_table("Aragorn", 83, 81, 84),
        expected_group_member_table("Boromir", 83, 81, 84),
    });
    EXPECT_EQ(grouped_context.variables().text(eMSDP_GROUP),
        msdp_table_value(expected_group).c_str());
    EXPECT_EQ(ungrouped_context.variables().text(eMSDP_GROUP),
        msdp_table_value(expected_group_table({})).c_str());
}

TEST(MSDPProtocol, MsdpUpdateEmitsAllGroupMembersWithPercentages)
{
    ScopedDescriptorList descriptor_list_scope;
    ScopedMSDPTestRoom room_scope;
    ProtocolDescriptor context;
    char_data player_member {};
    MsdpCharacterRelease player_member_release(&player_member);
    char_data npc_member {};
    MsdpCharacterRelease npc_member_release(&npc_member);

    initialize_msdp_player(&context.character, "Aragorn");
    initialize_msdp_player(&player_member, "Boromir");
    clear_char(&npc_member, MOB_ISNPC);
    SET_BIT(npc_member.specials2.act, MOB_ISNPC);
    npc_member.player.short_descr = strdup("orc \"guard\"\377\n");

    context.character.abilities.hit = 200;
    context.character.tmpabilities.hit = 150;
    context.character.abilities.mana = 100;
    context.character.tmpabilities.mana = 50;
    context.character.abilities.move = 80;
    context.character.tmpabilities.move = 20;

    player_member.abilities.hit = 90;
    player_member.tmpabilities.hit = 45;
    player_member.abilities.mana = 120;
    player_member.tmpabilities.mana = 90;
    player_member.abilities.move = 100;
    player_member.tmpabilities.move = 100;

    npc_member.abilities.hit = 40;
    npc_member.tmpabilities.hit = 10;
    npc_member.abilities.mana = 0;
    npc_member.tmpabilities.mana = 10;
    npc_member.abilities.move = 20;
    npc_member.tmpabilities.move = -5;

    group_data group(&context.character);
    group.add_member(&player_member);
    group.add_member(&npc_member);

    enable_msdp_reports(context.descriptor.pProtocol, { eMSDP_GROUP });
    descriptor_list = &context.descriptor;

    msdp_update();

    const std::string expected_group = expected_group_table({
        expected_group_member_table("Aragorn", 75, 50, 25),
        expected_group_member_table("Boromir", 50, 75, 100),
        expected_group_member_table("orc \"guard\"\n", 25, 0, 0),
    });
    EXPECT_EQ(context.read_output(), expected_msdp_table_pair("GROUP", expected_group));
    EXPECT_EQ(context.descriptor.pProtocol->variables.text(eMSDP_GROUP),
        msdp_table_value(expected_group).c_str());
    EXPECT_FALSE(context.descriptor.pProtocol->variables.is_dirty(eMSDP_GROUP));

    msdp_update();

    EXPECT_EQ(context.read_output(), "");

    player_member.tmpabilities.mana = 30;
    msdp_update();

    const std::string updated_group = expected_group_table({
        expected_group_member_table("Aragorn", 75, 50, 25),
        expected_group_member_table("Boromir", 50, 25, 100),
        expected_group_member_table("orc \"guard\"\n", 25, 0, 0),
    });
    EXPECT_EQ(context.read_output(), expected_msdp_table_pair("GROUP", updated_group));
}

TEST(MSDPProtocol, MsdpUpdateClearsOpponentFieldsWhenNotFighting)
{
    ScopedDescriptorList descriptor_list_scope;
    ScopedMSDPTestRoom room_scope;
    ProtocolDescriptor context;

    initialize_msdp_player(&context.character, "Aragorn");
    enable_msdp_reports(context.descriptor.pProtocol,
        { eMSDP_OPPONENT_HEALTH, eMSDP_OPPONENT_NAME, eMSDP_OPPONENT_LEVEL, eMSDP_OPPONENT_AGE });
    MSDPSetNumber(&context.descriptor, eMSDP_OPPONENT_HEALTH, 88);
    MSDPSetString(&context.descriptor, eMSDP_OPPONENT_NAME, "stale opponent");
    MSDPSetString(&context.descriptor, eMSDP_OPPONENT_LEVEL, "44");
    MSDPSetString(&context.descriptor, eMSDP_OPPONENT_AGE, "Stale has been here for a little while.");
    descriptor_list = &context.descriptor;

    msdp_update();

    protocol_t* protocol = context.descriptor.pProtocol;
    EXPECT_EQ(protocol->variables.number(eMSDP_OPPONENT_HEALTH), 0);
    EXPECT_EQ(protocol->variables.text(eMSDP_OPPONENT_NAME), "");
    EXPECT_EQ(protocol->variables.text(eMSDP_OPPONENT_LEVEL), "");
    EXPECT_EQ(protocol->variables.text(eMSDP_OPPONENT_AGE), "");
    EXPECT_EQ(context.read_output(),
        expected_msdp_pair("OPPONENT_HEALTH", "0") + expected_msdp_pair("OPPONENT_LEVEL", "")
            + expected_msdp_pair("OPPONENT_NAME", "") + expected_msdp_pair("OPPONENT_AGE", ""));
}

TEST(MSDPProtocol, MsdpUpdatePublishesNothingForDescriptorAtCharacterMenu)
{
    ScopedDescriptorList descriptor_list_scope;
    ScopedMSDPTestRoom room_scope;
    ProtocolDescriptor context;

    initialize_msdp_player(&context.character, "Aragorn");
    enable_msdp_reports(context.descriptor.pProtocol,
        { eMSDP_CHARACTER_NAME, eMSDP_ROOM_NAME, eMSDP_ROOM_VNUM });

    /* A descriptor parked at the character-selection menu holds a character that
       has been loaded but not entered, and load_character() (objsave.cpp) leaves
       the player file's load_room *vnum* in in_room at that stage. Indexing
       world[] with it would publish a real but completely unrelated room. */
    context.descriptor.connected = CON_SLCT;
    descriptor_list = &context.descriptor;

    msdp_update();

    EXPECT_EQ(context.read_output(), "");
    EXPECT_EQ(context.descriptor.pProtocol->variables.text(eMSDP_ROOM_NAME), "");
    EXPECT_EQ(context.descriptor.pProtocol->variables.number(eMSDP_ROOM_VNUM), 0);
}

TEST(MSDPProtocol, MsdpUpdatePublishesOnceDescriptorIsPlaying)
{
    ScopedDescriptorList descriptor_list_scope;
    ScopedMSDPTestRoom room_scope;
    ProtocolDescriptor context;

    initialize_msdp_player(&context.character, "Aragorn");
    enable_msdp_reports(context.descriptor.pProtocol, { eMSDP_ROOM_VNUM });
    context.descriptor.connected = CON_PLYNG;
    descriptor_list = &context.descriptor;

    msdp_update();

    /* Same descriptor, now in the game: the real room is published normally. */
    EXPECT_EQ(context.descriptor.pProtocol->variables.number(eMSDP_ROOM_VNUM),
        world[context.character.in_room].number);
    EXPECT_EQ(context.read_output(),
        expected_msdp_pair("ROOM_VNUM", std::to_string(world[context.character.in_room].number)));
}

TEST(MSDPProtocol, RoomUpdateOnEnteringGameSendsNoPlaceholderCharacterValues)
{
    ScopedDescriptorList descriptor_list_scope;
    ScopedMSDPTestRoom room_scope;
    ProtocolDescriptor context;

    /* The enter-game and reconnect paths call msdp_room_update() on a fresh protocol
       before msdp_update() has computed any character value. */
    initialize_msdp_player(&context.character, "Aragorn");
    report_msdp_variables(context.descriptor.pProtocol,
        { eMSDP_ROOM_NAME, eMSDP_ROOM_VNUM, eMSDP_CHARACTER_NAME, eMSDP_LEVEL, eMSDP_HEALTH,
            eMSDP_STR, eMSDP_WILL, eMSDP_WIL_PERM, eMSDP_WILLPOWER, eMSDP_WARRIOR_LEVEL,
            eMSDP_WARRIOR_LEVEL_MAX, eMSDP_MAGE_LEVEL, eMSDP_SPELL_PEN });
    context.character.points.spell_pen = 0;
    context.character.desc = &context.descriptor;
    context.descriptor.connected = CON_PLYNG;
    descriptor_list = &context.descriptor;

    msdp_room_update(&context.character);

    const std::string room_output = context.read_output();
    EXPECT_NE(room_output.find(expected_msdp_pair("ROOM_NAME", "MSDP Test Room")), std::string::npos);
    EXPECT_NE(room_output.find(expected_msdp_pair("ROOM_VNUM", "3001")), std::string::npos);
    EXPECT_EQ(room_output.find(expected_msdp_pair("CHARACTER_NAME", "")), std::string::npos);
    for (const char* variable_name : { "LEVEL", "HEALTH", "STR", "WILL", "WIL_PERM", "WILLPOWER",
             "WARRIOR_LEVEL", "WARRIOR_LEVEL_MAX", "MAGE_LEVEL" }) {
        EXPECT_EQ(room_output.find(expected_msdp_pair(variable_name, "0")), std::string::npos)
            << variable_name << " was sent as 0 before its real value was known.";
    }

    msdp_update();

    const std::string update_output = context.read_output();
    EXPECT_NE(update_output.find(expected_msdp_pair("CHARACTER_NAME", "Aragorn")), std::string::npos);
    EXPECT_NE(update_output.find(expected_msdp_pair("LEVEL", "10")), std::string::npos);
    EXPECT_NE(update_output.find(expected_msdp_pair("WARRIOR_LEVEL", "5")), std::string::npos);
    EXPECT_NE(update_output.find(expected_msdp_pair("SPELL_PEN", "0")), std::string::npos)
        << "A value that really is 0 must still reach the client once.";
}

namespace {

// The bytes that start an MSDP frame for variable_name, up to its first MSDP_VAL.
std::string msdp_frame_start(std::string_view variable_name)
{
    std::string frame_start;
    frame_start.push_back(static_cast<char>(IAC));
    frame_start.push_back(static_cast<char>(SB));
    frame_start.push_back(static_cast<char>(TELOPT_MSDP));
    frame_start.push_back(static_cast<char>(MSDP_VAR));
    frame_start += variable_name;
    frame_start.push_back(static_cast<char>(MSDP_VAL));
    return frame_start;
}

// How many MSDP frames for variable_name text holds.
int count_msdp_frames(std::string_view text, std::string_view variable_name)
{
    const std::string frame_start = msdp_frame_start(variable_name);
    int frames = 0;
    std::size_t position = text.find(frame_start);
    while (position != std::string_view::npos) {
        ++frames;
        position = text.find(frame_start, position + frame_start.size());
    }
    return frames;
}

} // namespace

TEST(MSDPProtocol, AFreshLoginInAlwaysModeSendsEachRoomVariableOnceExitsFirst)
{
    ScopedDescriptorList descriptor_list_scope;
    ScopedMSDPTestRoom room_scope;
    ProtocolDescriptor context;
    initialize_msdp_player(&context.character, "Aragorn");
    set_msdp_mode(context.character, msdp_mode::always);
    context.character.desc = &context.descriptor;
    context.descriptor.connected = CON_PLYNG;
    descriptor_list = &context.descriptor;

    // Entering the game sends the room, then the first pulse sends the rest.
    msdp_room_update(&context.character);
    msdp_update();

    const std::string output = context.read_output();
    for (const char* variable_name : { "ROOM_EXITS", "ROOM", "ROOM_NAME", "ROOM_VNUM" }) {
        EXPECT_EQ(count_msdp_frames(output, variable_name), 1) << variable_name;
    }
    EXPECT_EQ(count_msdp_frames(output, "CHARACTER_NAME"), 1);
    EXPECT_LT(output.find(msdp_frame_start("ROOM_EXITS")), output.find(msdp_frame_start("ROOM")));
}

TEST(MSDPProtocol, NoValuesAreComputedUntilTheClientAgreesToMsdp)
{
    ScopedDescriptorList descriptor_list_scope;
    ScopedMSDPTestRoom room_scope;
    ProtocolDescriptor context(msdp_agreement::none);
    initialize_msdp_player(&context.character, "Aragorn");
    context.character.desc = &context.descriptor;
    context.descriptor.connected = CON_PLYNG;
    descriptor_list = &context.descriptor;

    msdp_update();

    const msdp_variables_t& variables = context.descriptor.pProtocol->variables;
    EXPECT_EQ(variables.text(eMSDP_CHARACTER_NAME), "");
    EXPECT_EQ(variables.number(eMSDP_HEALTH), 0);

    char player_input[MAX_INPUT_LENGTH] = { '\0' };
    feed_protocol_input(&context.descriptor, telnet_sequence(DO, TELOPT_MSDP), player_input);
    feed_msdp_command(&context.descriptor, "REPORT", "HEALTH");
    context.read_output();
    msdp_update();

    EXPECT_EQ(variables.text(eMSDP_CHARACTER_NAME), "Aragorn");
    EXPECT_EQ(context.read_output(), expected_msdp_pair("HEALTH", "125"));
}

TEST(MSDPProtocol, NoValuesAreComputedInOffModeAndChoosingStandardSendsTheReportedOnes)
{
    ScopedDescriptorList descriptor_list_scope;
    ScopedMSDPTestRoom room_scope;
    ProtocolDescriptor context;
    initialize_msdp_player(&context.character, "Aragorn");
    set_msdp_mode(context.character, msdp_mode::off);
    context.character.desc = &context.descriptor;
    context.descriptor.connected = CON_PLYNG;
    descriptor_list = &context.descriptor;
    feed_msdp_command(&context.descriptor, "REPORT", "HEALTH");

    msdp_update();

    EXPECT_EQ(context.descriptor.pProtocol->variables.number(eMSDP_HEALTH), 0);
    EXPECT_EQ(context.read_output(), "");

    set_msdp_mode(context.character, msdp_mode::standard);
    msdp_update();

    EXPECT_EQ(context.read_output(), expected_msdp_pair("HEALTH", "125"));
}

TEST(MSDPProtocol, ACharacterEnteringAfterAnotherOnOneConnectionIsSentOnlyItsOwnValues)
{
    ScopedDescriptorList descriptor_list_scope;
    ScopedMSDPTestRoom room_scope;
    ProtocolDescriptor context;
    char_data second_character {};
    MsdpCharacterRelease second_character_release(&second_character);
    // Boromir's hit points, which differ from the first character's.
    constexpr int second_character_hit = 99;

    initialize_msdp_player(&context.character, "Aragorn");
    initialize_msdp_player(&second_character, "Boromir");
    second_character.tmpabilities.hit = second_character_hit;
    context.character.desc = &context.descriptor;
    context.descriptor.connected = CON_PLYNG;
    descriptor_list = &context.descriptor;
    msdp_update();
    ASSERT_EQ(context.descriptor.pProtocol->variables.text(eMSDP_CHARACTER_NAME), "Aragorn");

    // Aragorn leaves for the account menu, where the client reports.
    context.descriptor.connected = CON_ACCTMENU;
    feed_msdp_command(&context.descriptor, "REPORT", "CHARACTER_NAME");
    feed_msdp_command(&context.descriptor, "REPORT", "HEALTH");
    EXPECT_EQ(context.read_output(), "");

    // Boromir enters the game on the same connection.
    context.descriptor.character = &second_character;
    second_character.desc = &context.descriptor;
    context.descriptor.connected = CON_PLYNG;
    msdp_room_update(&second_character);
    EXPECT_EQ(context.read_output(), "") << "The room update sent a character variable.";

    msdp_update();

    EXPECT_EQ(context.read_output(),
        expected_msdp_pair("CHARACTER_NAME", "Boromir")
            + expected_msdp_pair("HEALTH", std::to_string(second_character_hit)));
}

namespace {

// VAR name VAL value, one entry of an MSDP table.
std::string msdp_table_entry(const std::string& name, const std::string& value)
{
    return msdp_pair_payload(name, value);
}

// The name ScopedExitTestRooms gives its hall, which holds no byte MSDP forbids.
constexpr const char* HALL_NAME = "Exit Test Hall";

// The ROOM table ScopedExitTestRooms' hall is sent, with exits_value as its EXITS entry and
// sent_name as its NAME.
std::string hall_room_table(const std::string& exits_value, const std::string& sent_name = HALL_NAME)
{
    return msdp_table_entry("VNUM", std::to_string(ScopedExitTestRooms::HALL_VNUM))
        + msdp_table_entry("NAME", sent_name) + msdp_table_entry("EXITS", exits_value)
        + msdp_table_entry("TERRAIN", sector_types[SECT_INSIDE]);
}

// The ROOM table a player who cannot see the hall is sent: EXITS alone, holding exits_value.
std::string unseen_room_table(const std::string& exits_value)
{
    return msdp_table_entry("EXITS", exits_value);
}

// The vnum ScopedExitTestRooms gives the room its hall's exit in direction leads to.
std::string destination_vnum(int direction)
{
    const int destination = ScopedExitTestRooms::destination(direction);
    return std::to_string(ScopedExitTestRooms::vnum_of(destination));
}

// The directions of the hall's exits a mortal sees: the open, closed, broken and opened hidden
// ones.
constexpr int MORTAL_HALL_EXITS[] = { NORTH, EAST, UP, DOWN };

// MSDP's direction letters, north to down, as the server sends them.
constexpr std::string_view MSDP_LETTERS = "neswud";

// MSDP's letter for direction.
std::string msdp_letter(int direction)
{
    return std::string(1, MSDP_LETTERS[direction]);
}

// The vnums of the hall's exits a mortal sees, in direction order.
std::vector<std::string> mortal_hall_exit_vnums()
{
    std::vector<std::string> vnums;
    vnums.reserve(std::size(MORTAL_HALL_EXITS));
    for (int direction : MORTAL_HALL_EXITS) {
        vnums.push_back(destination_vnum(direction));
    }
    return vnums;
}

// The direction mortal_hall_exits_table() is given when the player can tell every exit's room.
constexpr int NO_UNKNOWN_DIRECTION = -1;

// The EXITS table of the hall's exits a mortal sees, each with the vnum it leads to except the
// direction unknown_direction, whose room the player cannot tell.
std::string mortal_hall_exits_table(int unknown_direction = NO_UNKNOWN_DIRECTION)
{
    std::string table;
    for (int direction : MORTAL_HALL_EXITS) {
        std::string destination;
        if (direction != unknown_direction) {
            destination = destination_vnum(direction);
        }
        table += msdp_table_entry(msdp_letter(direction), destination);
    }
    return msdp_table_value(table);
}

// The EXITS table of the hall's exits a mortal sees when it can tell none of their rooms.
std::string mortal_hall_exits_without_rooms()
{
    std::string table;
    for (int direction : MORTAL_HALL_EXITS) {
        table += msdp_table_entry(msdp_letter(direction), "");
    }
    return msdp_table_value(table);
}

// A player standing in ScopedExitTestRooms' hall whose connection reports the four room
// variables. Its tests read the wire through ProtocolDescriptor's socket pair: the setters write
// only through write_to_descriptor, which takes a socket, so no portable capture can see the
// sent bytes.
class MsdpRoomUpdateTest : public ::testing::Test {
protected:
    void SetUp() override
    {
        initialize_msdp_player(&m_context.character, "Mapper", ScopedExitTestRooms::HALL);
        m_context.character.desc = &m_context.descriptor;
        m_context.descriptor.connected = CON_PLYNG;
        enable_msdp_reports(m_context.descriptor.pProtocol,
            { eMSDP_ROOM, eMSDP_ROOM_EXITS, eMSDP_ROOM_NAME, eMSDP_ROOM_VNUM });
    }

    // The frames after the exits: the ROOM table with exits_value, then ROOM_NAME and ROOM_VNUM,
    // with sent_name as the room's name in both.
    static std::string expected_room_frames(
        const std::string& exits_value, const std::string& sent_name = HALL_NAME)
    {
        return expected_msdp_table_pair("ROOM", hall_room_table(exits_value, sent_name))
            + expected_msdp_pair("ROOM_NAME", sent_name)
            + expected_msdp_pair("ROOM_VNUM", std::to_string(ScopedExitTestRooms::HALL_VNUM));
    }

    // The frames that tell the client it cannot see the hall: the ROOM table with exits_value
    // alone, then an empty ROOM_NAME and the unseen ROOM_VNUM.
    static std::string expected_unseen_room_frames(const std::string& exits_value)
    {
        return expected_msdp_table_pair("ROOM", unseen_room_table(exits_value))
            + expected_msdp_pair("ROOM_NAME", "")
            + expected_msdp_pair("ROOM_VNUM", std::to_string(MSDP_UNSEEN_ROOM_VNUM));
    }

    // Empties descriptor_list for the test and restores it after.
    ScopedDescriptorList m_descriptor_list_scope;
    // The hall and its exits.
    ScopedExitTestRooms m_rooms;
    // The player and the connection whose output the tests read.
    ProtocolDescriptor m_context;
};

} // namespace

TEST_F(MsdpRoomUpdateTest, SendsTheExitsTheRoomLineShowsAsATableOfDirectionToRoomNumber)
{
    msdp_room_update(&m_context.character);

    EXPECT_EQ(m_context.read_output(),
        expected_msdp_array_pair("ROOM_EXITS", { "n", "e", "u", "d" })
            + expected_room_frames(mortal_hall_exits_table()));
}

TEST_F(MsdpRoomUpdateTest, WithLegacyExitsSetTheExitsAreAnArrayOfRoomNumbersInRoomExitsOrder)
{
    SET_BIT(PRF_FLAGS(&m_context.character), PRF_LEGACY_EXITS);

    msdp_room_update(&m_context.character);

    EXPECT_EQ(m_context.read_output(),
        expected_msdp_array_pair("ROOM_EXITS", { "n", "e", "u", "d" })
            + expected_room_frames(msdp_array_value(mortal_hall_exit_vnums())));
}

TEST_F(MsdpRoomUpdateTest, AGodIsSentTheHiddenDoorsAndWindowsItSees)
{
    m_context.character.player.level = LEVEL_GOD;

    msdp_room_update(&m_context.character);

    std::string exits_table;
    for (int direction = NORTH; direction <= DOWN; ++direction) {
        exits_table += msdp_table_entry(msdp_letter(direction), destination_vnum(direction));
    }
    EXPECT_EQ(m_context.read_output(),
        expected_msdp_array_pair("ROOM_EXITS", { "n", "e", "s", "w", "u", "d" })
            + expected_room_frames(msdp_table_value(exits_table)));
}

// Fix pin: #611 made a room the player cannot see send its exits but not which room it is;
// before it, the room's name and number were sent with no exits.
TEST_F(MsdpRoomUpdateTest, InTheDarkTheExitsAreSentButNotWhichRoomItIs)
{
    ScopedExitTestRooms::make_dark(ScopedExitTestRooms::HALL);

    msdp_room_update(&m_context.character);

    // ROOM_NAME starts empty, so an empty name is no change and is not sent.
    EXPECT_EQ(m_context.read_output(),
        expected_msdp_array_pair("ROOM_EXITS", { "n", "e", "u", "d" })
            + expected_msdp_table_pair("ROOM", unseen_room_table(mortal_hall_exits_table()))
            + expected_msdp_pair("ROOM_VNUM", std::to_string(MSDP_UNSEEN_ROOM_VNUM)));
}

TEST_F(MsdpRoomUpdateTest, InTheDarkAnExitIntoADarkRoomIsSentWithoutTheRoomItLeadsTo)
{
    ScopedExitTestRooms::make_dark(ScopedExitTestRooms::HALL);
    ScopedExitTestRooms::make_dark(ScopedExitTestRooms::destination(NORTH));

    msdp_room_update(&m_context.character);

    EXPECT_EQ(m_context.read_output(),
        expected_msdp_array_pair("ROOM_EXITS", { "n", "e", "u", "d" })
            + expected_msdp_table_pair("ROOM", unseen_room_table(mortal_hall_exits_table(NORTH)))
            + expected_msdp_pair("ROOM_VNUM", std::to_string(MSDP_UNSEEN_ROOM_VNUM)));
}

TEST_F(MsdpRoomUpdateTest, FromALitRoomAnExitIntoADarkRoomIsSentWithoutTheRoomItLeadsTo)
{
    ScopedExitTestRooms::make_dark(ScopedExitTestRooms::destination(NORTH));

    msdp_room_update(&m_context.character);

    EXPECT_EQ(m_context.read_output(),
        expected_msdp_array_pair("ROOM_EXITS", { "n", "e", "u", "d" })
            + expected_room_frames(mortal_hall_exits_table(NORTH)));
}

TEST_F(MsdpRoomUpdateTest, WithLegacyExitsAnExitIntoADarkRoomHasAnEmptyRoomNumber)
{
    SET_BIT(PRF_FLAGS(&m_context.character), PRF_LEGACY_EXITS);
    ScopedExitTestRooms::make_dark(ScopedExitTestRooms::destination(NORTH));

    msdp_room_update(&m_context.character);

    std::vector<std::string> vnums = mortal_hall_exit_vnums();
    vnums.front().clear();
    EXPECT_EQ(m_context.read_output(),
        expected_msdp_array_pair("ROOM_EXITS", { "n", "e", "u", "d" })
            + expected_room_frames(msdp_array_value(vnums)));
}

TEST_F(MsdpRoomUpdateTest, AnImmortalInTheDarkIsToldEveryRoomItsExitsLeadTo)
{
    m_context.character.player.level = LEVEL_IMMORT;
    ScopedExitTestRooms::make_dark(ScopedExitTestRooms::HALL);
    ScopedExitTestRooms::make_dark(ScopedExitTestRooms::destination(NORTH));

    msdp_room_update(&m_context.character);

    EXPECT_EQ(m_context.read_output(),
        expected_msdp_array_pair("ROOM_EXITS", { "n", "e", "u", "d" })
            + expected_msdp_table_pair("ROOM", unseen_room_table(mortal_hall_exits_table()))
            + expected_msdp_pair("ROOM_VNUM", std::to_string(MSDP_UNSEEN_ROOM_VNUM)));
}

// Fix pin: #611 made going blind clear the room's name and number and keep its exits without
// their rooms; before it, the exits emptied and the name and number stayed.
TEST_F(MsdpRoomUpdateTest, GoingBlindKeepsTheExitsWithoutTheirRoomsAndClearsWhichRoomItIs)
{
    msdp_room_update(&m_context.character);
    m_context.read_output();
    SET_BIT(m_context.character.specials.affected_by, AFF_BLIND);

    msdp_room_update(&m_context.character);

    // The exit letters do not change, so ROOM_EXITS is not sent again.
    EXPECT_EQ(m_context.read_output(), expected_unseen_room_frames(mortal_hall_exits_without_rooms()));
}

// Fix pin: #611 made a sleeper's room unnamed and unnumbered; before it, the name and number
// were sent, and as now no exits.
TEST_F(MsdpRoomUpdateTest, AsleepThePlayerIsSentAnEmptyExitArrayAndNotWhichRoomItIs)
{
    m_context.character.specials.position = POSITION_SLEEPING;

    msdp_room_update(&m_context.character);

    EXPECT_EQ(m_context.read_output(),
        expected_msdp_array_pair("ROOM_EXITS", {})
            + expected_msdp_table_pair("ROOM", unseen_room_table(msdp_table_value("")))
            + expected_msdp_pair("ROOM_VNUM", std::to_string(MSDP_UNSEEN_ROOM_VNUM)));
}

TEST_F(MsdpRoomUpdateTest, MsdpUpdateStoresTheRoomsNameAndNumber)
{
    descriptor_list = &m_context.descriptor;

    msdp_update();

    const protocol_t& protocol = *m_context.descriptor.pProtocol;
    EXPECT_EQ(protocol.variables.text(eMSDP_ROOM_NAME), HALL_NAME);
    EXPECT_EQ(protocol.variables.number(eMSDP_ROOM_VNUM), ScopedExitTestRooms::HALL_VNUM);
}

TEST_F(MsdpRoomUpdateTest, MsdpUpdateSendsNoRoomWhileWhatThePlayerSeesIsUnchanged)
{
    descriptor_list = &m_context.descriptor;
    msdp_room_update(&m_context.character);
    m_context.read_output();

    msdp_update();

    EXPECT_EQ(m_context.read_output(), "");
}

TEST_F(MsdpRoomUpdateTest, MsdpUpdateResendsTheWholeRoomOnceTheRoomGoesDark)
{
    descriptor_list = &m_context.descriptor;
    msdp_room_update(&m_context.character);
    m_context.read_output();
    ScopedExitTestRooms::make_dark(ScopedExitTestRooms::HALL);

    msdp_update();

    // The exit letters do not change, so ROOM_EXITS is not sent again.
    EXPECT_EQ(m_context.read_output(), expected_unseen_room_frames(mortal_hall_exits_table()));
}

TEST_F(MsdpRoomUpdateTest, MsdpUpdateResendsTheWholeRoomOnceThePlayerCanSeeAgain)
{
    descriptor_list = &m_context.descriptor;
    SET_BIT(m_context.character.specials.affected_by, AFF_BLIND);
    msdp_room_update(&m_context.character);
    m_context.read_output();
    REMOVE_BIT(m_context.character.specials.affected_by, AFF_BLIND);

    msdp_update();

    EXPECT_EQ(m_context.read_output(), expected_room_frames(mortal_hall_exits_table()));
}

TEST_F(MsdpRoomUpdateTest, FallingAsleepClearsTheExitsAndWhichRoomItIs)
{
    msdp_room_update(&m_context.character);
    m_context.read_output();
    m_context.character.specials.position = POSITION_SLEEPING;

    msdp_room_update(&m_context.character);

    EXPECT_EQ(m_context.read_output(),
        expected_msdp_array_pair("ROOM_EXITS", {})
            + expected_unseen_room_frames(msdp_table_value("")));
}

TEST_F(MsdpRoomUpdateTest, MsdpUpdateResendsTheRoomOnceThePlayerFallsAsleepInTheDark)
{
    descriptor_list = &m_context.descriptor;
    ScopedExitTestRooms::make_dark(ScopedExitTestRooms::HALL);
    msdp_room_update(&m_context.character);
    m_context.read_output();
    m_context.character.specials.position = POSITION_SLEEPING;

    msdp_update();

    // ROOM_NAME and ROOM_VNUM already say the room is unseen, so only the exits change.
    EXPECT_EQ(m_context.read_output(),
        expected_msdp_array_pair("ROOM_EXITS", {})
            + expected_msdp_table_pair("ROOM", unseen_room_table(msdp_table_value(""))));
}

TEST_F(MsdpRoomUpdateTest, MsdpUpdateResendsTheRoomOnceThePlayerWakesInTheDark)
{
    descriptor_list = &m_context.descriptor;
    ScopedExitTestRooms::make_dark(ScopedExitTestRooms::HALL);
    m_context.character.specials.position = POSITION_SLEEPING;
    msdp_room_update(&m_context.character);
    m_context.read_output();
    m_context.character.specials.position = POSITION_STANDING;

    msdp_update();

    EXPECT_EQ(m_context.read_output(),
        expected_msdp_array_pair("ROOM_EXITS", { "n", "e", "u", "d" })
            + expected_msdp_table_pair("ROOM", unseen_room_table(mortal_hall_exits_table())));
}

TEST_F(MsdpRoomUpdateTest, MsdpUpdateResendsTheRoomOnceThePlayerGoesBlindInTheDark)
{
    descriptor_list = &m_context.descriptor;
    ScopedExitTestRooms::make_dark(ScopedExitTestRooms::HALL);
    msdp_room_update(&m_context.character);
    m_context.read_output();
    SET_BIT(m_context.character.specials.affected_by, AFF_BLIND);

    msdp_update();

    // The exit letters do not change, so ROOM_EXITS is not sent again.
    EXPECT_EQ(m_context.read_output(),
        expected_msdp_table_pair("ROOM", unseen_room_table(mortal_hall_exits_without_rooms())));
}

TEST_F(MsdpRoomUpdateTest, MsdpUpdateResendsTheRoomOnceARoomAnExitLeadsToGoesDark)
{
    descriptor_list = &m_context.descriptor;
    msdp_room_update(&m_context.character);
    m_context.read_output();
    ScopedExitTestRooms::make_dark(ScopedExitTestRooms::destination(NORTH));

    msdp_update();

    EXPECT_EQ(m_context.read_output(),
        expected_msdp_table_pair("ROOM", hall_room_table(mortal_hall_exits_table(NORTH))));
}

TEST_F(MsdpRoomUpdateTest, WhileThePlayerWritesANoteNoRoomIsSentAndTheClientKeepsItsRoom)
{
    descriptor_list = &m_context.descriptor;
    msdp_room_update(&m_context.character);
    m_context.read_output();
    SET_BIT(PLR_FLAGS(&m_context.character), PLR_WRITING);

    msdp_update();
    msdp_room_update(&m_context.character);

    EXPECT_EQ(m_context.read_output(), "");
    const protocol_t& protocol = *m_context.descriptor.pProtocol;
    EXPECT_EQ(protocol.variables.text(eMSDP_ROOM_NAME), HALL_NAME);
    EXPECT_EQ(protocol.variables.number(eMSDP_ROOM_VNUM), ScopedExitTestRooms::HALL_VNUM);
}

TEST_F(MsdpRoomUpdateTest, FinishingANoteInTheSameRoomSendsNoRoom)
{
    descriptor_list = &m_context.descriptor;
    msdp_room_update(&m_context.character);
    m_context.read_output();
    SET_BIT(PLR_FLAGS(&m_context.character), PLR_WRITING);
    msdp_update();
    REMOVE_BIT(PLR_FLAGS(&m_context.character), PLR_WRITING);

    msdp_update();

    EXPECT_EQ(m_context.read_output(), "");
}

TEST_F(MsdpRoomUpdateTest, ARoomHeldBackWhileThePlayerWroteIsSentOnceTheWritingEnds)
{
    descriptor_list = &m_context.descriptor;
    msdp_room_update(&m_context.character);
    m_context.read_output();
    SET_BIT(PLR_FLAGS(&m_context.character), PLR_WRITING);
    // A room with the hall's exits but another name, as a teleport into a like room would give;
    // ScopedExitTestRooms restores the hall's own name when the test ends.
    char other_name[] = "Exit Test Annex";
    world[ScopedExitTestRooms::HALL].name = other_name;
    msdp_room_update(&m_context.character);
    EXPECT_EQ(m_context.read_output(), "");
    REMOVE_BIT(PLR_FLAGS(&m_context.character), PLR_WRITING);

    msdp_update();

    // Only the changed values are sent: the exits and the room's number are the same.
    EXPECT_EQ(m_context.read_output(),
        expected_msdp_table_pair("ROOM", hall_room_table(mortal_hall_exits_table(), other_name))
            + expected_msdp_pair("ROOM_NAME", other_name));
}

TEST_F(MsdpRoomUpdateTest, AnExitToRealRoomZeroIsSent)
{
    for (int direction = NORTH; direction <= DOWN; ++direction) {
        m_rooms.remove_exit(direction);
    }
    m_rooms.set_exit(NORTH, 0, 0);
    m_rooms.set_exit(EAST, 0, NOWHERE);

    msdp_room_update(&m_context.character);

    EXPECT_EQ(m_context.read_output(),
        expected_msdp_array_pair("ROOM_EXITS", { "n" })
            + expected_room_frames(
                msdp_table_value(msdp_table_entry("n", std::to_string(world[0].number)))));
}

TEST_F(MsdpRoomUpdateTest, SettingLegacyExitsResendsTheRoomAtOnce)
{
    m_context.descriptor.output = m_context.descriptor.small_outbuf;
    m_context.descriptor.small_outbuf[0] = '\0';
    m_context.descriptor.bufspace = SMALL_BUFSIZE - 1;
    msdp_room_update(&m_context.character);
    m_context.read_output();

    char on_argument[] = "on";
    do_gen_tog(&m_context.character, on_argument, nullptr, 0, SCMD_LEGACY_EXITS);

    EXPECT_TRUE(PRF_FLAGGED(&m_context.character, PRF_LEGACY_EXITS));
    EXPECT_EQ(m_context.read_output(),
        expected_msdp_table_pair(
            "ROOM", hall_room_table(msdp_array_value(mortal_hall_exit_vnums()))));
    const std::string sent_text(m_context.descriptor.output);
    EXPECT_NE(sent_text.find("list of room numbers"), std::string::npos);
}

namespace {

// What 'set msdp' with no value shows a player in 'standard' mode.
const std::string STANDARD_MODE_OPTIONS
    = "MSDP mode: standard. Options: always, standard, off. See 'help msdp'.\r\n";
// What 'set msdp always' tells the player.
const std::string ALWAYS_CHOSEN = "MSDP mode is now always: your MUD client gets all MSDP data as "
                                  "it changes.\r\n";
// What 'set msdp standard' tells the player.
const std::string STANDARD_CHOSEN = "MSDP mode is now standard: your MUD client chooses which MSDP "
                                    "data it gets.\r\n";
// What 'set msdp off' tells the player.
const std::string OFF_CHOSEN = "MSDP mode is now off: your MUD client gets no MSDP data.\r\n";
// What a player in 'always' mode is told when its client sends UNREPORT or RESET.
const std::string UNREPORT_IGNORED_NOTICE
    = "Your MUD client asked to stop receiving some MSDP data, but 'set msdp always' sends "
      "everything. Type 'set msdp standard' to let your client choose.\r\n";
// What a player in 'standard' mode is told when its client agreed to MSDP but asked for no data.
const std::string NOTHING_REPORTED_HINT
    = "Your MUD client supports MSDP but has not asked for any data. If its gauges or map stay "
      "empty, type 'set msdp always'; 'set msdp off' stops this message.\r\n";
// The pulses a character spends in the game before the 'standard' mode hint is weighed.
constexpr int HINT_DELAY_PULSES = NOTHING_REPORTED_HINT_SECONDS * TICS_PER_SECOND;

// A player in the game, in the 'standard' MSDP mode, on a connection whose client agreed to MSDP,
// with the text the game sends the player kept in the connection's output buffer.
class MsdpModeTest : public ::testing::Test {
protected:
    void SetUp() override
    {
        initialize_msdp_player(&m_context.character, "Chooser");
        m_context.character.desc = &m_context.descriptor;
        m_context.descriptor.connected = CON_PLYNG;
        m_context.descriptor.pProtocol->served_mode = msdp_mode::standard;
        clear_player_text();
    }

    // Empties the text kept for the player.
    void clear_player_text()
    {
        m_context.descriptor.output = m_context.descriptor.small_outbuf;
        m_context.descriptor.small_outbuf[0] = '\0';
        m_context.descriptor.bufptr = 0;
        m_context.descriptor.bufspace = SMALL_BUFSIZE - 1;
    }

    // The text the game has sent the player since it was last cleared.
    std::string player_text() const { return std::string(m_context.descriptor.output); }

    // Sends 'set msdp argument' for the player and returns the text the game sends the player.
    std::string set_msdp(std::string_view argument)
    {
        clear_player_text();
        std::string command = "msdp ";
        command.append(argument);
        do_set(&m_context.character, command.data(), nullptr, 0, 0);
        return player_text();
    }

    // Puts the player in mode as if the last update had already served it in mode, so the next
    // update finds no switch of mode.
    void use_mode(msdp_mode mode)
    {
        set_msdp_mode(m_context.character, mode);
        m_context.descriptor.pProtocol->served_mode = mode;
    }

    // Stores the player's name as CHARACTER_NAME, then marks every variable clean, so an update
    // sends only what changes after it, or a snapshot.
    void mark_every_variable_sent()
    {
        MSDPSetString(&m_context.descriptor, eMSDP_CHARACTER_NAME, "Chooser");
        for (int variable_index = eMSDP_NONE + 1; variable_index < eMSDP_MAX; ++variable_index) {
            m_context.descriptor.pProtocol->variables.mark_clean(
                static_cast<variable_t>(variable_index));
        }
    }

    // Counts pulses of the player in the game, and returns the text the player was sent by them.
    std::string text_after_pulses(int pulses)
    {
        clear_player_text();
        for (int pulse = 0; pulse < pulses; ++pulse) {
            MSDPNoteInGamePulse(&m_context.descriptor);
        }
        return player_text();
    }

    // Runs pulses of the player in the game as msdp_update does, counting each and then updating
    // the client, and returns the text the player was sent by them.
    std::string text_after_updates(int pulses)
    {
        clear_player_text();
        for (int pulse = 0; pulse < pulses; ++pulse) {
            MSDPNoteInGamePulse(&m_context.descriptor);
            MSDPUpdate(&m_context.descriptor);
        }
        return player_text();
    }

    // Counts the pulses that bring the 'standard' mode hint's delay to an end, and returns the
    // text the player was sent by the last of them.
    std::string text_after_hint_delay()
    {
        text_after_pulses(HINT_DELAY_PULSES - 1);
        return text_after_pulses(1);
    }

    // Empties descriptor_list for the test and restores it after.
    ScopedDescriptorList m_descriptor_list_scope;
    // The player and its connection.
    ProtocolDescriptor m_context;
};

} // namespace

TEST(MsdpMode, ThePreferenceBitsChooseTheMode)
{
    char_data character {};

    EXPECT_EQ(msdp_mode_of(character), msdp_mode::off);
    PRF_FLAGS(&character) = PRF_MSDP_STANDARD;
    EXPECT_EQ(msdp_mode_of(character), msdp_mode::off);
    PRF_FLAGS(&character) = PRF_MSDP;
    EXPECT_EQ(msdp_mode_of(character), msdp_mode::always);
    PRF_FLAGS(&character) = PRF_MSDP | PRF_MSDP_STANDARD;
    EXPECT_EQ(msdp_mode_of(character), msdp_mode::standard);

    EXPECT_STREQ(msdp_mode_name(msdp_mode::off), "off");
    EXPECT_STREQ(msdp_mode_name(msdp_mode::always), "always");
    EXPECT_STREQ(msdp_mode_name(msdp_mode::standard), "standard");
}

TEST(MsdpMode, AnNpcIsAlwaysOff)
{
    char_data mob {};
    SET_BIT(mob.specials2.act, MOB_ISNPC);
    PRF_FLAGS(&mob) = PRF_MSDP;

    EXPECT_EQ(msdp_mode_of(mob), msdp_mode::off);
}

TEST(MsdpMode, SettingAModeWritesOnlyItsTwoBits)
{
    char_data character {};
    PRF_FLAGS(&character) = PRF_BRIEF;

    set_msdp_mode(character, msdp_mode::standard);
    EXPECT_EQ(PRF_FLAGS(&character), PRF_BRIEF | PRF_MSDP | PRF_MSDP_STANDARD);
    set_msdp_mode(character, msdp_mode::always);
    EXPECT_EQ(PRF_FLAGS(&character), PRF_BRIEF | PRF_MSDP);
    set_msdp_mode(character, msdp_mode::off);
    EXPECT_EQ(PRF_FLAGS(&character), PRF_BRIEF);
}

TEST(MsdpMode, EachModeIsNamedInAnyCaseAndOnNamesAlways)
{
    EXPECT_EQ(msdp_mode_named("Always"), msdp_mode::always);
    EXPECT_EQ(msdp_mode_named("ON"), msdp_mode::always);
    EXPECT_EQ(msdp_mode_named("standard"), msdp_mode::standard);
    EXPECT_EQ(msdp_mode_named("off"), msdp_mode::off);
    EXPECT_FALSE(msdp_mode_named("toggle").has_value());
    EXPECT_FALSE(msdp_mode_named("").has_value());
}

TEST_F(MsdpModeTest, SetMsdpWithNoValueOrAnUnknownOneShowsTheModeAndTheOptions)
{
    EXPECT_EQ(set_msdp(""), STANDARD_MODE_OPTIONS);
    EXPECT_EQ(set_msdp("toggle"), STANDARD_MODE_OPTIONS);
    EXPECT_EQ(msdp_mode_of(m_context.character), msdp_mode::standard);

    use_mode(msdp_mode::off);
    EXPECT_EQ(set_msdp(""), "MSDP mode: off. Options: always, standard, off. See 'help msdp'.\r\n");
}

TEST_F(MsdpModeTest, SetMsdpChoosesEachModeInAnyCaseAndTellsThePlayer)
{
    EXPECT_EQ(set_msdp("ALWAYS"), ALWAYS_CHOSEN);
    EXPECT_EQ(msdp_mode_of(m_context.character), msdp_mode::always);

    EXPECT_EQ(set_msdp("off"), OFF_CHOSEN);
    EXPECT_EQ(msdp_mode_of(m_context.character), msdp_mode::off);
    EXPECT_FALSE(PRF_FLAGGED(&m_context.character, PRF_MSDP_STANDARD));

    EXPECT_EQ(set_msdp("on"), ALWAYS_CHOSEN);
    EXPECT_EQ(msdp_mode_of(m_context.character), msdp_mode::always);

    EXPECT_EQ(set_msdp("Standard"), STANDARD_CHOSEN);
    EXPECT_EQ(msdp_mode_of(m_context.character), msdp_mode::standard);
}

TEST_F(MsdpModeTest, SetMsdpIgnoresTrailingSpacesAndTabs)
{
    EXPECT_EQ(set_msdp("off \t"), OFF_CHOSEN);
    EXPECT_EQ(msdp_mode_of(m_context.character), msdp_mode::off);

    EXPECT_EQ(set_msdp("always\t \t"), ALWAYS_CHOSEN);
    EXPECT_EQ(msdp_mode_of(m_context.character), msdp_mode::always);
}

TEST_F(MsdpModeTest, SetMsdpAlwaysSendsEveryServerVariableOnTheNextUpdate)
{
    MSDPUpdate(&m_context.descriptor);
    mark_every_variable_sent();
    m_context.read_output();

    set_msdp("always");
    MSDPUpdate(&m_context.descriptor);

    const std::string snapshot = m_context.read_output();
    EXPECT_NE(snapshot.find(expected_msdp_pair("CHARACTER_NAME", "Chooser")), std::string::npos);
    EXPECT_NE(snapshot.find(expected_msdp_pair("SPELL_POWER", "0")), std::string::npos);
    EXPECT_EQ(snapshot.find("ANSI_COLORS"), std::string::npos) << "A client-set value was sent.";
    EXPECT_EQ(snapshot.find("BUTTON_1"), std::string::npos) << "A GUI layout was sent.";

    // Choosing 'always' again is no switch, so it brings no second snapshot.
    set_msdp("on");
    MSDPUpdate(&m_context.descriptor);
    EXPECT_EQ(m_context.read_output(), "");
}

TEST_F(MsdpModeTest, AModeChangedOutsideTheGameSendsASnapshotOnEnteringIt)
{
    MSDPUpdate(&m_context.descriptor);
    mark_every_variable_sent();
    m_context.read_output();

    // At the account menu the mode changes, as the account-wide copy from a sibling does.
    m_context.descriptor.connected = CON_ACCTMENU;
    set_msdp_mode(m_context.character, msdp_mode::always);
    MSDPUpdate(&m_context.descriptor);
    EXPECT_EQ(m_context.read_output(), "");

    m_context.descriptor.connected = CON_PLYNG;
    MSDPUpdate(&m_context.descriptor);

    EXPECT_NE(m_context.read_output().find(expected_msdp_pair("CHARACTER_NAME", "Chooser")),
        std::string::npos);
}

TEST_F(MsdpModeTest, TurningMsdpOffAndOnAgainInAlwaysModeSendsASnapshot)
{
    use_mode(msdp_mode::always);
    mark_every_variable_sent();
    MSDPUpdate(&m_context.descriptor);
    EXPECT_EQ(m_context.read_output(), "") << "No switch of mode, so no snapshot.";

    char player_input[MAX_INPUT_LENGTH] = { '\0' };
    feed_protocol_input(&m_context.descriptor, telnet_sequence(DONT, TELOPT_MSDP), player_input);
    MSDPUpdate(&m_context.descriptor);
    feed_protocol_input(&m_context.descriptor, telnet_sequence(DO, TELOPT_MSDP), player_input);
    m_context.read_output();
    MSDPUpdate(&m_context.descriptor);

    EXPECT_NE(m_context.read_output().find(expected_msdp_pair("CHARACTER_NAME", "Chooser")),
        std::string::npos);
}

TEST_F(MsdpModeTest, DontAndDoInOneReadInAlwaysModeSendsASnapshot)
{
    use_mode(msdp_mode::always);
    mark_every_variable_sent();
    const std::string off_and_on
        = telnet_sequence(DONT, TELOPT_MSDP) + telnet_sequence(DO, TELOPT_MSDP);

    char player_input[MAX_INPUT_LENGTH] = { '\0' };
    feed_protocol_input(&m_context.descriptor, off_and_on, player_input);
    m_context.read_output();
    MSDPUpdate(&m_context.descriptor);

    EXPECT_NE(m_context.read_output().find(expected_msdp_pair("CHARACTER_NAME", "Chooser")),
        std::string::npos);
}

TEST_F(MsdpModeTest, DontAndDoInOneReadInStandardModeSendsTheReportedValuesAgain)
{
    feed_msdp_command(&m_context.descriptor, "REPORT", "HEALTH");
    MSDPSetNumber(&m_context.descriptor, eMSDP_HEALTH, 40);
    MSDPUpdate(&m_context.descriptor);
    ASSERT_EQ(m_context.read_output(), expected_msdp_pair("HEALTH", "40"));
    const std::string off_and_on
        = telnet_sequence(DONT, TELOPT_MSDP) + telnet_sequence(DO, TELOPT_MSDP);

    char player_input[MAX_INPUT_LENGTH] = { '\0' };
    feed_protocol_input(&m_context.descriptor, off_and_on, player_input);
    m_context.read_output();
    MSDPUpdate(&m_context.descriptor);

    EXPECT_EQ(m_context.read_output(), expected_msdp_pair("HEALTH", "40"));
}

TEST_F(MsdpModeTest, AlwaysSendsEveryDirtyVariableReportedOrNot)
{
    use_mode(msdp_mode::always);
    enable_msdp_reports(m_context.descriptor.pProtocol, { eMSDP_MANA });
    MSDPSetNumber(&m_context.descriptor, eMSDP_HEALTH, 87);
    MSDPSetNumber(&m_context.descriptor, eMSDP_MANA, 12);

    MSDPUpdate(&m_context.descriptor);

    EXPECT_EQ(m_context.read_output(),
        expected_msdp_pair("HEALTH", "87") + expected_msdp_pair("MANA", "12"));
}

TEST_F(MsdpModeTest, StandardSendsOnlyTheReportedVariables)
{
    enable_msdp_reports(m_context.descriptor.pProtocol, { eMSDP_MANA });
    MSDPSetNumber(&m_context.descriptor, eMSDP_HEALTH, 87);
    MSDPSetNumber(&m_context.descriptor, eMSDP_MANA, 12);

    MSDPUpdate(&m_context.descriptor);
    MSDPFlush(&m_context.descriptor, eMSDP_HEALTH);

    EXPECT_EQ(m_context.read_output(), expected_msdp_pair("MANA", "12"));
}

TEST_F(MsdpModeTest, OffSendsNothingEvenWhenAskedAndKeepsTheVariablesDirty)
{
    use_mode(msdp_mode::off);
    enable_msdp_reports(m_context.descriptor.pProtocol, { eMSDP_HEALTH });
    MSDPSetNumber(&m_context.descriptor, eMSDP_HEALTH, 87);

    MSDPUpdate(&m_context.descriptor);
    feed_msdp_command(&m_context.descriptor, "SEND", "HEALTH");

    EXPECT_EQ(m_context.read_output(), "");
    EXPECT_TRUE(m_context.descriptor.pProtocol->variables.is_dirty(eMSDP_HEALTH));
}

TEST_F(MsdpModeTest, OutsideTheGameAlwaysSendsOnlyReportedVariablesThatNeedNoCharacter)
{
    use_mode(msdp_mode::always);
    m_context.descriptor.connected = CON_ACCTMENU;
    for (int variable_index = eMSDP_NONE + 1; variable_index < eMSDP_MAX; ++variable_index) {
        m_context.descriptor.pProtocol->variables.mark_dirty(
            static_cast<variable_t>(variable_index));
    }

    MSDPUpdate(&m_context.descriptor);
    feed_msdp_command(&m_context.descriptor, "REPORT", "HEALTH");
    EXPECT_EQ(m_context.read_output(), "");

    feed_msdp_command(&m_context.descriptor, "REPORT", "SERVER_ID");
    EXPECT_EQ(m_context.read_output(), expected_msdp_pair("SERVER_ID", MUD_NAME));
}

TEST_F(MsdpModeTest, ReportReportableVariablesOrAllReportsEveryVariableTheListNames)
{
    feed_msdp_command(&m_context.descriptor, "REPORT", "REPORTABLE_VARIABLES");

    const msdp_variables_t& variables = m_context.descriptor.pProtocol->variables;
    EXPECT_TRUE(variables.is_reported(eMSDP_HEALTH));
    EXPECT_TRUE(variables.is_reported(eMSDP_SERVER_ID));
    EXPECT_TRUE(variables.is_reported(eMSDP_CLIENT_NAME));
    EXPECT_FALSE(variables.is_reported(eMSDP_BUTTON_1)) << "GUI layouts are not listed.";
    EXPECT_FALSE(variables.is_reported(eMSDP_GAUGE_1)) << "GUI layouts are not listed.";
    // A variable that needs no character is sent at once, as for its own REPORT.
    EXPECT_NE(m_context.read_output().find(expected_msdp_pair("SERVER_ID", MUD_NAME)),
        std::string::npos);

    feed_msdp_command(&m_context.descriptor, "RESET", "REPORTED_VARIABLES");
    feed_msdp_command(&m_context.descriptor, "REPORT", "all");
    EXPECT_TRUE(variables.is_reported(eMSDP_HEALTH));
    EXPECT_FALSE(variables.is_reported(eMSDP_BUTTON_1));
}

namespace {

// Feeds descriptor one MSDP message carrying payload, in one read.
void feed_msdp_message(descriptor_data* descriptor, const std::string& payload)
{
    char player_input[MAX_INPUT_LENGTH] = { '\0' };
    feed_protocol_input(descriptor, msdp_packet(payload), player_input);
}

// A pair's value naming value copies times, each with its own MSDP_VAL.
std::string repeated_values(const std::string& value, int copies)
{
    const std::vector<std::string> values(static_cast<std::size_t>(copies), value);
    return msdp_repeated_values(values);
}

} // namespace

TEST_F(MsdpModeTest, RepeatedReportAllInOneMessageSendsEachVariableOnce)
{
    // Outside the game, where only the variables that need no character are sent at once.
    ProtocolDescriptor reference;
    reference.descriptor.connected = CON_ACCTMENU;
    feed_msdp_message(&reference.descriptor, msdp_pair_payload("REPORT", "ALL"));
    const std::string single_report_output = reference.read_output();
    ASSERT_EQ(count_msdp_frames(single_report_output, "SERVER_ID"), 1);
    m_context.descriptor.connected = CON_ACCTMENU;

    const std::string repeated_reports = msdp_pair_payload("REPORT", repeated_values("ALL", 50))
        + msdp_pair_payload("REPORT", "REPORTABLE_VARIABLES");
    feed_msdp_message(&m_context.descriptor, repeated_reports);

    EXPECT_EQ(m_context.read_output(), single_report_output);
}

TEST_F(MsdpModeTest, AReportInALaterMessageSendsTheValueAgain)
{
    feed_msdp_command(&m_context.descriptor, "REPORT", "SERVER_ID");
    ASSERT_EQ(m_context.read_output(), expected_msdp_pair("SERVER_ID", MUD_NAME));

    // A client reloading its scripts reports again and expects the current value.
    feed_msdp_command(&m_context.descriptor, "REPORT", "SERVER_ID");

    EXPECT_EQ(m_context.read_output(), expected_msdp_pair("SERVER_ID", MUD_NAME));
    EXPECT_TRUE(m_context.descriptor.pProtocol->variables.is_reported(eMSDP_SERVER_ID));
}

TEST_F(MsdpModeTest, RepeatedSendInOneMessageSendsTheVariableOnce)
{
    feed_msdp_message(&m_context.descriptor,
        msdp_pair_payload("SEND", repeated_values("SERVER_ID", 20))
            + msdp_pair_payload("REPORT", "SERVER_ID") + msdp_pair_payload("SEND", "server_id"));

    EXPECT_EQ(m_context.read_output(), expected_msdp_pair("SERVER_ID", MUD_NAME));
}

TEST_F(MsdpModeTest, RepeatedListInOneMessageAnswersEachListOnce)
{
    ProtocolDescriptor reference;
    feed_msdp_message(&reference.descriptor,
        msdp_pair_payload("LIST", "COMMANDS") + msdp_pair_payload("LIST", "LISTS"));
    const std::string single_lists_output = reference.read_output();

    feed_msdp_message(&m_context.descriptor,
        msdp_pair_payload("LIST", repeated_values("COMMANDS", 20))
            + msdp_pair_payload("LIST", repeated_values("LISTS", 20))
            + msdp_pair_payload("LIST", "commands"));

    EXPECT_EQ(m_context.read_output(), single_lists_output);
}

TEST_F(MsdpModeTest, AMessageCarriesOutAtMost256CommandsAndLogsTheRestOnce)
{
    EXPECT_EQ(MAX_MSDP_COMMANDS_PER_MESSAGE, 256);
    const std::string unknown_sends
        = msdp_pair_payload("SEND", repeated_values("NOPE", 255));

    testing::internal::CaptureStderr();
    const std::string at_limit = unknown_sends + msdp_pair_payload("SEND", "SERVER_ID");
    feed_msdp_message(&m_context.descriptor, at_limit);
    EXPECT_EQ(testing::internal::GetCapturedStderr(), "") << "The 256th command was refused.";
    EXPECT_EQ(m_context.read_output(), expected_msdp_pair("SERVER_ID", MUD_NAME));

    const std::string over_limit = unknown_sends + msdp_pair_payload("SEND", "X")
        + msdp_pair_payload("SEND", "SERVER_ID");
    testing::internal::CaptureStderr();
    feed_msdp_message(&m_context.descriptor, over_limit);
    feed_msdp_message(&m_context.descriptor, over_limit);
    const std::string logged = testing::internal::GetCapturedStderr();

    EXPECT_EQ(m_context.read_output(), "") << "A command past the limit was carried out.";
    EXPECT_EQ(std::count(logged.begin(), logged.end(), '\n'), 1) << logged;
    EXPECT_NE(logged.find("carried more than 256 commands"), std::string::npos) << logged;
}

TEST_F(MsdpModeTest, UnreportInAlwaysModeKeepsSendingAndTellsThePlayerOnce)
{
    use_mode(msdp_mode::always);
    disable_all_msdp_reports(m_context.descriptor.pProtocol);
    feed_msdp_command(&m_context.descriptor, "REPORT", "HEALTH");
    MSDPUpdate(&m_context.descriptor);
    m_context.read_output();
    MSDPSetNumber(&m_context.descriptor, eMSDP_HEALTH, 40);
    clear_player_text();

    feed_msdp_command(&m_context.descriptor, "UNREPORT", "HEALTH");
    feed_msdp_command(&m_context.descriptor, "UNREPORT", "MANA");

    EXPECT_EQ(player_text(), UNREPORT_IGNORED_NOTICE);
    EXPECT_FALSE(m_context.descriptor.pProtocol->variables.is_reported(eMSDP_HEALTH));
    MSDPUpdate(&m_context.descriptor);
    EXPECT_EQ(m_context.read_output(), expected_msdp_pair("HEALTH", "40"));

    // The unreport is kept for 'standard' mode.
    use_mode(msdp_mode::standard);
    MSDPSetNumber(&m_context.descriptor, eMSDP_HEALTH, 41);
    MSDPUpdate(&m_context.descriptor);
    EXPECT_EQ(m_context.read_output(), "");
}

TEST_F(MsdpModeTest, ResetInAlwaysModeKeepsSendingAndSharesTheUnreportNotice)
{
    use_mode(msdp_mode::always);
    disable_all_msdp_reports(m_context.descriptor.pProtocol);
    feed_msdp_command(&m_context.descriptor, "REPORT", "HEALTH");
    MSDPSetNumber(&m_context.descriptor, eMSDP_HEALTH, 40);
    clear_player_text();

    feed_msdp_command(&m_context.descriptor, "RESET", "REPORTED_VARIABLES");
    EXPECT_EQ(player_text(), UNREPORT_IGNORED_NOTICE);
    clear_player_text();
    feed_msdp_command(&m_context.descriptor, "UNREPORT", "MANA");
    EXPECT_EQ(player_text(), "") << "The notice came twice on one connection.";

    EXPECT_FALSE(m_context.descriptor.pProtocol->variables.is_reported(eMSDP_HEALTH));
    EXPECT_TRUE(m_context.descriptor.pProtocol->variables.is_dirty(eMSDP_HEALTH));
    MSDPUpdate(&m_context.descriptor);
    EXPECT_EQ(m_context.read_output(), expected_msdp_pair("HEALTH", "40"));
}

TEST_F(MsdpModeTest, UnreportInStandardModeTellsThePlayerNothing)
{
    feed_msdp_command(&m_context.descriptor, "REPORT", "HEALTH");
    clear_player_text();

    feed_msdp_command(&m_context.descriptor, "UNREPORT", "HEALTH");

    EXPECT_EQ(player_text(), "");
    EXPECT_FALSE(m_context.descriptor.pProtocol->variables.is_reported(eMSDP_HEALTH));
}

TEST_F(MsdpModeTest, StandardModeWithNothingAskedHintsOnceAfterTheDelay)
{
    EXPECT_EQ(NOTHING_REPORTED_HINT_SECONDS, 10);

    EXPECT_EQ(text_after_pulses(HINT_DELAY_PULSES - 1), "")
        << "The hint came before the delay ended.";
    EXPECT_EQ(text_after_pulses(1), NOTHING_REPORTED_HINT);

    EXPECT_EQ(text_after_pulses(HINT_DELAY_PULSES), "");
    MSDPNoteGameEntry(&m_context.descriptor);
    EXPECT_EQ(text_after_pulses(HINT_DELAY_PULSES), "") << "The hint came twice on one connection.";
}

TEST_F(MsdpModeTest, TheHintDelayCountsFromTheLatestEntryIntoTheGame)
{
    EXPECT_EQ(text_after_pulses(HINT_DELAY_PULSES - 1), "");

    // The player leaves for the account menu, where nothing counts, and enters again.
    m_context.descriptor.connected = CON_ACCTMENU;
    EXPECT_EQ(text_after_pulses(HINT_DELAY_PULSES), "");
    m_context.descriptor.connected = CON_PLYNG;
    MSDPNoteGameEntry(&m_context.descriptor);

    EXPECT_EQ(text_after_pulses(HINT_DELAY_PULSES - 1), "");
    EXPECT_EQ(text_after_pulses(1), NOTHING_REPORTED_HINT);
}

TEST_F(MsdpModeTest, NoHintWhenTheClientReportsSomething)
{
    feed_msdp_command(&m_context.descriptor, "REPORT", "HEALTH");

    EXPECT_EQ(text_after_hint_delay(), "");
}

TEST_F(MsdpModeTest, NoHintWhenTheClientOnlySends)
{
    feed_msdp_command(&m_context.descriptor, "SEND", "HEALTH");

    EXPECT_EQ(text_after_hint_delay(), "");
}

TEST_F(MsdpModeTest, ListingAndSettingAClientValueAreNotAskingForData)
{
    feed_msdp_command(&m_context.descriptor, "LIST", "COMMANDS");
    feed_msdp_command(&m_context.descriptor, "CLIENT_NAME", "Mudlet");

    EXPECT_EQ(text_after_hint_delay(), NOTHING_REPORTED_HINT);
}

TEST_F(MsdpModeTest, AReportAfterTheHintBringsNothingFurther)
{
    ASSERT_EQ(text_after_hint_delay(), NOTHING_REPORTED_HINT);
    feed_msdp_command(&m_context.descriptor, "REPORT", "HEALTH");

    EXPECT_EQ(text_after_pulses(HINT_DELAY_PULSES), "");
    MSDPNoteGameEntry(&m_context.descriptor);
    EXPECT_EQ(text_after_pulses(HINT_DELAY_PULSES), "");
}

TEST_F(MsdpModeTest, AReportOrSendOfUnknownNamesOnlyStillHints)
{
    feed_msdp_command(&m_context.descriptor, "REPORT", "NO_SUCH_VARIABLE");
    feed_msdp_command(&m_context.descriptor, "SEND", "NOR_THIS_ONE");

    EXPECT_EQ(text_after_hint_delay(), NOTHING_REPORTED_HINT);
}

TEST_F(MsdpModeTest, NoHintWhenTheClientReportsAll)
{
    feed_msdp_command(&m_context.descriptor, "REPORT", "ALL");

    EXPECT_EQ(text_after_hint_delay(), "");
}

TEST_F(MsdpModeTest, TheHintAlsoComesForAClientThatAgreedToAtcp)
{
    char player_input[MAX_INPUT_LENGTH] = { '\0' };
    const std::string atcp_instead
        = telnet_sequence(DONT, TELOPT_MSDP) + telnet_sequence(WILL, TELOPT_ATCP);
    feed_protocol_input(&m_context.descriptor, atcp_instead, player_input);
    ASSERT_FALSE(m_context.descriptor.pProtocol->msdp_enabled);
    ASSERT_TRUE(m_context.descriptor.pProtocol->atcp_enabled);

    // Turning MSDP off and ATCP on starts the delay again.
    EXPECT_EQ(text_after_updates(HINT_DELAY_PULSES - 1), "");
    EXPECT_EQ(text_after_updates(1), NOTHING_REPORTED_HINT);
}

TEST_F(MsdpModeTest, ChoosingStandardInTheGameStartsTheHintDelayAgain)
{
    use_mode(msdp_mode::always);
    EXPECT_EQ(text_after_updates(HINT_DELAY_PULSES - 1), "");

    set_msdp("standard");

    EXPECT_EQ(text_after_updates(HINT_DELAY_PULSES - 1), "")
        << "The hint came before the delay after the switch ended.";
    EXPECT_EQ(text_after_updates(1), NOTHING_REPORTED_HINT);

    // The hint still comes at most once per connection.
    set_msdp("always");
    text_after_updates(1);
    set_msdp("standard");
    EXPECT_EQ(text_after_updates(HINT_DELAY_PULSES), "");
}

TEST_F(MsdpModeTest, StandardCopiedFromAnotherCharacterStartsTheHintDelayAgain)
{
    use_mode(msdp_mode::off);
    EXPECT_EQ(text_after_updates(HINT_DELAY_PULSES), "");

    // The account-wide copy of another character's choice sets the bits directly.
    set_msdp_mode(m_context.character, msdp_mode::standard);

    EXPECT_EQ(text_after_updates(HINT_DELAY_PULSES - 1), "");
    EXPECT_EQ(text_after_updates(1), NOTHING_REPORTED_HINT);
}

TEST_F(MsdpModeTest, NoHintInAlwaysOrOffMode)
{
    use_mode(msdp_mode::always);
    EXPECT_EQ(text_after_hint_delay(), "");

    MSDPNoteGameEntry(&m_context.descriptor);
    use_mode(msdp_mode::off);
    EXPECT_EQ(text_after_hint_delay(), "");
}

TEST(MsdpModeHint, NoHintForAClientThatNeverAgreedToMsdp)
{
    ScopedDescriptorList descriptor_list_scope;
    ProtocolDescriptor context(msdp_agreement::none);
    initialize_msdp_player(&context.character, "Chooser");
    context.character.desc = &context.descriptor;
    context.descriptor.connected = CON_PLYNG;
    context.descriptor.output = context.descriptor.small_outbuf;
    context.descriptor.small_outbuf[0] = '\0';
    context.descriptor.bufspace = SMALL_BUFSIZE - 1;

    for (int pulse = 0; pulse < HINT_DELAY_PULSES; ++pulse) {
        MSDPNoteInGamePulse(&context.descriptor);
    }

    EXPECT_STREQ(context.descriptor.output, "");
}

TEST_F(MsdpRoomUpdateTest, SendsQuotesAndBackslashesInTheRoomNameAsTheyAre)
{
    // ScopedExitTestRooms restores the hall's own name when the test ends.
    char quoted_name[] = "The \"Pony\" \\ Inn";
    world[ScopedExitTestRooms::HALL].name = quoted_name;

    msdp_room_update(&m_context.character);

    EXPECT_EQ(m_context.read_output(),
        expected_msdp_array_pair("ROOM_EXITS", { "n", "e", "u", "d" })
            + expected_room_frames(mortal_hall_exits_table(), quoted_name));
}

TEST_F(MsdpRoomUpdateTest, SendsNothingForAnNpc)
{
    SET_BIT(m_context.character.specials2.act, MOB_ISNPC);
    m_context.character.player.short_descr = strdup("mapping npc");

    msdp_room_update(&m_context.character);

    EXPECT_EQ(m_context.read_output(), "");
}

TEST_F(MsdpRoomUpdateTest, SendsNothingWithoutAConnection)
{
    m_context.character.desc = nullptr;

    msdp_room_update(&m_context.character);

    EXPECT_EQ(m_context.read_output(), "");
}

TEST_F(MsdpRoomUpdateTest, SendsNothingWhenTheConnectionHasNoProtocolState)
{
    descriptor_data no_protocol {};
    no_protocol.descriptor = m_context.descriptor.descriptor;
    no_protocol.character = &m_context.character;
    m_context.character.desc = &no_protocol;

    msdp_room_update(&m_context.character);

    m_context.character.desc = &m_context.descriptor;
    EXPECT_EQ(m_context.read_output(), "");
}

TEST_F(MsdpRoomUpdateTest, SendsNothingForARoomOutsideTheWorld)
{
    for (int out_of_range_room : { -1, top_of_world + 1 }) {
        m_context.character.in_room = out_of_range_room;

        msdp_room_update(&m_context.character);

        EXPECT_EQ(m_context.read_output(), "") << "in_room " << out_of_range_room;
    }
    m_context.character.in_room = ScopedExitTestRooms::HALL;
}

TEST(MSDPProtocol, MsdpUpdateSendsWorldTimeInTheFirstUpdateAfterEnteringTheGame)
{
    ScopedDescriptorList descriptor_list_scope;
    ScopedMSDPTestRoom room_scope;
    ScopedGameClock clock_scope;
    ProtocolDescriptor context;

    time_info.hours = 23;
    game_time_text::refresh();
    initialize_msdp_player(&context.character, "Aragorn");
    enable_msdp_reports(context.descriptor.pProtocol, { eMSDP_WORLD_TIME });
    context.descriptor.connected = CON_PLYNG;
    descriptor_list = &context.descriptor;

    msdp_update();

    EXPECT_EQ(context.read_output(), expected_msdp_pair("WORLD_TIME", "It is about 11:00 PM"));
}

TEST(MSDPProtocol, MsdpUpdateSendsWorldTimeAgainOnlyWhenTheHourChanges)
{
    ScopedDescriptorList descriptor_list_scope;
    ScopedMSDPTestRoom room_scope;
    ScopedGameClock clock_scope;
    ProtocolDescriptor context;

    /* Moon 0 rises at hour 1 and sets at 13, so the 22:00 to 23:00 step sends no moon text. */
    time_info.hours = 22;
    time_info.moon = 0;
    game_time_text::refresh();
    initialize_msdp_player(&context.character, "Aragorn");
    enable_msdp_reports(context.descriptor.pProtocol, { eMSDP_WORLD_TIME });
    context.descriptor.connected = CON_PLYNG;
    descriptor_list = &context.descriptor;

    msdp_update();
    EXPECT_EQ(context.read_output(), expected_msdp_pair("WORLD_TIME", "It is about 10:00 PM"));

    msdp_update();
    EXPECT_EQ(context.read_output(), "") << "An unchanged hour must not be sent again.";

    another_hour(0);
    msdp_update();
    EXPECT_EQ(context.read_output(), expected_msdp_pair("WORLD_TIME", "It is about 11:00 PM"));
}

TEST(MSDPProtocol, AnotherHourSendsNothingToADescriptorAtTheCharacterMenu)
{
    ScopedDescriptorList descriptor_list_scope;
    ScopedMSDPTestRoom room_scope;
    ScopedGameClock clock_scope;
    ProtocolDescriptor context;

    time_info.hours = 22;
    time_info.moon = 0;
    game_time_text::refresh();
    initialize_msdp_player(&context.character, "Aragorn");
    enable_msdp_reports(context.descriptor.pProtocol, { eMSDP_WORLD_TIME });
    context.descriptor.connected = CON_SLCT;
    descriptor_list = &context.descriptor;

    another_hour(0);

    EXPECT_EQ(context.read_output(), "");
}

TEST(MSDPProtocol, MsdpUpdateEmitsNpcOpponentDetails)
{
    ScopedDescriptorList descriptor_list_scope;
    ScopedMSDPTestRoom room_scope;
    ProtocolDescriptor context;
    char_data opponent {};
    MsdpCharacterRelease opponent_release(&opponent);

    initialize_msdp_player(&context.character, "Aragorn");
    clear_char(&opponent, MOB_ISNPC);
    SET_BIT(opponent.specials2.act, MOB_ISNPC);
    opponent.player.short_descr = strdup("a snarling orc");
    opponent.player.level = 12;
    const WorldClock::time_point now = WorldClock::now();
    utils::set_mob_age_in_ticks(opponent, 0, now);
    opponent.abilities.hit = 200;
    opponent.tmpabilities.hit = 50;
    context.character.specials.fighting = &opponent;
    enable_msdp_reports(context.descriptor.pProtocol,
        { eMSDP_OPPONENT_HEALTH, eMSDP_OPPONENT_NAME, eMSDP_OPPONENT_LEVEL, eMSDP_OPPONENT_AGE });
    descriptor_list = &context.descriptor;

    msdp_update();

    protocol_t* protocol = context.descriptor.pProtocol;
    EXPECT_EQ(protocol->variables.number(eMSDP_OPPONENT_HEALTH), 25);
    EXPECT_EQ(protocol->variables.text(eMSDP_OPPONENT_NAME), "a snarling orc");
    EXPECT_EQ(protocol->variables.text(eMSDP_OPPONENT_LEVEL), "12");
    EXPECT_EQ(protocol->variables.text(eMSDP_OPPONENT_AGE),
        "A snarling orc has just arrived to this place.");
    EXPECT_EQ(context.read_output(),
        expected_msdp_pair("OPPONENT_HEALTH", "25") + expected_msdp_pair("OPPONENT_LEVEL", "12")
            + expected_msdp_pair("OPPONENT_NAME", "a snarling orc")
            + expected_msdp_pair("OPPONENT_AGE", "A snarling orc has just arrived to this place."));
}

TEST(MSDPProtocol, MsdpUpdateUsesDiagnoseAgeBandsForNpcOpponent)
{
    ScopedDescriptorList descriptor_list_scope;
    ScopedMSDPTestRoom room_scope;
    ProtocolDescriptor context;
    char_data opponent {};
    MsdpCharacterRelease opponent_release(&opponent);

    initialize_msdp_player(&context.character, "Aragorn");
    clear_char(&opponent, MOB_ISNPC);
    SET_BIT(opponent.specials2.act, MOB_ISNPC);
    opponent.player.short_descr = strdup("a snarling orc");
    opponent.abilities.hit = 200;
    opponent.tmpabilities.hit = 50;
    context.character.specials.fighting = &opponent;
    enable_msdp_reports(context.descriptor.pProtocol, { eMSDP_OPPONENT_AGE });
    descriptor_list = &context.descriptor;

    const struct {
        int ticks;
        const char* expected;
    } cases[] = {
        { average_mob_life / 4, "A snarling orc has arrived but recently." },
        { average_mob_life * 3 / 4, "A snarling orc has been here for a little while." },
        { average_mob_life, "A snarling orc has been here for quite a while." },
        { average_mob_life * 3 / 2, "A snarling orc has been here for a long time already." },
        { average_mob_life * 2, "A snarling orc has been here for a very long time." },
    };
    for (const auto& c : cases) {
        const WorldClock::time_point now = WorldClock::now();
        utils::set_mob_age_in_ticks(opponent, c.ticks, now);
        msdp_update();
        EXPECT_EQ(
            context.descriptor.pProtocol->variables.text(eMSDP_OPPONENT_AGE), c.expected);
        EXPECT_EQ(context.read_output(), expected_msdp_pair("OPPONENT_AGE", c.expected));
    }
}

TEST(MSDPProtocol, MsdpUpdateHidesAgeOfOrcFriendPetOpponent)
{
    ScopedDescriptorList descriptor_list_scope;
    ScopedMSDPTestRoom room_scope;
    ProtocolDescriptor context;
    char_data opponent {};
    MsdpCharacterRelease opponent_release(&opponent);

    initialize_msdp_player(&context.character, "Aragorn");
    clear_char(&opponent, MOB_ISNPC);
    SET_BIT(opponent.specials2.act, MOB_ISNPC | MOB_ORC_FRIEND | MOB_PET);
    opponent.player.short_descr = strdup("a tame warg");
    opponent.abilities.hit = 200;
    opponent.tmpabilities.hit = 50;
    context.character.specials.fighting = &opponent;
    enable_msdp_reports(context.descriptor.pProtocol, { eMSDP_OPPONENT_AGE });
    MSDPSetString(&context.descriptor, eMSDP_OPPONENT_AGE, "stale");
    descriptor_list = &context.descriptor;

    msdp_update();

    EXPECT_EQ(context.descriptor.pProtocol->variables.text(eMSDP_OPPONENT_AGE), "");
    EXPECT_EQ(context.read_output(), expected_msdp_pair("OPPONENT_AGE", ""));
}

TEST(MSDPProtocol, MsdpUpdateHandlesOpponentWithInvalidMaxHealth)
{
    ScopedDescriptorList descriptor_list_scope;
    ScopedMSDPTestRoom room_scope;
    ProtocolDescriptor context;
    char_data opponent {};
    MsdpCharacterRelease opponent_release(&opponent);

    initialize_msdp_player(&context.character, "Aragorn");
    clear_char(&opponent, MOB_ISNPC);
    SET_BIT(opponent.specials2.act, MOB_ISNPC);
    opponent.player.short_descr = strdup("a wounded orc");
    opponent.player.level = 12;
    opponent.abilities.hit = 0;
    opponent.tmpabilities.hit = 50;
    context.character.specials.fighting = &opponent;
    enable_msdp_reports(context.descriptor.pProtocol, { eMSDP_OPPONENT_HEALTH });
    MSDPSetNumber(&context.descriptor, eMSDP_OPPONENT_HEALTH, 88);
    descriptor_list = &context.descriptor;

    msdp_update();

    EXPECT_EQ(context.descriptor.pProtocol->variables.number(eMSDP_OPPONENT_HEALTH), 0);
    EXPECT_EQ(context.read_output(), expected_msdp_pair("OPPONENT_HEALTH", "0"));
}

TEST(MSDPProtocol, MsdpUpdateMasksPlayerOpponentDetails)
{
    ScopedDescriptorList descriptor_list_scope;
    ScopedMSDPTestRoom room_scope;
    ProtocolDescriptor context;
    char_data opponent {};
    MsdpCharacterRelease opponent_release(&opponent);

    initialize_msdp_player(&context.character, "Aragorn");
    initialize_msdp_player(&opponent, "Boromir");
    opponent.player.level = 18;
    opponent.player.race = RACE_HUMAN;
    opponent.abilities.hit = 120;
    opponent.tmpabilities.hit = 30;
    context.character.specials.fighting = &opponent;
    enable_msdp_reports(context.descriptor.pProtocol,
        { eMSDP_OPPONENT_HEALTH, eMSDP_OPPONENT_NAME, eMSDP_OPPONENT_LEVEL, eMSDP_OPPONENT_AGE });
    MSDPSetString(&context.descriptor, eMSDP_OPPONENT_AGE, "stale");
    descriptor_list = &context.descriptor;

    msdp_update();

    protocol_t* protocol = context.descriptor.pProtocol;
    EXPECT_EQ(protocol->variables.number(eMSDP_OPPONENT_HEALTH), 25);
    EXPECT_EQ(protocol->variables.text(eMSDP_OPPONENT_NAME),
        pc_star_types[RACE_HUMAN]);
    EXPECT_EQ(protocol->variables.text(eMSDP_OPPONENT_LEVEL), "???");
    EXPECT_EQ(protocol->variables.text(eMSDP_OPPONENT_AGE), "");
    EXPECT_EQ(context.read_output(),
        expected_msdp_pair("OPPONENT_HEALTH", "25") + expected_msdp_pair("OPPONENT_LEVEL", "???")
            + expected_msdp_pair("OPPONENT_NAME", pc_star_types[RACE_HUMAN])
            + expected_msdp_pair("OPPONENT_AGE", ""));
}

TEST(MSDPProtocol, MsdpUpdateSetsOpponentHealthMaxTo100WhileFightingNpc)
{
    ScopedDescriptorList descriptor_list_scope;
    ScopedMSDPTestRoom room_scope;
    ProtocolDescriptor context;
    char_data opponent {};
    MsdpCharacterRelease opponent_release(&opponent);

    initialize_msdp_player(&context.character, "Aragorn");
    clear_char(&opponent, MOB_ISNPC);
    SET_BIT(opponent.specials2.act, MOB_ISNPC);
    opponent.player.short_descr = strdup("a snarling orc");
    opponent.abilities.hit = 200;
    opponent.tmpabilities.hit = 50;
    context.character.specials.fighting = &opponent;
    enable_msdp_reports(context.descriptor.pProtocol,
        { eMSDP_OPPONENT_HEALTH, eMSDP_OPPONENT_HEALTH_MAX });
    descriptor_list = &context.descriptor;

    msdp_update();

    EXPECT_EQ(context.descriptor.pProtocol->variables.number(eMSDP_OPPONENT_HEALTH_MAX), 100);
    EXPECT_EQ(context.read_output(),
        expected_msdp_pair("OPPONENT_HEALTH", "25")
            + expected_msdp_pair("OPPONENT_HEALTH_MAX", "100"));
}

TEST(MSDPProtocol, MsdpUpdateSetsOpponentHealthMaxTo100WhileFightingPlayer)
{
    ScopedDescriptorList descriptor_list_scope;
    ScopedMSDPTestRoom room_scope;
    ProtocolDescriptor context;
    char_data opponent {};
    MsdpCharacterRelease opponent_release(&opponent);

    initialize_msdp_player(&context.character, "Aragorn");
    initialize_msdp_player(&opponent, "Boromir");
    opponent.player.race = RACE_HUMAN;
    opponent.abilities.hit = 120;
    opponent.tmpabilities.hit = 30;
    context.character.specials.fighting = &opponent;
    enable_msdp_reports(context.descriptor.pProtocol,
        { eMSDP_OPPONENT_HEALTH, eMSDP_OPPONENT_HEALTH_MAX });
    descriptor_list = &context.descriptor;

    msdp_update();

    EXPECT_EQ(context.descriptor.pProtocol->variables.number(eMSDP_OPPONENT_HEALTH_MAX), 100);
    EXPECT_EQ(context.read_output(),
        expected_msdp_pair("OPPONENT_HEALTH", "25")
            + expected_msdp_pair("OPPONENT_HEALTH_MAX", "100"));
}

TEST(MSDPProtocol, MsdpUpdateSetsOpponentHealthMaxTo0WhenNotFighting)
{
    ScopedDescriptorList descriptor_list_scope;
    ScopedMSDPTestRoom room_scope;
    ProtocolDescriptor context;

    initialize_msdp_player(&context.character, "Aragorn");
    enable_msdp_reports(context.descriptor.pProtocol,
        { eMSDP_OPPONENT_HEALTH, eMSDP_OPPONENT_HEALTH_MAX });
    MSDPSetNumber(&context.descriptor, eMSDP_OPPONENT_HEALTH, 40);
    MSDPSetNumber(&context.descriptor, eMSDP_OPPONENT_HEALTH_MAX, 100);
    descriptor_list = &context.descriptor;

    msdp_update();

    EXPECT_EQ(context.descriptor.pProtocol->variables.number(eMSDP_OPPONENT_HEALTH_MAX), 0);
    EXPECT_EQ(context.read_output(),
        expected_msdp_pair("OPPONENT_HEALTH", "0")
            + expected_msdp_pair("OPPONENT_HEALTH_MAX", "0"));
}

// --- Regression tests for the "dirty flag dropped while MSDP is off" bug -------------------------
// A character in the 'off' MSDP mode is sent nothing until it chooses another mode. Values dirtied
// while it was off (notably login-time constants like CHARACTER_NAME) must NOT be marked clean
// without actually being sent, or they are lost for the session.

TEST(MSDPProtocol, MsdpUpdateKeepsVariableDirtyWhenMsdpIsOff)
{
    ScopedDescriptorList descriptor_list_scope;
    ProtocolDescriptor context;

    initialize_msdp_player(&context.character, "Aragorn");
    REMOVE_BIT(context.character.specials2.pref, PRF_MSDP);
    enable_msdp_reports(context.descriptor.pProtocol, { eMSDP_CHARACTER_NAME });
    MSDPSetString(&context.descriptor, eMSDP_CHARACTER_NAME, "Aragorn");
    ASSERT_TRUE(context.descriptor.pProtocol->variables.is_dirty(eMSDP_CHARACTER_NAME));

    MSDPUpdate(&context.descriptor);

    EXPECT_EQ(context.read_output(), "");
    EXPECT_TRUE(context.descriptor.pProtocol->variables.is_dirty(eMSDP_CHARACTER_NAME));
}

TEST(MSDPProtocol, MsdpUpdateFlushesValueDirtiedWhileMsdpWasOff)
{
    ScopedDescriptorList descriptor_list_scope;
    ProtocolDescriptor context;

    initialize_msdp_player(&context.character, "Aragorn");
    REMOVE_BIT(context.character.specials2.pref, PRF_MSDP);
    enable_msdp_reports(context.descriptor.pProtocol, { eMSDP_CHARACTER_NAME });
    MSDPSetString(&context.descriptor, eMSDP_CHARACTER_NAME, "Aragorn");
    MSDPUpdate(&context.descriptor);
    context.read_output();

    SET_BIT(context.character.specials2.pref, PRF_MSDP);
    MSDPUpdate(&context.descriptor);

    EXPECT_EQ(context.read_output(), expected_msdp_pair("CHARACTER_NAME", "Aragorn"));
}

TEST(MSDPProtocol, MsdpFlushKeepsVariableDirtyWhenMsdpIsOff)
{
    ScopedDescriptorList descriptor_list_scope;
    ProtocolDescriptor context;

    initialize_msdp_player(&context.character, "Aragorn");
    REMOVE_BIT(context.character.specials2.pref, PRF_MSDP);
    enable_msdp_reports(context.descriptor.pProtocol, { eMSDP_CHARACTER_NAME });
    MSDPSetString(&context.descriptor, eMSDP_CHARACTER_NAME, "Aragorn");

    MSDPFlush(&context.descriptor, eMSDP_CHARACTER_NAME);

    EXPECT_EQ(context.read_output(), "");
    EXPECT_TRUE(context.descriptor.pProtocol->variables.is_dirty(eMSDP_CHARACTER_NAME));
}

// The telnet IS code that starts a client's TTYPE reply.
constexpr char TTYPE_IS = 0;

// An option number no telnet handler in the protocol knows.
constexpr unsigned char UNKNOWN_TELNET_OPTION = 99;

// Frames payload as a telnet subnegotiation of option.
std::string telnet_subnegotiation(unsigned char option, std::string_view payload)
{
    std::string packet;
    packet.push_back(static_cast<char>(IAC));
    packet.push_back(static_cast<char>(SB));
    packet.push_back(static_cast<char>(option));
    packet += payload;
    packet.push_back(static_cast<char>(IAC));
    packet.push_back(static_cast<char>(SE));
    return packet;
}

// The client's TTYPE reply naming terminal_type.
std::string ttype_reply(std::string_view terminal_type)
{
    std::string payload(1, TTYPE_IS);
    payload += terminal_type;
    return telnet_subnegotiation(TELOPT_TTYPE, payload);
}

// The client's NAWS report, each byte as it travels; a 255 byte must already be doubled.
std::string naws_report(std::string_view size_bytes)
{
    return telnet_subnegotiation(TELOPT_NAWS, size_bytes);
}

// Feeds input to the protocol as one read and returns the bytes the server wrote back. The input
// is all negotiation, so no player text may come out of it. input stays a std::string for
// feed_protocol_input.
std::string reply_to(ProtocolDescriptor& context, const std::string& input)
{
    char output[MAX_INPUT_LENGTH] = { '\0' };
    feed_protocol_input(&context.descriptor, input, output);
    EXPECT_STREQ(output, "") << "negotiation input reached the player's text";
    return context.read_output();
}

// The offers protocol.cpp's negotiate makes for every protocol after TTYPE, in the order it makes
// them.
std::string expected_protocol_offers()
{
    return telnet_sequence(DO, TELOPT_NAWS) + telnet_sequence(DO, TELOPT_CHARSET)
        + telnet_sequence(WILL, TELOPT_MSDP) + telnet_sequence(WILL, TELOPT_MSSP)
        + telnet_sequence(DO, TELOPT_ATCP) + telnet_sequence(WILL, TELOPT_MSP)
        + telnet_sequence(DO, TELOPT_MXP) + telnet_sequence(WILL, TELOPT_EOR);
}

// The CHARSET REQUEST the server sends once a client agrees to CHARSET.
std::string expected_charset_request()
{
    std::string payload(1, static_cast<char>(SEND));
    payload += " ISO-8859-1";
    return telnet_subnegotiation(TELOPT_CHARSET, payload);
}

// The bytes MXPSendTag sends for tag.
std::string expected_mxp_tag(std::string_view tag)
{
    std::string sent = "\033[1z";
    sent += tag;
    sent += "\033[7z\r\n";
    return sent;
}

// The empty MXP subnegotiation and the secure-line escape that switch MXP on, then the request for
// the client's MXP version.
std::string expected_mxp_start()
{
    return telnet_subnegotiation(TELOPT_MXP, "") + "\033[7z" + expected_mxp_tag("<VERSION>");
}

// The announcement the server writes when it learns the client's MXP version.
std::string expected_mxp_announcement(std::string_view version)
{
    std::string announcement = "\n[INFO] MXP version ";
    announcement += version;
    announcement += " detected and enabled.\r\n";
    return announcement;
}

// The MXP <VERSION> reply a client sends, holding attributes.
std::string mxp_version_reply(std::string_view attributes)
{
    std::string reply = "\033[1z<VERSION ";
    reply += attributes;
    reply += ">";
    return reply;
}

// One MSSP variable and its value.
struct MsspVariable {
    // The MSSP variable name.
    std::string name;
    // The value sent for it.
    std::string value;
};

// The MSSP table the server sends. Nothing in the server sets the player count or the boot time,
// so both are always 0.
std::string expected_mssp_packet()
{
    const std::vector<MsspVariable> variables
        = { { "NAME", MUD_NAME }, { "PLAYERS", "0" }, { "UPTIME", "0" }, { "CRAWL DELAY", "-1" } };
    std::string payload;
    for (const MsspVariable& variable : variables) {
        payload.push_back(static_cast<char>(MSSP_VAR));
        payload += variable.name;
        payload.push_back(static_cast<char>(MSSP_VAL));
        payload += variable.value;
    }
    return telnet_subnegotiation(TELOPT_MSSP, payload);
}

TEST(ProtocolInput, IgnoresAMissingDescriptorProtocolDataOutputOrLength)
{
    char output[MAX_INPUT_LENGTH] = "kept";
    const char text[] = "look";
    descriptor_data descriptor_without_protocol {};
    descriptor_data descriptor = make_protocol_input_descriptor();
    char lone_iac[] = { static_cast<char>(IAC) };
    ProtocolInput(&descriptor, lone_iac, 1, output);
    ASSERT_EQ(descriptor.pProtocol->pending_input_length, 1);

    ProtocolInput(nullptr, text, 4, output);
    ProtocolInput(&descriptor_without_protocol, text, 4, output);
    ProtocolInput(&descriptor, nullptr, 4, output);
    ProtocolInput(&descriptor, text, 4, nullptr);
    ProtocolInput(&descriptor, text, 0, output);
    ProtocolInput(&descriptor, text, -1, output);

    EXPECT_STREQ(output, "kept");
    EXPECT_EQ(descriptor.pProtocol->pending_input_length, 1) << "an ignored call keeps the pending IAC";

    ProtocolDestroy(descriptor.pProtocol);
}

TEST(ProtocolInput, AppendsPlayerTextToWhatTheOutputAlreadyHolds)
{
    descriptor_data descriptor = make_protocol_input_descriptor();
    char output[MAX_INPUT_LENGTH] = "say ";

    feed_protocol_input(&descriptor, "hello", output);

    EXPECT_STREQ(output, "say hello");

    ProtocolDestroy(descriptor.pProtocol);
}

TEST(ProtocolInput, TurnsADoubledIacIntoOneByteOfPlayerText)
{
    descriptor_data descriptor = make_protocol_input_descriptor();
    char output[MAX_INPUT_LENGTH] = { '\0' };
    const std::string input
        = std::string("a") + static_cast<char>(IAC) + static_cast<char>(IAC) + "b";

    feed_protocol_input(&descriptor, input, output);

    EXPECT_EQ(std::string(output), std::string("a") + static_cast<char>(IAC) + "b");

    ProtocolDestroy(descriptor.pProtocol);
}

TEST(ProtocolInput, SkipsTelnetCommandsThatAreNotNegotiation)
{
    descriptor_data descriptor = make_protocol_input_descriptor();
    char output[MAX_INPUT_LENGTH] = { '\0' };
    const std::string input = std::string("a") + static_cast<char>(IAC) + static_cast<char>(NOP)
        + "b" + static_cast<char>(IAC) + static_cast<char>(GA) + "c" + static_cast<char>(IAC)
        + static_cast<char>(SE) + "d";

    feed_protocol_input(&descriptor, input, output);

    EXPECT_STREQ(output, "abcd");
    EXPECT_EQ(descriptor.pProtocol->read_mode, input_mode::text);
    EXPECT_EQ(descriptor.pProtocol->pending_input_length, 0);

    ProtocolDestroy(descriptor.pProtocol);
}

TEST(ProtocolInput, PassesAReadThatExactlyFillsTheCommandBuffer)
{
    descriptor_data descriptor = make_protocol_input_descriptor();
    std::vector<char> output(MAX_PROTOCOL_BUFFER + 1, '\0');
    const std::string full_read(MAX_PROTOCOL_BUFFER, 'a');

    feed_protocol_input(&descriptor, full_read, output.data());

    EXPECT_EQ(std::string(output.data()), full_read);

    ProtocolDestroy(descriptor.pProtocol);
}

TEST(ProtocolInput, DropsAndLogsAWholeReadLongerThanTheCommandBuffer)
{
    ScopedDescriptorList descriptor_list_scope;
    descriptor_data descriptor = make_protocol_input_descriptor();
    std::vector<char> output(MAX_PROTOCOL_BUFFER + 2, '\0');
    const std::string long_read(MAX_PROTOCOL_BUFFER + 1, 'a');

    testing::internal::CaptureStderr();
    feed_protocol_input(&descriptor, long_read, output.data());
    const std::string logged = testing::internal::GetCapturedStderr();

    EXPECT_STREQ(output.data(), "") << "none of the read reaches the player, not even its start";
    EXPECT_NE(logged.find(input_overflow_log_start("a read")),
        std::string::npos)
        << logged;
    EXPECT_EQ(descriptor.pProtocol->read_mode, input_mode::text);

    ProtocolDestroy(descriptor.pProtocol);
}

TEST(ProtocolInput, KeepsAnEscapeMidInputButDropsOneNearTheEndWithoutABracket)
{
    descriptor_data descriptor = make_protocol_input_descriptor();
    descriptor.pProtocol->mxp_enabled = true;
    char output[MAX_INPUT_LENGTH] = { '\0' };

    feed_protocol_input(&descriptor, "\033[0mlook", output);
    EXPECT_STREQ(output, "\033[0mlook");

    output[0] = '\0';
    feed_protocol_input(&descriptor, "\033Olook", output);
    EXPECT_STREQ(output, "\033Olook");

    output[0] = '\0';
    feed_protocol_input(&descriptor, "look\033x", output);
    EXPECT_STREQ(output, "lookx");

    output[0] = '\0';
    feed_protocol_input(&descriptor, "\033ab", output);
    EXPECT_STREQ(output, "ab");
    EXPECT_EQ(descriptor.pProtocol->pending_input_length, 0);

    ProtocolDestroy(descriptor.pProtocol);
}

TEST(ProtocolInput, BuffersAnEscapeAndBracketEvenWhenNoDigitFollows)
{
    descriptor_data descriptor = make_protocol_input_descriptor();
    descriptor.pProtocol->mxp_enabled = true;
    char output[MAX_INPUT_LENGTH] = { '\0' };

    feed_protocol_input(&descriptor, "\033[a", output);

    EXPECT_STREQ(output, "");
    EXPECT_EQ(descriptor.pProtocol->pending_input_length, 3);

    feed_protocol_input(&descriptor, "bc", output);

    EXPECT_STREQ(output, "\033[abc");
    EXPECT_EQ(descriptor.pProtocol->pending_input_length, 0);

    ProtocolDestroy(descriptor.pProtocol);
}

TEST(ProtocolInput, ReadsAFullSizeReadWholeAfterHeldBytes)
{
    descriptor_data descriptor = make_protocol_input_descriptor();
    std::vector<char> output(MAX_PROTOCOL_BUFFER + 1, '\0');
    const char lone_iac[] = { static_cast<char>(IAC) };
    ProtocolInput(&descriptor, lone_iac, 1, output.data());
    ASSERT_EQ(descriptor.pProtocol->pending_input_length, 1);
    const std::string player_text(MAX_PROTOCOL_BUFFER - 1, 'a');
    const std::string full_read = std::string(1, static_cast<char>(NOP)) + player_text;
    ASSERT_EQ(full_read.size(), static_cast<std::size_t>(MAX_PROTOCOL_BUFFER));

    feed_protocol_input(&descriptor, full_read, output.data());

    EXPECT_EQ(std::string(output.data()), player_text);
    EXPECT_EQ(descriptor.pProtocol->pending_input_length, 0);

    ProtocolDestroy(descriptor.pProtocol);
}

TEST(ProtocolInput, DropsAndLogsAFullSizeReadWhoseHeldBytesOverflowTheCommandBuffer)
{
    ScopedDescriptorList descriptor_list_scope;
    descriptor_data descriptor = make_protocol_input_descriptor();
    descriptor.pProtocol->mxp_enabled = true;
    std::vector<char> output(MAX_PROTOCOL_BUFFER + 1, '\0');
    feed_protocol_input(&descriptor, "\033[a", output.data());
    ASSERT_EQ(descriptor.pProtocol->pending_input_length, 3);
    const std::string full_read(MAX_PROTOCOL_BUFFER, 'b');

    testing::internal::CaptureStderr();
    feed_protocol_input(&descriptor, full_read, output.data());
    const std::string logged = testing::internal::GetCapturedStderr();

    EXPECT_STREQ(output.data(), "") << "the held bytes and the read are both dropped";
    EXPECT_NE(logged.find(input_overflow_log_start("the text of a read")),
        std::string::npos)
        << logged;
    EXPECT_EQ(descriptor.pProtocol->pending_input_length, 0);

    feed_protocol_input(&descriptor, "look", output.data());

    EXPECT_STREQ(output.data(), "look");

    ProtocolDestroy(descriptor.pProtocol);
}

TEST(ProtocolInput, DropsAndLogsAReadOverTheLimitEvenWhenItsTextWouldFit)
{
    ScopedDescriptorList descriptor_list_scope;
    descriptor_data descriptor = make_protocol_input_descriptor();
    char output[MAX_INPUT_LENGTH] = { '\0' };
    std::string long_read;
    while (long_read.size() < static_cast<std::size_t>(MAX_PROTOCOL_BUFFER)) {
        long_read.push_back(static_cast<char>(IAC));
        long_read.push_back(static_cast<char>(NOP));
    }
    long_read += "look";

    testing::internal::CaptureStderr();
    feed_protocol_input(&descriptor, long_read, output);
    const std::string logged = testing::internal::GetCapturedStderr();

    EXPECT_STREQ(output, "");
    EXPECT_NE(logged.find(input_overflow_log_start("a read")),
        std::string::npos)
        << logged;

    ProtocolDestroy(descriptor.pProtocol);
}

TEST(ProtocolInput, KeepsAnEscapeBracketAndHighByteAsPlayerText)
{
    descriptor_data descriptor = make_protocol_input_descriptor();
    char output[MAX_INPUT_LENGTH] = { '\0' };
    const std::string input = "\033[\xC3zlook";

    feed_protocol_input(&descriptor, input, output);

    EXPECT_EQ(std::string(output), input);
    EXPECT_EQ(descriptor.pProtocol->pending_input_length, 0);

    ProtocolDestroy(descriptor.pProtocol);
}

TEST(ProtocolInput, KeepsALoneIacInsideASubnegotiationAsData)
{
    ProtocolDescriptor context;
    context.descriptor.pProtocol->naws_enabled = true;
    const std::string size_bytes = std::string(1, static_cast<char>(IAC)) + "P" + '\0' + '\030';

    EXPECT_EQ(reply_to(context, naws_report(size_bytes)), "");

    EXPECT_EQ(context.descriptor.pProtocol->screen_width, 0xff * 256 + 'P');
    EXPECT_EQ(context.descriptor.pProtocol->screen_height, 24);
}

TEST(ProtocolInput, IgnoresASubnegotiationWithNoDataAfterItsOption)
{
    ProtocolDescriptor context;
    context.descriptor.pProtocol->naws_enabled = true;
    context.descriptor.pProtocol->screen_width = 7;
    context.descriptor.pProtocol->screen_height = 9;

    EXPECT_EQ(reply_to(context, telnet_subnegotiation(TELOPT_NAWS, "")), "");
    const std::string empty_subnegotiation = { static_cast<char>(IAC), static_cast<char>(SB),
        static_cast<char>(IAC), static_cast<char>(SE) };
    EXPECT_EQ(reply_to(context, empty_subnegotiation), "");

    EXPECT_EQ(context.descriptor.pProtocol->screen_width, 7);
    EXPECT_EQ(context.descriptor.pProtocol->screen_height, 9);
    EXPECT_EQ(context.descriptor.pProtocol->read_mode, input_mode::text);
}

// How many times wanted appears in text.
std::size_t count_occurrences(std::string_view text, std::string_view wanted)
{
    std::size_t count = 0;
    std::size_t found = text.find(wanted);
    while (found != std::string_view::npos) {
        ++count;
        found = text.find(wanted, found + wanted.size());
    }
    return count;
}

// Feeds descriptor, over two reads, an MSDP subnegotiation with no IAC SE whose last byte is one
// more than the subnegotiation buffer holds.
void feed_oversized_subnegotiation(descriptor_data* descriptor, char* output)
{
    std::string first_read;
    first_read.push_back(static_cast<char>(IAC));
    first_read.push_back(static_cast<char>(SB));
    first_read.push_back(static_cast<char>(TELOPT_MSDP));
    first_read.append(MAX_PROTOCOL_BUFFER / 2, 'X');
    const std::string second_read(MAX_PROTOCOL_BUFFER / 2, 'X');

    feed_protocol_input(descriptor, first_read, output);
    feed_protocol_input(descriptor, second_read, output);
}

// Fix pin: #630 made every command in a read whose lines end in CR NUL reach the game; before
// it, the first NUL cut off the rest of the read.
TEST(ProtocolInput, CarriageReturnNulLineEndsDeliverEveryCommandInTheRead)
{
    descriptor_data descriptor = make_protocol_input_descriptor();
    char output[MAX_INPUT_LENGTH] = { '\0' };
    const std::string input("n\r\0s\r\0", 6);

    feed_protocol_input(&descriptor, input, output);

    EXPECT_EQ(std::string(output), "n\rs\r");

    ProtocolDestroy(descriptor.pProtocol);
}

// Fix pin: #630 made a NUL in typed text dropped and the text after it kept; before it, the NUL
// cut off the text after it.
TEST(ProtocolInput, ALoneNulIsDroppedFromTheText)
{
    descriptor_data descriptor = make_protocol_input_descriptor();
    char output[MAX_INPUT_LENGTH] = { '\0' };
    const std::string input("lo\0ok", 5);

    feed_protocol_input(&descriptor, input, output);

    EXPECT_EQ(std::string(output), "look");

    ProtocolDestroy(descriptor.pProtocol);
}

// Fix pin: #630 made only the first oversized subnegotiation on a connection logged; before it,
// every one was logged.
TEST(ProtocolInput, OnlyTheFirstOversizedSubnegotiationIsLogged)
{
    ScopedDescriptorList descriptor_list_scope;
    descriptor_data descriptor = make_protocol_input_descriptor();
    char output[MAX_INPUT_LENGTH] = { '\0' };
    std::string terminator;
    terminator.push_back(static_cast<char>(IAC));
    terminator.push_back(static_cast<char>(SE));

    testing::internal::CaptureStderr();
    feed_oversized_subnegotiation(&descriptor, output);
    feed_protocol_input(&descriptor, terminator, output);
    feed_oversized_subnegotiation(&descriptor, output);
    const std::string logged = testing::internal::GetCapturedStderr();

    EXPECT_EQ(count_occurrences(logged, INPUT_OVERFLOW_LOG_WORDS), 1U) << logged;

    ProtocolDestroy(descriptor.pProtocol);
}

// Fix pin: #630 made the rest of an abandoned subnegotiation, up to its IAC SE, discarded and the
// text after it reach the player; before it, the rest reached the player's text.
TEST(ProtocolInput, TheRestOfAnAbandonedSubnegotiationIsDiscardedUpToItsEnd)
{
    ScopedDescriptorList descriptor_list_scope;
    descriptor_data descriptor = make_protocol_input_descriptor();
    char output[MAX_INPUT_LENGTH] = { '\0' };
    testing::internal::CaptureStderr();
    feed_oversized_subnegotiation(&descriptor, output);
    testing::internal::GetCapturedStderr();
    std::string rest = "YYY";
    rest.push_back(static_cast<char>(IAC));
    rest.push_back(static_cast<char>(SE));
    rest += "look";

    output[0] = '\0';
    feed_protocol_input(&descriptor, rest, output);

    EXPECT_STREQ(output, "look");
    EXPECT_EQ(descriptor.pProtocol->read_mode, input_mode::text);

    ProtocolDestroy(descriptor.pProtocol);
}

TEST(ProtocolInput, DiscardingAnAbandonedSubnegotiationReadsIacIacAsDataAndHoldsATrailingIac)
{
    ScopedDescriptorList descriptor_list_scope;
    descriptor_data descriptor = make_protocol_input_descriptor();
    char output[MAX_INPUT_LENGTH] = { '\0' };
    testing::internal::CaptureStderr();
    feed_oversized_subnegotiation(&descriptor, output);
    testing::internal::GetCapturedStderr();
    std::string doubled_iac_then_se;
    doubled_iac_then_se.push_back(static_cast<char>(IAC));
    doubled_iac_then_se.push_back(static_cast<char>(IAC));
    doubled_iac_then_se.push_back(static_cast<char>(SE));
    doubled_iac_then_se += "a";
    doubled_iac_then_se.push_back(static_cast<char>(IAC));

    feed_protocol_input(&descriptor, doubled_iac_then_se, output);

    EXPECT_STREQ(output, "");
    EXPECT_EQ(descriptor.pProtocol->read_mode, input_mode::discarding);
    EXPECT_EQ(descriptor.pProtocol->pending_input_length, 1);

    std::string se_then_text(1, static_cast<char>(SE));
    se_then_text += "look";
    feed_protocol_input(&descriptor, se_then_text, output);

    EXPECT_STREQ(output, "look");
    EXPECT_EQ(descriptor.pProtocol->read_mode, input_mode::text);

    ProtocolDestroy(descriptor.pProtocol);
}

// Fix pin: #630 made the overflow log line name its cause and the connection; before it, the
// line named neither.
TEST(ProtocolInput, TheOverflowLogNamesTheCauseAndTheConnection)
{
    ScopedDescriptorList descriptor_list_scope;
    descriptor_data descriptor = make_protocol_input_descriptor();
    std::strcpy(descriptor.host, "players.example.org");
    char output[MAX_INPUT_LENGTH] = { '\0' };

    testing::internal::CaptureStderr();
    feed_oversized_subnegotiation(&descriptor, output);
    const std::string logged = testing::internal::GetCapturedStderr();

    EXPECT_NE(logged.find("ProtocolInput: a subnegotiation from descriptor 0 (players.example.org) "
                          "was too long for its buffer and dropped; later input too long on this "
                          "connection is not logged."),
        std::string::npos)
        << logged;

    ProtocolDestroy(descriptor.pProtocol);
}

TEST(ProtocolInput, AnIacBeforeAnotherCommandEndsTheDiscardAndTheCommandTakesEffect)
{
    ScopedDescriptorList descriptor_list_scope;
    descriptor_data descriptor = make_protocol_input_descriptor();
    char output[MAX_INPUT_LENGTH] = { '\0' };
    testing::internal::CaptureStderr();
    feed_oversized_subnegotiation(&descriptor, output);
    testing::internal::GetCapturedStderr();
    const std::string will_ttype = telnet_sequence(WILL, TELOPT_TTYPE);
    const std::string rest = "YYY" + will_ttype + "look";

    feed_protocol_input(&descriptor, rest, output);

    EXPECT_STREQ(output, "look");
    EXPECT_EQ(descriptor.pProtocol->read_mode, input_mode::text);
    EXPECT_TRUE(descriptor.pProtocol->ttype_enabled);

    ProtocolDestroy(descriptor.pProtocol);
}

TEST(ProtocolInput, AnIacSbInsideTheDiscardStartsANewSubnegotiation)
{
    ScopedDescriptorList descriptor_list_scope;
    descriptor_data descriptor = make_protocol_input_descriptor();
    descriptor.pProtocol->naws_enabled = true;
    char output[MAX_INPUT_LENGTH] = { '\0' };
    testing::internal::CaptureStderr();
    feed_oversized_subnegotiation(&descriptor, output);
    testing::internal::GetCapturedStderr();
    const std::string window_size("\0\x50\0\x18", 4);
    const std::string naws_report = telnet_subnegotiation(TELOPT_NAWS, window_size);
    const std::string rest = "YYY" + naws_report + "look";

    feed_protocol_input(&descriptor, rest, output);

    EXPECT_STREQ(output, "look");
    EXPECT_EQ(descriptor.pProtocol->read_mode, input_mode::text);
    EXPECT_EQ(descriptor.pProtocol->screen_width, 80);
    EXPECT_EQ(descriptor.pProtocol->screen_height, 24);

    ProtocolDestroy(descriptor.pProtocol);
}

TEST(ProtocolInput, TheDiscardEndsAfterMaxDiscardedInputLengthBytesAndTheTextAfterThemIsRead)
{
    ScopedDescriptorList descriptor_list_scope;
    descriptor_data descriptor = make_protocol_input_descriptor();
    char output[MAX_INPUT_LENGTH] = { '\0' };
    testing::internal::CaptureStderr();
    feed_oversized_subnegotiation(&descriptor, output);
    testing::internal::GetCapturedStderr();
    ASSERT_EQ(descriptor.pProtocol->discarded_input_length, 1)
        << "the byte past the full buffer is the first discarded";

    int bytes_left = MAX_DISCARDED_INPUT_LENGTH - 2;
    while (bytes_left > 0) {
        const int read_length = std::min(bytes_left, MAX_PROTOCOL_BUFFER);
        const std::string discarded_read(static_cast<std::size_t>(read_length), 'Y');
        feed_protocol_input(&descriptor, discarded_read, output);
        bytes_left -= read_length;
    }

    EXPECT_STREQ(output, "");
    EXPECT_EQ(descriptor.pProtocol->read_mode, input_mode::discarding);

    feed_protocol_input(&descriptor, "Ylook", output);

    EXPECT_STREQ(output, "look") << "the Y is the last byte discarded";
    EXPECT_EQ(descriptor.pProtocol->read_mode, input_mode::text);

    ProtocolDestroy(descriptor.pProtocol);
}

// Fix pin: #630 made an ESC near the end of a read text like any other while MXP is off; before
// it, the ESC and the bytes after it were held for the next read.
TEST(ProtocolInput, AnEscapeNearTheEndOfAReadIsTextWhileMxpIsOff)
{
    descriptor_data descriptor = make_protocol_input_descriptor();
    ASSERT_FALSE(descriptor.pProtocol->mxp_enabled);
    char output[MAX_INPUT_LENGTH] = { '\0' };

    feed_protocol_input(&descriptor, "look\033[1", output);

    EXPECT_STREQ(output, "look\033[1");
    EXPECT_EQ(descriptor.pProtocol->pending_input_length, 0);

    ProtocolDestroy(descriptor.pProtocol);
}

TEST(ProtocolHandshake, ProtocolNegotiateOffersTerminalTypeOnce)
{
    ProtocolDescriptor context;

    ProtocolNegotiate(&context.descriptor);
    EXPECT_EQ(context.read_output(), telnet_sequence(DO, TELOPT_TTYPE));
    EXPECT_TRUE(context.descriptor.pProtocol->option_states[eNEGOTIATED_TTYPE]);

    ProtocolNegotiate(&context.descriptor);
    EXPECT_EQ(context.read_output(), "");
}

TEST(ProtocolHandshake, TerminalTypeRefusalOffersEveryOtherProtocolWithoutAskingForTheType)
{
    ProtocolDescriptor context(msdp_agreement::none);
    ProtocolNegotiate(&context.descriptor);
    context.read_output();

    EXPECT_EQ(reply_to(context, telnet_sequence(WONT, TELOPT_TTYPE)), expected_protocol_offers());

    protocol_t* protocol = context.descriptor.pProtocol;
    EXPECT_FALSE(protocol->ttype_enabled);
    EXPECT_FALSE(protocol->option_states[eNEGOTIATED_TTYPE]);
    EXPECT_TRUE(protocol->negotiated);
    EXPECT_TRUE(protocol->option_states[eNEGOTIATED_MCCP]) << "MCCP is recorded as offered unsent";

    EXPECT_EQ(reply_to(context, telnet_sequence(WONT, TELOPT_TTYPE)), "");
}

TEST(ProtocolHandshake,
    TerminalTypeIsWithdrawnRefusedAndAgreedAgainWithoutOfferingTheOtherOptionsAgain)
{
    ProtocolDescriptor context;
    reply_to(context, telnet_sequence(WILL, TELOPT_TTYPE));

    EXPECT_EQ(reply_to(context, telnet_sequence(WILL, TELOPT_TTYPE)), "");

    EXPECT_EQ(reply_to(context, telnet_sequence(WONT, TELOPT_TTYPE)),
        telnet_sequence(DONT, TELOPT_TTYPE));
    EXPECT_FALSE(context.descriptor.pProtocol->ttype_enabled);

    EXPECT_EQ(reply_to(context, telnet_sequence(DO, TELOPT_TTYPE)),
        telnet_sequence(WONT, TELOPT_TTYPE));
    EXPECT_EQ(reply_to(context, telnet_sequence(DONT, TELOPT_TTYPE)), "");

    EXPECT_EQ(reply_to(context, telnet_sequence(WILL, TELOPT_TTYPE)),
        telnet_sequence(DO, TELOPT_TTYPE));
    EXPECT_TRUE(context.descriptor.pProtocol->ttype_enabled);
}

TEST(ProtocolHandshake, EchoIsAgreedWithdrawnAndRefused)
{
    ProtocolDescriptor context;

    EXPECT_EQ(reply_to(context, telnet_sequence(DO, TELOPT_ECHO)), telnet_sequence(WILL, TELOPT_ECHO));
    EXPECT_TRUE(context.descriptor.pProtocol->echo_enabled);
    EXPECT_TRUE(context.descriptor.pProtocol->option_states[eNEGOTIATED_ECHO]);
    EXPECT_EQ(reply_to(context, telnet_sequence(DO, TELOPT_ECHO)), "");

    EXPECT_EQ(reply_to(context, telnet_sequence(DONT, TELOPT_ECHO)), telnet_sequence(WONT, TELOPT_ECHO));
    EXPECT_FALSE(context.descriptor.pProtocol->echo_enabled);

    EXPECT_EQ(reply_to(context, telnet_sequence(WILL, TELOPT_ECHO)), telnet_sequence(DONT, TELOPT_ECHO));
    EXPECT_EQ(reply_to(context, telnet_sequence(WONT, TELOPT_ECHO)), "");
}

TEST(ProtocolHandshake, WindowSizeIsAgreedWithdrawnAndRefused)
{
    ProtocolDescriptor context;
    protocol_t* protocol = context.descriptor.pProtocol;

    EXPECT_EQ(reply_to(context, telnet_sequence(WILL, TELOPT_NAWS)), telnet_sequence(DO, TELOPT_NAWS));
    EXPECT_TRUE(protocol->naws_enabled);

    EXPECT_EQ(reply_to(context, telnet_sequence(WONT, TELOPT_NAWS)), telnet_sequence(DONT, TELOPT_NAWS));
    EXPECT_FALSE(protocol->naws_enabled);

    EXPECT_EQ(reply_to(context, telnet_sequence(DO, TELOPT_NAWS)), telnet_sequence(WONT, TELOPT_NAWS));
}

TEST(ProtocolHandshake, CharsetAgreementRequestsLatin1UntilTheClientWithdraws)
{
    ProtocolDescriptor context;

    EXPECT_EQ(reply_to(context, telnet_sequence(WILL, TELOPT_CHARSET)),
        telnet_sequence(DO, TELOPT_CHARSET) + expected_charset_request());
    EXPECT_TRUE(context.descriptor.pProtocol->charset_enabled);
    EXPECT_EQ(reply_to(context, telnet_sequence(WILL, TELOPT_CHARSET)), "");

    EXPECT_EQ(reply_to(context, telnet_sequence(WONT, TELOPT_CHARSET)),
        telnet_sequence(DONT, TELOPT_CHARSET));
    EXPECT_FALSE(context.descriptor.pProtocol->charset_enabled);

    EXPECT_EQ(reply_to(context, telnet_sequence(WILL, TELOPT_CHARSET)),
        telnet_sequence(DO, TELOPT_CHARSET) + expected_charset_request());
    EXPECT_EQ(reply_to(context, telnet_sequence(DO, TELOPT_CHARSET)),
        telnet_sequence(WONT, TELOPT_CHARSET));
}

TEST(ProtocolHandshake, CharsetAgreementAfterTheServerOfferRequestsLatin1Alone)
{
    ProtocolDescriptor context;
    reply_to(context, telnet_sequence(WILL, TELOPT_TTYPE));

    EXPECT_EQ(reply_to(context, telnet_sequence(WILL, TELOPT_CHARSET)), expected_charset_request());
    EXPECT_EQ(context.descriptor.pProtocol->variables.number(eMSDP_UTF_8), 0);
}

TEST(ProtocolHandshake, MsdpOfferedByTheClientIsRefused)
{
    ProtocolDescriptor context(msdp_agreement::none);

    EXPECT_EQ(reply_to(context, telnet_sequence(WILL, TELOPT_MSDP)), telnet_sequence(DONT, TELOPT_MSDP));
    EXPECT_FALSE(context.descriptor.pProtocol->msdp_enabled);
}

TEST(ProtocolHandshake, MsdpCommandsBeforeTheClientsDoAreIgnored)
{
    ProtocolDescriptor context(msdp_agreement::none);
    protocol_t* protocol = context.descriptor.pProtocol;
    protocol->variables.set_reported(eMSDP_HEALTH, false);

    EXPECT_EQ(reply_to(context, msdp_packet(msdp_pair_payload("REPORT", "HEALTH"))), "");
    EXPECT_EQ(reply_to(context, msdp_packet(msdp_pair_payload("SEND", "SERVER_ID"))), "");
    EXPECT_EQ(reply_to(context, msdp_packet(msdp_pair_payload("LIST", "COMMANDS"))), "");

    EXPECT_FALSE(protocol->variables.is_reported(eMSDP_HEALTH));
}

TEST(ProtocolHandshake, SendAtTheLoginScreenAnswersOnlyVariablesThatDescribeTheConnection)
{
    ProtocolDescriptor context;
    context.descriptor.character = nullptr;

    EXPECT_EQ(reply_to(context, msdp_packet(msdp_pair_payload("SEND", "SERVER_ID"))),
        expected_msdp_pair("SERVER_ID", MUD_NAME));
    EXPECT_EQ(reply_to(context, msdp_packet(msdp_pair_payload("SEND", "HEALTH"))), "");
}

TEST(ProtocolHandshake, ReportAtTheLoginScreenSendsAConnectionVariableAtOnce)
{
    ProtocolDescriptor context;
    context.descriptor.character = nullptr;
    protocol_t* protocol = context.descriptor.pProtocol;

    EXPECT_EQ(reply_to(context, msdp_packet(msdp_pair_payload("REPORT", "SERVER_ID"))),
        expected_msdp_pair("SERVER_ID", MUD_NAME));
    EXPECT_FALSE(protocol->variables.is_dirty(eMSDP_SERVER_ID));
}

TEST(ProtocolHandshake, ReportAtTheLoginScreenHoldsACharacterVariable)
{
    ProtocolDescriptor context;
    context.descriptor.character = nullptr;
    protocol_t* protocol = context.descriptor.pProtocol;
    protocol->variables.set_reported(eMSDP_HEALTH, false);
    protocol->variables.mark_clean(eMSDP_HEALTH);

    EXPECT_EQ(reply_to(context, msdp_packet(msdp_pair_payload("REPORT", "HEALTH"))), "");
    EXPECT_TRUE(protocol->variables.is_reported(eMSDP_HEALTH));
    EXPECT_TRUE(protocol->variables.is_dirty(eMSDP_HEALTH));
}

TEST(ProtocolHandshake, SendAtAMenuWithAStandInCharacterAnswersOnlyVariablesThatNeedNoCharacter)
{
    ProtocolDescriptor context;
    context.descriptor.connected = CON_ACCTMENU;
    REMOVE_BIT(context.character.specials2.pref, PRF_MSDP);

    EXPECT_EQ(reply_to(context, msdp_packet(msdp_pair_payload("SEND", "SERVER_ID"))),
        expected_msdp_pair("SERVER_ID", MUD_NAME));
    EXPECT_EQ(reply_to(context, msdp_packet(msdp_pair_payload("SEND", "HEALTH"))), "");
}

TEST(ProtocolHandshake, SendAtAMenuWithALoadedCharacterAnswersNoCharacterVariable)
{
    ProtocolDescriptor context;
    context.descriptor.connected = CON_ACCTMENU;
    MSDPSetNumber(&context.descriptor, eMSDP_HEALTH, 87);

    EXPECT_EQ(reply_to(context, msdp_packet(msdp_pair_payload("SEND", "HEALTH"))), "");
}

TEST(ProtocolHandshake, ReportOfACharacterVariableWaitsForTheNextUpdate)
{
    ProtocolDescriptor context;
    protocol_t* protocol = context.descriptor.pProtocol;
    protocol->variables.set_reported(eMSDP_HEALTH, false);
    MSDPSetNumber(&context.descriptor, eMSDP_HEALTH, 60);
    context.read_output();

    EXPECT_EQ(reply_to(context, msdp_packet(msdp_pair_payload("REPORT", "HEALTH"))), "");
    EXPECT_TRUE(protocol->variables.is_reported(eMSDP_HEALTH));
    EXPECT_TRUE(protocol->variables.is_dirty(eMSDP_HEALTH));

    MSDPUpdate(&context.descriptor);

    const std::string update = context.read_output();
    EXPECT_NE(update.find(expected_msdp_pair("HEALTH", "60")), std::string::npos);
    EXPECT_FALSE(protocol->variables.is_dirty(eMSDP_HEALTH));
}

TEST(ProtocolHandshake, ANewConnectionStartsWithoutMsdpAndWithNothingReported)
{
    ProtocolDescriptor first_connection;
    reply_to(first_connection, msdp_packet(msdp_pair_payload("REPORT", "HEALTH")));
    ASSERT_TRUE(first_connection.descriptor.pProtocol->variables.is_reported(eMSDP_HEALTH));

    ProtocolDescriptor second_connection(msdp_agreement::none);

    EXPECT_FALSE(second_connection.descriptor.pProtocol->msdp_enabled);
    EXPECT_FALSE(second_connection.descriptor.pProtocol->variables.is_reported(eMSDP_HEALTH));
}

TEST(ProtocolMssp, RequestSendsTheStatusTableAgainEachTimeItIsReenabled)
{
    ProtocolDescriptor context;

    EXPECT_EQ(reply_to(context, telnet_sequence(DO, TELOPT_MSSP)),
        telnet_sequence(WILL, TELOPT_MSSP) + expected_mssp_packet());
    EXPECT_TRUE(context.descriptor.pProtocol->mssp_enabled);
    EXPECT_EQ(reply_to(context, telnet_sequence(DO, TELOPT_MSSP)), "");

    EXPECT_EQ(reply_to(context, telnet_sequence(DONT, TELOPT_MSSP)), telnet_sequence(WONT, TELOPT_MSSP));
    EXPECT_FALSE(context.descriptor.pProtocol->mssp_enabled);

    EXPECT_EQ(reply_to(context, telnet_sequence(DO, TELOPT_MSSP)),
        telnet_sequence(WILL, TELOPT_MSSP) + expected_mssp_packet());
    EXPECT_EQ(reply_to(context, telnet_sequence(WILL, TELOPT_MSSP)), telnet_sequence(DONT, TELOPT_MSSP));
}

TEST(ProtocolMssp, StatusTableAfterTheServerOfferIsSentWithoutAnotherAgreement)
{
    ProtocolDescriptor context;
    reply_to(context, telnet_sequence(WILL, TELOPT_TTYPE));

    EXPECT_EQ(reply_to(context, telnet_sequence(DO, TELOPT_MSSP)), expected_mssp_packet());
}

TEST(ProtocolHandshake, CompressionIsAgreedAndWithdrawnSilentlyBecauseMccpIsNotBuiltIn)
{
    ProtocolDescriptor context;
    protocol_t* protocol = context.descriptor.pProtocol;

    EXPECT_EQ(reply_to(context, telnet_sequence(DO, TELOPT_MCCP)), "");
    EXPECT_TRUE(protocol->mccp_enabled);
    EXPECT_TRUE(protocol->option_states[eNEGOTIATED_MCCP]);
    EXPECT_EQ(reply_to(context, telnet_sequence(DO, TELOPT_MCCP)), "");
    EXPECT_TRUE(protocol->mccp_enabled);

    EXPECT_EQ(reply_to(context, telnet_sequence(DONT, TELOPT_MCCP)), "");
    EXPECT_FALSE(protocol->mccp_enabled);
    EXPECT_FALSE(protocol->option_states[eNEGOTIATED_MCCP]);
    EXPECT_EQ(reply_to(context, telnet_sequence(DONT, TELOPT_MCCP)), "");

    EXPECT_EQ(reply_to(context, telnet_sequence(WILL, TELOPT_MCCP)), telnet_sequence(DONT, TELOPT_MCCP));
}

TEST(ProtocolHandshake, SoundIsAgreedWithdrawnAndRefused)
{
    ProtocolDescriptor context;

    EXPECT_EQ(reply_to(context, telnet_sequence(DO, TELOPT_MSP)), telnet_sequence(WILL, TELOPT_MSP));
    EXPECT_TRUE(context.descriptor.pProtocol->msp_enabled);

    EXPECT_EQ(reply_to(context, telnet_sequence(DONT, TELOPT_MSP)), telnet_sequence(WONT, TELOPT_MSP));
    EXPECT_FALSE(context.descriptor.pProtocol->msp_enabled);

    EXPECT_EQ(reply_to(context, telnet_sequence(WILL, TELOPT_MSP)), telnet_sequence(DONT, TELOPT_MSP));
}

TEST(ProtocolHandshake, MxpOfferedByTheClientIsAcceptedAndStartsTheSecureLine)
{
    ProtocolDescriptor context;
    protocol_t* protocol = context.descriptor.pProtocol;

    EXPECT_EQ(reply_to(context, telnet_sequence(WILL, TELOPT_MXP)),
        telnet_sequence(DO, TELOPT_MXP) + expected_mxp_start());
    EXPECT_TRUE(protocol->mxp_enabled);
    EXPECT_TRUE(protocol->option_states[eNEGOTIATED_MXP]);
    EXPECT_EQ(protocol->variables.number(eMSDP_MXP), 1);

    EXPECT_EQ(reply_to(context, telnet_sequence(WILL, TELOPT_MXP)), "");
}

TEST(ProtocolHandshake, MxpRequestedByTheClientIsAnsweredWithWill)
{
    ProtocolDescriptor context;

    EXPECT_EQ(reply_to(context, telnet_sequence(DO, TELOPT_MXP)),
        telnet_sequence(WILL, TELOPT_MXP) + expected_mxp_start());
    EXPECT_TRUE(context.descriptor.pProtocol->mxp_enabled);
    EXPECT_TRUE(context.descriptor.pProtocol->option_states[eNEGOTIATED_MXP2]);
}

TEST(ProtocolHandshake, MxpRefusalBeforeItStartsIsRetriedWithWill)
{
    ProtocolDescriptor context;

    EXPECT_EQ(reply_to(context, telnet_sequence(WONT, TELOPT_MXP)), telnet_sequence(WILL, TELOPT_MXP));
    EXPECT_FALSE(context.descriptor.pProtocol->mxp_enabled);
    EXPECT_TRUE(context.descriptor.pProtocol->option_states[eNEGOTIATED_MXP2]);

    EXPECT_EQ(reply_to(context, telnet_sequence(DO, TELOPT_MXP)), expected_mxp_start());
    EXPECT_TRUE(context.descriptor.pProtocol->mxp_enabled);
}

TEST(ProtocolHandshake, MxpSwitchedOffLeavesTheMsdpMxpFlagSetButSendsNoTags)
{
    ProtocolDescriptor offered_by_client;
    reply_to(offered_by_client, telnet_sequence(WILL, TELOPT_MXP));

    EXPECT_EQ(reply_to(offered_by_client, telnet_sequence(WONT, TELOPT_MXP)),
        telnet_sequence(DONT, TELOPT_MXP));
    EXPECT_FALSE(offered_by_client.descriptor.pProtocol->mxp_enabled);
    EXPECT_EQ(offered_by_client.descriptor.pProtocol->variables.number(eMSDP_MXP), 1);
    MXPSendTag(&offered_by_client.descriptor, "<B>");
    EXPECT_EQ(offered_by_client.read_output(), "");

    ProtocolDescriptor requested_by_client;
    reply_to(requested_by_client, telnet_sequence(DO, TELOPT_MXP));

    EXPECT_EQ(reply_to(requested_by_client, telnet_sequence(DONT, TELOPT_MXP)),
        telnet_sequence(WONT, TELOPT_MXP));
    EXPECT_FALSE(requested_by_client.descriptor.pProtocol->mxp_enabled);
    EXPECT_EQ(requested_by_client.descriptor.pProtocol->variables.number(eMSDP_MXP), 1);
}

TEST(ProtocolHandshake, AtcpIsAgreedButOnlyUsedWhileMsdpIsOff)
{
    ProtocolDescriptor context;
    protocol_t* protocol = context.descriptor.pProtocol;
    MSDPSetNumber(&context.descriptor, eMSDP_HEALTH, 87);

    EXPECT_EQ(reply_to(context, telnet_sequence(WILL, TELOPT_ATCP)), telnet_sequence(DO, TELOPT_ATCP));
    EXPECT_TRUE(protocol->atcp_enabled);
    EXPECT_EQ(reply_to(context, telnet_sequence(WILL, TELOPT_ATCP)), "");
    EXPECT_EQ(reply_to(context, msdp_packet(msdp_pair_payload("SEND", "HEALTH"))),
        expected_msdp_pair("HEALTH", "87"));

    EXPECT_EQ(reply_to(context, telnet_sequence(WONT, TELOPT_ATCP)), telnet_sequence(DONT, TELOPT_ATCP));
    EXPECT_FALSE(protocol->atcp_enabled);
    EXPECT_FALSE(protocol->option_states[eNEGOTIATED_ATCP]);
    EXPECT_EQ(reply_to(context, telnet_sequence(DO, TELOPT_ATCP)), telnet_sequence(WONT, TELOPT_ATCP));
}

TEST(ProtocolHandshake, AtcpAgreedBeforeMsdpCarriesTheVariablesOnceMsdpIsOff)
{
    ProtocolDescriptor context(msdp_agreement::none);
    MSDPSetNumber(&context.descriptor, eMSDP_HEALTH, 87);

    EXPECT_EQ(reply_to(context, telnet_sequence(WILL, TELOPT_ATCP)), telnet_sequence(DO, TELOPT_ATCP));
    EXPECT_EQ(reply_to(context, telnet_sequence(DO, TELOPT_MSDP)), telnet_sequence(WILL, TELOPT_MSDP));
    EXPECT_EQ(reply_to(context, telnet_sequence(DONT, TELOPT_MSDP)), telnet_sequence(WONT, TELOPT_MSDP));

    EXPECT_EQ(reply_to(context, telnet_subnegotiation(TELOPT_ATCP, "@SEND HEALTH")),
        expected_atcp_pair("HEALTH", "87"));
}

TEST(ProtocolHandshake, AtcpAgreedAfterMsdpCarriesTheVariablesOnceMsdpIsOff)
{
    ProtocolDescriptor context(msdp_agreement::none);
    MSDPSetNumber(&context.descriptor, eMSDP_HEALTH, 87);

    EXPECT_EQ(reply_to(context, telnet_sequence(DO, TELOPT_MSDP)), telnet_sequence(WILL, TELOPT_MSDP));
    EXPECT_EQ(reply_to(context, telnet_sequence(WILL, TELOPT_ATCP)), telnet_sequence(DO, TELOPT_ATCP));
    EXPECT_EQ(reply_to(context, telnet_sequence(DONT, TELOPT_MSDP)), telnet_sequence(WONT, TELOPT_MSDP));

    EXPECT_EQ(reply_to(context, telnet_subnegotiation(TELOPT_ATCP, "@SEND HEALTH")),
        expected_atcp_pair("HEALTH", "87"));
}

TEST(ProtocolHandshake, AtcpCommandsChangeNothingWhileMsdpIsOn)
{
    ProtocolDescriptor context;
    protocol_t* protocol = context.descriptor.pProtocol;
    reply_to(context, telnet_sequence(WILL, TELOPT_ATCP));
    ASSERT_TRUE(protocol->atcp_enabled);
    protocol->variables.set_reported(eMSDP_HEALTH, false);
    MSDPSetNumber(&context.descriptor, eMSDP_HEALTH, 87);

    EXPECT_EQ(reply_to(context, telnet_subnegotiation(TELOPT_ATCP, "@REPORT HEALTH")), "");
    EXPECT_EQ(reply_to(context, telnet_subnegotiation(TELOPT_ATCP, "@SEND HEALTH")), "");

    EXPECT_FALSE(protocol->variables.is_reported(eMSDP_HEALTH));
}

TEST(ProtocolHandshake, AnUnaskedDoMsdpGetsNoSecondWillWhenTheOtherOptionsAreOffered)
{
    ProtocolDescriptor context(msdp_agreement::none);
    EXPECT_EQ(reply_to(context, telnet_sequence(DO, TELOPT_MSDP)), telnet_sequence(WILL, TELOPT_MSDP));

    const std::string offers = reply_to(context, telnet_sequence(WILL, TELOPT_TTYPE));

    EXPECT_NE(offers.find(telnet_sequence(WILL, TELOPT_MSSP)), std::string::npos) << "the offers were made";
    EXPECT_EQ(offers.find(telnet_sequence(WILL, TELOPT_MSDP)), std::string::npos);
    EXPECT_TRUE(context.descriptor.pProtocol->msdp_enabled);
}

TEST(ProtocolHandshake, RefusalsOfWhatWasNeverAgreedGetNoReply)
{
    ProtocolDescriptor context(msdp_agreement::none);
    const std::vector<std::string> refusals = { telnet_sequence(DONT, TELOPT_TTYPE),
        telnet_sequence(DONT, TELOPT_ECHO), telnet_sequence(WONT, TELOPT_ECHO),
        telnet_sequence(WONT, TELOPT_NAWS), telnet_sequence(DONT, TELOPT_NAWS),
        telnet_sequence(WONT, TELOPT_CHARSET), telnet_sequence(DONT, TELOPT_CHARSET),
        telnet_sequence(WONT, TELOPT_MSDP), telnet_sequence(DONT, TELOPT_MSSP),
        telnet_sequence(WONT, TELOPT_MSSP), telnet_sequence(WONT, TELOPT_MCCP),
        telnet_sequence(DONT, TELOPT_MSP), telnet_sequence(WONT, TELOPT_MSP),
        telnet_sequence(DONT, TELOPT_MXP), telnet_sequence(DONT, TELOPT_ATCP),
        telnet_sequence(WONT, TELOPT_ATCP), telnet_sequence(DONT, TELOPT_EOR),
        telnet_sequence(WONT, TELOPT_EOR), telnet_sequence(DONT, TELOPT_SGA),
        telnet_sequence(WONT, TELOPT_SGA) };

    for (std::size_t refusal_index = 0; refusal_index < refusals.size(); ++refusal_index) {
        EXPECT_EQ(reply_to(context, refusals[refusal_index]), "") << "refusal " << refusal_index;
    }

    for (int negotiated = eNEGOTIATED_TTYPE; negotiated < eNEGOTIATED_MAX; ++negotiated) {
        EXPECT_FALSE(context.descriptor.pProtocol->option_states[negotiated]) << "negotiated enum " << negotiated;
    }
}

TEST(ProtocolHandshake, UnknownOptionsAreRefusedAndTheirRefusalsIgnored)
{
    ProtocolDescriptor context;

    EXPECT_EQ(reply_to(context, telnet_sequence(WILL, UNKNOWN_TELNET_OPTION)),
        telnet_sequence(DONT, UNKNOWN_TELNET_OPTION));
    EXPECT_EQ(reply_to(context, telnet_sequence(DO, UNKNOWN_TELNET_OPTION)),
        telnet_sequence(WONT, UNKNOWN_TELNET_OPTION));
    EXPECT_EQ(reply_to(context, telnet_sequence(WONT, UNKNOWN_TELNET_OPTION)), "");
    EXPECT_EQ(reply_to(context, telnet_sequence(DONT, UNKNOWN_TELNET_OPTION)), "");
}

TEST(ProtocolHandshake, RefusalOfTheBinaryOptionKeepsItsZeroOptionByte)
{
    ProtocolDescriptor context;

    EXPECT_EQ(reply_to(context, telnet_sequence(DO, TELOPT_BINARY)),
        telnet_sequence(WONT, TELOPT_BINARY));
    EXPECT_EQ(reply_to(context, telnet_sequence(WILL, TELOPT_BINARY)),
        telnet_sequence(DONT, TELOPT_BINARY));
}

TEST(ProtocolSubnegotiation, TerminalTypeIsIgnoredUntilTheClientAgreesToSendIt)
{
    ProtocolDescriptor context;

    EXPECT_EQ(reply_to(context, ttype_reply("Mudlet 4.17.2")), "");

    EXPECT_EQ(context.descriptor.pProtocol->variables.text(eMSDP_CLIENT_NAME), "Unknown");
    EXPECT_FALSE(context.descriptor.pProtocol->last_ttype.has_value());
}

TEST(ProtocolSubnegotiation, ClientValuesReportedBeforeTheTerminalTypeAreSentOnceDetected)
{
    ProtocolDescriptor context;
    context.descriptor.character = nullptr;
    context.descriptor.pProtocol->ttype_enabled = true;

    EXPECT_EQ(reply_to(context, msdp_packet(msdp_pair_payload("REPORT", "CLIENT_NAME"))),
        expected_msdp_pair("CLIENT_NAME", "Unknown"));
    EXPECT_EQ(reply_to(context, msdp_packet(msdp_pair_payload("REPORT", "XTERM_256_COLORS"))),
        expected_msdp_pair("XTERM_256_COLORS", "0"));

    EXPECT_EQ(reply_to(context, ttype_reply("TinTin++")),
        ttype_send_sequence() + expected_msdp_pair("CLIENT_NAME", "TinTin++"));
    EXPECT_EQ(reply_to(context, ttype_reply("XTERM-256COLOR")),
        ttype_send_sequence() + expected_msdp_pair("XTERM_256_COLORS", "1"));
    EXPECT_EQ(reply_to(context, ttype_reply("XTERM-256COLOR")), "");
}

TEST(ProtocolSubnegotiation, FirstTerminalTypeNamesTheClientAndEachNewTypeAsksForTheNext)
{
    ProtocolDescriptor context;
    protocol_t* protocol = context.descriptor.pProtocol;
    protocol->ttype_enabled = true;

    EXPECT_EQ(reply_to(context, ttype_reply("TinTin++")), ttype_send_sequence());
    EXPECT_EQ(protocol->variables.text(eMSDP_CLIENT_NAME), "TinTin++");
    EXPECT_EQ(protocol->last_ttype, "TinTin++");
    EXPECT_EQ(protocol->xterm_256_support, eUNKNOWN);

    EXPECT_EQ(reply_to(context, ttype_reply("XTERM-256COLOR")), ttype_send_sequence());
    EXPECT_EQ(protocol->variables.text(eMSDP_CLIENT_NAME), "TinTin++");
    EXPECT_EQ(protocol->last_ttype, "XTERM-256COLOR");
    EXPECT_EQ(protocol->xterm_256_support, eYES);
    EXPECT_EQ(protocol->variables.number(eMSDP_XTERM_256_COLORS), 1);

    EXPECT_EQ(reply_to(context, ttype_reply("MTTS 2825")), ttype_send_sequence());
    EXPECT_EQ(protocol->last_ttype, "MTTS 2825");

    EXPECT_EQ(reply_to(context, ttype_reply("MTTS 2825")), "") << "a repeated type ends the cycle";
}

TEST(ProtocolSubnegotiation, TerminalTypeCycleEndsWhenItReturnsToTheClientName)
{
    ProtocolDescriptor context;
    context.descriptor.pProtocol->ttype_enabled = true;

    reply_to(context, ttype_reply("TinTin++"));
    reply_to(context, ttype_reply("XTERM"));

    EXPECT_EQ(reply_to(context, ttype_reply("TinTin++")), "");
    EXPECT_EQ(context.descriptor.pProtocol->last_ttype, "XTERM");
}

TEST(ProtocolSubnegotiation, ClientNameSetEarlierIsKeptWhileTheTypesStillCycle)
{
    ProtocolDescriptor context;
    protocol_t* protocol = context.descriptor.pProtocol;
    protocol->ttype_enabled = true;
    feed_msdp_command(&context.descriptor, "CLIENT_NAME", "MyClient");

    EXPECT_EQ(reply_to(context, ttype_reply("XTERM")), ttype_send_sequence());
    EXPECT_EQ(protocol->variables.text(eMSDP_CLIENT_NAME), "MyClient");

    EXPECT_EQ(reply_to(context, ttype_reply("MyClient")), "");
    EXPECT_EQ(protocol->last_ttype, "XTERM");
}

TEST(ProtocolSubnegotiation, AnsiAsTheFirstTerminalTypeAsksForNoOther)
{
    ProtocolDescriptor context;
    protocol_t* protocol = context.descriptor.pProtocol;
    protocol->ttype_enabled = true;

    EXPECT_EQ(reply_to(context, ttype_reply("ANSI")), "");
    EXPECT_EQ(protocol->variables.text(eMSDP_CLIENT_NAME), "ANSI");
    EXPECT_EQ(protocol->last_ttype, "ANSI");

    EXPECT_EQ(reply_to(context, ttype_reply("VT100")), ttype_send_sequence())
        << "only an ANSI first reply stops the cycle";
}

TEST(ProtocolSubnegotiation, TerminalTypeKeepsTheFirst64PrintableBytes)
{
    ProtocolDescriptor context;
    protocol_t* protocol = context.descriptor.pProtocol;
    protocol->ttype_enabled = true;
    std::string terminal_type = "\001Tin\177";
    terminal_type.push_back(static_cast<char>(0x80));
    terminal_type += "Tin";
    terminal_type.append(70, 'A');

    EXPECT_EQ(reply_to(context, ttype_reply(terminal_type)), ttype_send_sequence());

    EXPECT_EQ(protocol->variables.text(eMSDP_CLIENT_NAME),
        "TinTin" + std::string(58, 'A'));
}

TEST(ProtocolSubnegotiation, EmptyTerminalTypeBecomesAnEmptyClientName)
{
    ProtocolDescriptor context;
    context.descriptor.pProtocol->ttype_enabled = true;

    EXPECT_EQ(reply_to(context, ttype_reply("")), ttype_send_sequence());

    EXPECT_EQ(context.descriptor.pProtocol->variables.text(eMSDP_CLIENT_NAME), "");
    EXPECT_EQ(context.descriptor.pProtocol->last_ttype, "");
}

TEST(ProtocolSubnegotiation, MudletTypeIsSplitIntoClientAndVersionAndItsVersionDecides256Colours)
{
    ProtocolDescriptor current_mudlet;
    current_mudlet.descriptor.pProtocol->ttype_enabled = true;
    reply_to(current_mudlet, ttype_reply("Mudlet 4.17.2"));
    protocol_t* current_protocol = current_mudlet.descriptor.pProtocol;

    EXPECT_EQ(current_protocol->variables.text(eMSDP_CLIENT_NAME), "Mudlet");
    EXPECT_EQ(current_protocol->variables.text(eMSDP_CLIENT_VERSION), "4.17.2");
    EXPECT_EQ(current_protocol->last_ttype, "Mudlet 4.17.2");
    EXPECT_EQ(current_protocol->xterm_256_support, eYES);
    EXPECT_EQ(current_protocol->variables.number(eMSDP_XTERM_256_COLORS), 1);

    ProtocolDescriptor old_mudlet;
    old_mudlet.descriptor.pProtocol->ttype_enabled = true;
    reply_to(old_mudlet, ttype_reply("Mudlet 1.0"));
    protocol_t* old_protocol = old_mudlet.descriptor.pProtocol;

    EXPECT_EQ(old_protocol->variables.text(eMSDP_CLIENT_VERSION), "1.0");
    EXPECT_EQ(old_protocol->xterm_256_support, eSOMETIMES);
    EXPECT_EQ(old_protocol->variables.number(eMSDP_XTERM_256_COLORS), 0);

    ProtocolDescriptor unversioned_mudlet;
    unversioned_mudlet.descriptor.pProtocol->ttype_enabled = true;
    reply_to(unversioned_mudlet, ttype_reply("Mudlet"));
    protocol_t* unversioned_protocol = unversioned_mudlet.descriptor.pProtocol;

    EXPECT_EQ(unversioned_protocol->variables.text(eMSDP_CLIENT_NAME), "Mudlet");
    EXPECT_EQ(unversioned_protocol->variables.text(eMSDP_CLIENT_VERSION), "Unknown");
    EXPECT_EQ(unversioned_protocol->xterm_256_support, eSOMETIMES);
}

TEST(ProtocolSubnegotiation, DecafMudTypeIsSplitIntoClientAndVersionAndAlwaysHas256Colours)
{
    ProtocolDescriptor versioned;
    versioned.descriptor.pProtocol->ttype_enabled = true;
    reply_to(versioned, ttype_reply("DecafMUD 0.9.0"));

    EXPECT_EQ(versioned.descriptor.pProtocol->variables.text(eMSDP_CLIENT_NAME), "DecafMUD");
    EXPECT_EQ(versioned.descriptor.pProtocol->variables.text(eMSDP_CLIENT_VERSION), "0.9.0");
    EXPECT_EQ(versioned.descriptor.pProtocol->xterm_256_support, eYES);
    EXPECT_EQ(versioned.descriptor.pProtocol->variables.number(eMSDP_XTERM_256_COLORS), 1);

    ProtocolDescriptor unversioned;
    unversioned.descriptor.pProtocol->ttype_enabled = true;
    reply_to(unversioned, ttype_reply("DecafMUD"));

    EXPECT_EQ(unversioned.descriptor.pProtocol->variables.text(eMSDP_CLIENT_NAME), "DecafMUD");
    EXPECT_EQ(unversioned.descriptor.pProtocol->variables.text(eMSDP_CLIENT_VERSION), "Unknown");
    EXPECT_EQ(unversioned.descriptor.pProtocol->xterm_256_support, eYES);
}

TEST(ProtocolSubnegotiation, MttsBitsTurnOnAnsiUtf8And256ColoursAndLeaveTheClientVersion)
{
    ProtocolDescriptor all_bits;
    protocol_t* all_bits_protocol = all_bits.descriptor.pProtocol;
    all_bits_protocol->ttype_enabled = true;
    all_bits_protocol->variables.stored_number(eMSDP_ANSI_COLORS) = 0;
    reply_to(all_bits, ttype_reply("MTTS 13"));

    EXPECT_EQ(all_bits_protocol->variables.text(eMSDP_CLIENT_NAME), "MTTS 13");
    EXPECT_EQ(all_bits_protocol->variables.text(eMSDP_CLIENT_VERSION), "Unknown");
    EXPECT_EQ(all_bits_protocol->variables.number(eMSDP_ANSI_COLORS), 1);
    EXPECT_EQ(all_bits_protocol->variables.number(eMSDP_UTF_8), 1);
    EXPECT_EQ(all_bits_protocol->variables.number(eMSDP_XTERM_256_COLORS), 1);
    EXPECT_EQ(all_bits_protocol->xterm_256_support, eYES);

    ProtocolDescriptor no_bits;
    protocol_t* no_bits_protocol = no_bits.descriptor.pProtocol;
    no_bits_protocol->ttype_enabled = true;
    no_bits_protocol->variables.stored_number(eMSDP_ANSI_COLORS) = 0;
    reply_to(no_bits, ttype_reply("MTTS 2"));

    EXPECT_EQ(no_bits_protocol->variables.text(eMSDP_CLIENT_VERSION), "Unknown");
    EXPECT_EQ(no_bits_protocol->variables.number(eMSDP_ANSI_COLORS), 0);
    EXPECT_EQ(no_bits_protocol->variables.number(eMSDP_UTF_8), 0);
    EXPECT_EQ(no_bits_protocol->variables.number(eMSDP_XTERM_256_COLORS), 0);
    EXPECT_EQ(no_bits_protocol->xterm_256_support, eUNKNOWN);
}

TEST(ProtocolSubnegotiation, OnlyA256colorSuffixAfterTheFirstDashMeans256Colours)
{
    ProtocolDescriptor suffixed;
    suffixed.descriptor.pProtocol->ttype_enabled = true;
    reply_to(suffixed, ttype_reply("xterm-256color"));

    EXPECT_EQ(suffixed.descriptor.pProtocol->xterm_256_support, eYES);
    EXPECT_EQ(suffixed.descriptor.pProtocol->variables.number(eMSDP_XTERM_256_COLORS), 1);

    ProtocolDescriptor second_dash;
    second_dash.descriptor.pProtocol->ttype_enabled = true;
    reply_to(second_dash, ttype_reply("rxvt-unicode-256color"));

    EXPECT_EQ(second_dash.descriptor.pProtocol->xterm_256_support, eUNKNOWN);
    EXPECT_EQ(second_dash.descriptor.pProtocol->variables.number(eMSDP_XTERM_256_COLORS), 0);
}

// A client name and the 256-colour support the server records for it.
struct KnownClient {
    // The client's first TTYPE reply.
    std::string terminal_type;
    // The support recorded for it.
    support_t support;
    // The XTERM_256_COLORS value recorded for it.
    int xterm_256_colours;
};

TEST(ProtocolSubnegotiation, KnownClientNamesRecordTheir256ColourSupport)
{
    const std::vector<KnownClient> clients = { { "EMACS-RINZAI", eYES, 1 }, { "cmud", eSOMETIMES, 0 },
        { "ATLANTIS", eSOMETIMES, 0 }, { "KildClient", eSOMETIMES, 0 }, { "TinyFugue", eSOMETIMES, 0 },
        { "zMUD", eNO, 0 }, { "TinTin++", eUNKNOWN, 0 } };

    for (const KnownClient& client : clients) {
        ProtocolDescriptor context;
        context.descriptor.pProtocol->ttype_enabled = true;
        reply_to(context, ttype_reply(client.terminal_type));

        EXPECT_EQ(context.descriptor.pProtocol->xterm_256_support, client.support) << client.terminal_type;
        EXPECT_EQ(context.descriptor.pProtocol->variables.number(eMSDP_XTERM_256_COLORS),
            client.xterm_256_colours)
            << client.terminal_type;
    }
}

TEST(ProtocolSubnegotiation, WindowSizeIsStoredOnlyAfterTheClientAgreedToSendIt)
{
    ProtocolDescriptor context;
    protocol_t* protocol = context.descriptor.pProtocol;
    const std::string eighty_by_twenty_four = { '\0', 'P', '\0', '\030' };

    reply_to(context, naws_report(eighty_by_twenty_four));
    EXPECT_EQ(protocol->screen_width, 0);
    EXPECT_EQ(protocol->screen_height, 0);

    protocol->naws_enabled = true;
    reply_to(context, naws_report(eighty_by_twenty_four));
    EXPECT_EQ(protocol->screen_width, 80);
    EXPECT_EQ(protocol->screen_height, 24);

    const std::string doubled_iacs(8, static_cast<char>(IAC));
    reply_to(context, naws_report(doubled_iacs));
    EXPECT_EQ(protocol->screen_width, 65535);
    EXPECT_EQ(protocol->screen_height, 65535);
}

TEST(ProtocolSubnegotiation, ShortWindowSizeLeavesTheSizeAsItWas)
{
    descriptor_data descriptor = make_protocol_input_descriptor();
    protocol_t* protocol = descriptor.pProtocol;
    protocol->naws_enabled = true;
    char output[MAX_PROTOCOL_BUFFER + 1] = { '\0' };
    const std::string eighty_by_twenty_four = { '\0', 'P', '\0', '\030' };
    feed_protocol_input(&descriptor, naws_report(eighty_by_twenty_four), output);

    // A longer subnegotiation first leaves bytes a short report's read could pick up.
    feed_protocol_input(&descriptor, telnet_subnegotiation(UNKNOWN_TELNET_OPTION, "ABCDE"), output);
    const std::string width_and_one_height_byte = { '\0', 'd', '\0' };
    feed_protocol_input(&descriptor, naws_report(width_and_one_height_byte), output);

    EXPECT_EQ(protocol->screen_width, 80);
    EXPECT_EQ(protocol->screen_height, 24);
    ProtocolDestroy(protocol);
}

TEST(ProtocolSubnegotiation, CharsetReplyAndUnknownSubnegotiationsChangeNothing)
{
    ProtocolDescriptor context;
    protocol_t* protocol = context.descriptor.pProtocol;
    protocol->charset_enabled = true;
    const std::string accepted = std::string(1, static_cast<char>(ACCEPTED)) + "ISO-8859-1";

    EXPECT_EQ(reply_to(context, telnet_subnegotiation(TELOPT_CHARSET, accepted)), "");
    EXPECT_EQ(reply_to(context, telnet_subnegotiation(UNKNOWN_TELNET_OPTION, "data")), "");

    EXPECT_EQ(protocol->variables.number(eMSDP_UTF_8), 0);
    EXPECT_TRUE(protocol->charset_enabled);
    EXPECT_EQ(protocol->read_mode, input_mode::text);
}

TEST(ProtocolSubnegotiation, MsdpCommandsAreIgnoredWhileMsdpIsOff)
{
    ProtocolDescriptor context;
    context.descriptor.pProtocol->msdp_enabled = false;
    context.descriptor.pProtocol->variables.set_reported(eMSDP_HEALTH, false);
    MSDPSetNumber(&context.descriptor, eMSDP_HEALTH, 40);

    EXPECT_EQ(reply_to(context, msdp_packet(msdp_pair_payload("REPORT", "HEALTH"))), "");
    EXPECT_EQ(reply_to(context, msdp_packet(msdp_pair_payload("SEND", "HEALTH"))), "");

    EXPECT_FALSE(context.descriptor.pProtocol->variables.is_reported(eMSDP_HEALTH));
}

TEST(ProtocolAtcp, CommandsAreIgnoredWhileAtcpIsOff)
{
    ProtocolDescriptor context;
    context.descriptor.pProtocol->variables.set_reported(eMSDP_HEALTH, false);

    reply_to(context, telnet_subnegotiation(TELOPT_ATCP, "@REPORT HEALTH"));

    EXPECT_FALSE(context.descriptor.pProtocol->variables.is_reported(eMSDP_HEALTH));
}

TEST(ProtocolAtcp, EachAtNameStartsACommandAndEachSpaceStartsAValue)
{
    ProtocolDescriptor context;
    protocol_t* protocol = context.descriptor.pProtocol;
    protocol->msdp_enabled = false;
    protocol->atcp_enabled = true;
    disable_all_msdp_reports(protocol);

    reply_to(context, telnet_subnegotiation(TELOPT_ATCP, "@REPORT HEALTH MANA"));

    EXPECT_TRUE(protocol->variables.is_reported(eMSDP_HEALTH));
    EXPECT_TRUE(protocol->variables.is_reported(eMSDP_MANA));

    reply_to(context, telnet_subnegotiation(TELOPT_ATCP, "@UNREPORT HEALTH@REPORT MOVEMENT"));

    EXPECT_FALSE(protocol->variables.is_reported(eMSDP_HEALTH));
    EXPECT_TRUE(protocol->variables.is_reported(eMSDP_MANA));
    EXPECT_TRUE(protocol->variables.is_reported(eMSDP_MOVEMENT));
}

TEST(ProtocolAtcp, IgnoresTextBeforeTheFirstAtAndAValueLongerThanTheMsdpSizeLimit)
{
    ProtocolDescriptor context;
    protocol_t* protocol = context.descriptor.pProtocol;
    protocol->msdp_enabled = false;
    protocol->atcp_enabled = true;
    disable_all_msdp_reports(protocol);

    reply_to(context, telnet_subnegotiation(TELOPT_ATCP, "REPORT HEALTH"));
    EXPECT_FALSE(protocol->variables.is_reported(eMSDP_HEALTH));

    const std::string long_value = "@REPORT HEALTH" + std::string(MAX_MSDP_SIZE, 'X');
    reply_to(context, telnet_subnegotiation(TELOPT_ATCP, long_value));
    EXPECT_FALSE(protocol->variables.is_reported(eMSDP_HEALTH));
}

TEST(ProtocolAtcp, SendAnswersInAtcpForm)
{
    ProtocolDescriptor context;
    context.descriptor.pProtocol->msdp_enabled = false;
    context.descriptor.pProtocol->atcp_enabled = true;
    MSDPSetNumber(&context.descriptor, eMSDP_HEALTH, 87);

    EXPECT_EQ(reply_to(context, telnet_subnegotiation(TELOPT_ATCP, "@SEND HEALTH")),
        expected_atcp_pair("HEALTH", "87"));
}

// A connection that speaks ATCP and not MSDP, whose HEALTH is 87 and MANA 12.
class AtcpDescriptor : public ProtocolDescriptor {
public:
    AtcpDescriptor()
    {
        descriptor.pProtocol->msdp_enabled = false;
        descriptor.pProtocol->atcp_enabled = true;
        MSDPSetNumber(&descriptor, eMSDP_HEALTH, 87);
        MSDPSetNumber(&descriptor, eMSDP_MANA, 12);
    }
};

TEST(ProtocolAtcp, SendWithTwoValuesSendsEachOnce)
{
    AtcpDescriptor context;
    const std::string request = telnet_subnegotiation(TELOPT_ATCP, "@SEND HEALTH MANA");

    const std::string reply = reply_to(context, request);

    EXPECT_EQ(reply, expected_atcp_pair("HEALTH", "87") + expected_atcp_pair("MANA", "12"));
}

// Fix pin: #630 made an '@' with no name do nothing, even after another command; before it, the
// name before it carried over.
TEST(ProtocolAtcp, AnAtWithNoNameDoesNothingEvenAfterAnotherCommand)
{
    AtcpDescriptor context;
    const std::string request = telnet_subnegotiation(TELOPT_ATCP, "@SEND HEALTH@ MANA");

    const std::string reply = reply_to(context, request);

    EXPECT_EQ(reply, expected_atcp_pair("HEALTH", "87"));
}

TEST(ProtocolAtcp, AnAtWithNoNameAndNothingBeforeItDoesNothing)
{
    AtcpDescriptor context;

    EXPECT_EQ(reply_to(context, telnet_subnegotiation(TELOPT_ATCP, "@ HEALTH")), "");
}

// Fix pin: #630 made an MXP version reply typed text like any other while MXP is off; before it,
// the reply renamed the client and announced an MXP version.
TEST(ProtocolMxp, VersionReplyIsPlayerTextWhileMxpIsOff)
{
    ProtocolDescriptor context;
    protocol_t* protocol = context.descriptor.pProtocol;
    ASSERT_FALSE(protocol->mxp_enabled);
    char output[MAX_INPUT_LENGTH] = { '\0' };
    const std::string reply = mxp_version_reply("MXP=1.0 CLIENT=Faked VERSION=9.9");

    feed_protocol_input(&context.descriptor, reply, output);

    EXPECT_EQ(std::string(output), reply);
    EXPECT_EQ(context.read_output(), "");
    EXPECT_EQ(protocol->variables.text(eMSDP_CLIENT_NAME), "Unknown");
    EXPECT_EQ(protocol->variables.text(eMSDP_CLIENT_VERSION), "Unknown");
    EXPECT_EQ(protocol->mxp_version, "Unknown");
}

TEST(ProtocolMxp, VersionReplyIsActedOnWhileMxpIsOn)
{
    ProtocolDescriptor context;
    protocol_t* protocol = context.descriptor.pProtocol;
    protocol->mxp_enabled = true;

    EXPECT_EQ(reply_to(context, mxp_version_reply("MXP=1.0 CLIENT=CMUD VERSION=3.04")),
        expected_mxp_announcement("1.0"));

    EXPECT_EQ(protocol->variables.text(eMSDP_CLIENT_NAME), "CMUD");
    EXPECT_EQ(protocol->variables.text(eMSDP_CLIENT_VERSION), "3.04");
    EXPECT_EQ(protocol->mxp_version, "1.0");
}

TEST(ProtocolMxp, VersionReplyRecordsTheClientAndAnnouncesTheMxpVersion)
{
    ProtocolDescriptor context;
    protocol_t* protocol = context.descriptor.pProtocol;
    protocol->mxp_enabled = true;

    EXPECT_EQ(reply_to(context, mxp_version_reply("MXP=1.0 CLIENT=MUSHclient VERSION=4.94")),
        expected_mxp_announcement("1.0"));

    EXPECT_EQ(protocol->variables.text(eMSDP_CLIENT_NAME), "MUSHclient");
    EXPECT_EQ(protocol->variables.text(eMSDP_CLIENT_VERSION), "4.94");
    EXPECT_EQ(protocol->mxp_version, "1.0");
    EXPECT_EQ(protocol->xterm_256_support, eYES);
    EXPECT_EQ(protocol->variables.number(eMSDP_XTERM_256_COLORS), 1);
}

// The 256-colour support one MXP <VERSION> reply records.
struct MxpClientVersion {
    // The reply's attributes.
    std::string attributes;
    // The support recorded.
    support_t support;
    // The XTERM_256_COLORS value recorded.
    int xterm_256_colours;
};

TEST(ProtocolMxp, VersionComparedAsTextDecides256ColoursForMushclientCmudAndAtlantis)
{
    const std::vector<MxpClientVersion> replies = { { "CLIENT=MUSHclient VERSION=4.02", eYES, 1 },
        { "CLIENT=MUSHclient VERSION=4.01", eNO, 0 }, { "CLIENT=MUSHclient VERSION=10.00", eNO, 0 },
        { "CLIENT=CMUD VERSION=3.04", eYES, 1 }, { "CLIENT=CMUD VERSION=3.03", eNO, 0 },
        { "CLIENT=Atlantis VERSION=0.9.9.0", eYES, 1 }, { "CLIENT=zMUD VERSION=7.21", eUNKNOWN, 0 },
        { "CLIENT=CMUD", eUNKNOWN, 0 } };

    for (const MxpClientVersion& reply : replies) {
        ProtocolDescriptor context;
        context.descriptor.pProtocol->mxp_enabled = true;
        reply_to(context, mxp_version_reply(reply.attributes));

        EXPECT_EQ(context.descriptor.pProtocol->xterm_256_support, reply.support) << reply.attributes;
        EXPECT_EQ(context.descriptor.pProtocol->variables.number(eMSDP_XTERM_256_COLORS),
            reply.xterm_256_colours)
            << reply.attributes;
    }
}

TEST(ProtocolMxp, VersionReplyWithoutAnMxpVersionAnnouncesNothing)
{
    ProtocolDescriptor context;
    context.descriptor.pProtocol->mxp_enabled = true;
    protocol_t* protocol = context.descriptor.pProtocol;

    EXPECT_EQ(reply_to(context, mxp_version_reply("CLIENT=zMUD VERSION=7.21")), "");

    EXPECT_EQ(protocol->variables.text(eMSDP_CLIENT_NAME), "zMUD");
    EXPECT_EQ(protocol->variables.text(eMSDP_CLIENT_VERSION), "7.21");
    EXPECT_EQ(protocol->mxp_version, "Unknown");
}

TEST(ProtocolMxp, ValuesSkipAnOpeningQuoteAndEndAtTheFirstByteNotALetterDigitOrDot)
{
    ProtocolDescriptor quoted;
    quoted.descriptor.pProtocol->mxp_enabled = true;

    EXPECT_EQ(reply_to(quoted, mxp_version_reply("MXP=\"1.0\" CLIENT=\"TinTin++\" VERSION=\"2.02\"")),
        expected_mxp_announcement("1.0"));
    EXPECT_EQ(quoted.descriptor.pProtocol->variables.text(eMSDP_CLIENT_NAME), "TinTin");
    EXPECT_EQ(quoted.descriptor.pProtocol->variables.text(eMSDP_CLIENT_VERSION), "2.02");

    ProtocolDescriptor empty_value;
    empty_value.descriptor.pProtocol->mxp_enabled = true;
    reply_to(empty_value, mxp_version_reply("CLIENT= VERSION=\"\""));
    EXPECT_EQ(empty_value.descriptor.pProtocol->variables.text(eMSDP_CLIENT_NAME), "");
    EXPECT_EQ(empty_value.descriptor.pProtocol->variables.text(eMSDP_CLIENT_VERSION), "");
}

TEST(ProtocolMxp, ValueOfSixtyCharactersIsIgnoredAndOneOfFiftyNineKept)
{
    ProtocolDescriptor longest_kept;
    longest_kept.descriptor.pProtocol->mxp_enabled = true;
    const std::string fifty_nine(59, 'A');
    reply_to(longest_kept, mxp_version_reply("CLIENT=" + fifty_nine));
    EXPECT_EQ(longest_kept.descriptor.pProtocol->variables.text(eMSDP_CLIENT_NAME),
        fifty_nine);

    ProtocolDescriptor too_long;
    too_long.descriptor.pProtocol->mxp_enabled = true;
    reply_to(too_long, mxp_version_reply("CLIENT=" + std::string(60, 'A')));
    EXPECT_EQ(too_long.descriptor.pProtocol->variables.text(eMSDP_CLIENT_NAME), "Unknown");
}

TEST(ProtocolMxp, TextAroundTheReplyIsPlayerInputAndEveryLaterSequenceRepeatsTheAnnouncement)
{
    ProtocolDescriptor context;
    context.descriptor.pProtocol->mxp_enabled = true;
    char output[MAX_INPUT_LENGTH] = { '\0' };

    feed_protocol_input(&context.descriptor, "say " + mxp_version_reply("MXP=1.0") + "hello", output);

    EXPECT_STREQ(output, "say hello");
    EXPECT_EQ(context.read_output(), expected_mxp_announcement("1.0"));

    output[0] = '\0';
    feed_protocol_input(&context.descriptor, "\033[4z<SUPPORTS>", output);

    EXPECT_STREQ(output, "");
    EXPECT_EQ(context.read_output(), expected_mxp_announcement("1.0"));
}

// Fix pin: #636 made a reply split across reads read whole; before it, the first read's part was
// acted on and the rest reached the player's text.
TEST(ProtocolMxp, ReplySplitAcrossReadsIsReadWhole)
{
    ProtocolDescriptor context;
    context.descriptor.pProtocol->mxp_enabled = true;
    char output[MAX_INPUT_LENGTH] = { '\0' };

    feed_protocol_input(&context.descriptor, "\033[1z<VERSION MXP=1.0 CLIENT=CMUD", output);

    EXPECT_STREQ(output, "");
    EXPECT_EQ(context.read_output(), "");

    feed_protocol_input(&context.descriptor, " VERSION=3.04>look", output);

    EXPECT_STREQ(output, "look");
    EXPECT_EQ(context.read_output(), expected_mxp_announcement("1.0"));
    EXPECT_EQ(context.descriptor.pProtocol->variables.text(eMSDP_CLIENT_NAME), "CMUD");
    EXPECT_EQ(context.descriptor.pProtocol->variables.text(eMSDP_CLIENT_VERSION), "3.04");
}

TEST(ProtocolMxp, LineEndEndsAnAwaitedReplyWithNoClosingBracketAndIsDropped)
{
    ProtocolDescriptor context;
    context.descriptor.pProtocol->mxp_enabled = true;
    context.descriptor.pProtocol->reply_wait = mxp_reply_wait::awaiting_reply;
    char output[MAX_INPUT_LENGTH] = { '\0' };

    feed_protocol_input(&context.descriptor, "\033[1z<VERSION MXP=1.0\nlook\n", output);

    EXPECT_STREQ(output, "look\n") << "the reply's line end is dropped; later text is typed";
    EXPECT_EQ(context.read_output(), expected_mxp_announcement("1.0"));
    EXPECT_EQ(context.descriptor.pProtocol->read_mode, input_mode::text);
}

TEST(ProtocolMxp, ReplyLongerThanAThousandBytesSwallowsTheNextByteAndPassesTheRest)
{
    ProtocolDescriptor context;
    context.descriptor.pProtocol->mxp_enabled = true;
    char output[MAX_INPUT_LENGTH] = { '\0' };

    feed_protocol_input(&context.descriptor, "\033[1z" + std::string(1000, 'A') + "BC>", output);

    EXPECT_STREQ(output, "C>");
    EXPECT_EQ(context.read_output(), "");
}

TEST(ProtocolMxp, SendTagWrapsTagsUnderAThousandBytesInSecureLineEscapes)
{
    descriptor_data descriptor_without_protocol {};
    MXPSendTag(nullptr, "<B>");
    MXPSendTag(&descriptor_without_protocol, "<B>");

    ProtocolDescriptor context;
    context.descriptor.pProtocol->mxp_enabled = true;
    context.descriptor.pProtocol->variables.stored_number(eMSDP_MXP) = 1;

    MXPSendTag(&context.descriptor, nullptr);
    EXPECT_EQ(context.read_output(), "");

    const std::string longest_tag = "<" + std::string(997, 'B') + ">";
    MXPSendTag(&context.descriptor, longest_tag.c_str());
    EXPECT_EQ(context.read_output(), expected_mxp_tag(longest_tag));

    const std::string too_long_tag = "<" + std::string(998, 'B') + ">";
    MXPSendTag(&context.descriptor, too_long_tag.c_str());
    EXPECT_EQ(context.read_output(), "");
}

TEST(ProtocolMxp, SendTagWithoutMxpSendsNothingEvenAfterNegotiation)
{
    ProtocolDescriptor context;
    reply_to(context, telnet_sequence(WILL, TELOPT_TTYPE));

    MXPSendTag(&context.descriptor, "<VERSION>");

    EXPECT_EQ(context.read_output(), "");
}

TEST(ProtocolMxp, MxpAgreedAfterNegotiationStartsTheSecureLineAndAsksForTheVersion)
{
    ProtocolDescriptor context;
    reply_to(context, telnet_sequence(WILL, TELOPT_TTYPE));
    MXPSendTag(&context.descriptor, "<VERSION>");

    EXPECT_EQ(reply_to(context, telnet_sequence(WILL, TELOPT_MXP)), expected_mxp_start());
    EXPECT_TRUE(context.descriptor.pProtocol->mxp_enabled);
}

// The MXP link ProtocolOutput writes for "\t(north\t)" when it sends MXP.
constexpr std::string_view MXP_NORTH_LINK = "\033[1z<send>\033[7znorth\033[1z</send>\033[7z";

// Fix pin: #636 made agreeing to MXP ask once for the client's MXP version; before it, no
// <VERSION> request was ever sent.
TEST(ProtocolMxp, MxpAgreedSendsOneVersionRequest)
{
    ProtocolDescriptor context;

    EXPECT_EQ(reply_to(context, telnet_sequence(DO, TELOPT_MXP)),
        telnet_sequence(WILL, TELOPT_MXP) + expected_mxp_start());
    EXPECT_EQ(context.descriptor.pProtocol->reply_wait, mxp_reply_wait::awaiting_reply);

    EXPECT_EQ(reply_to(context, telnet_sequence(DO, TELOPT_MXP)), "")
        << "MXP agreed again while on must not ask again";
    EXPECT_EQ(reply_to(context, telnet_sequence(WILL, TELOPT_MXP)),
        telnet_sequence(DO, TELOPT_MXP))
        << "MXP agreed again while on must not ask again";
}

TEST(ProtocolMxp, MxpAgreedAgainAfterARefusalAsksAgain)
{
    ProtocolDescriptor context;
    reply_to(context, telnet_sequence(DO, TELOPT_MXP));
    reply_to(context, telnet_sequence(DONT, TELOPT_MXP));
    EXPECT_EQ(context.descriptor.pProtocol->reply_wait, mxp_reply_wait::none);

    EXPECT_EQ(reply_to(context, telnet_sequence(DO, TELOPT_MXP)),
        telnet_sequence(WILL, TELOPT_MXP) + expected_mxp_start());
}

// Fix pin: #636 made MXP sent only to a client that agreed to it; before it, MXP followed MSDP's
// MXP alone, which stayed on after the client switched MXP off.
TEST(ProtocolMxp, MxpIsNotSentAfterTheClientSwitchesItOff)
{
    ProtocolDescriptor context;
    reply_to(context, telnet_sequence(DO, TELOPT_MXP));
    reply_to(context, telnet_sequence(DONT, TELOPT_MXP));
    ASSERT_FALSE(context.descriptor.pProtocol->mxp_enabled);
    ASSERT_EQ(context.descriptor.pProtocol->variables.number(eMSDP_MXP), 1);

    EXPECT_EQ(ProtocolOutput(&context.descriptor, "\t(north\t)"), "north");
    EXPECT_EQ(ProtocolOutput(&context.descriptor, "a \t<b>bold"), "a bold");
    MXPSendTag(&context.descriptor, "<B>");
    EXPECT_EQ(context.read_output(), "");
}

// Fix pin: #636 made MXP sent only to a client that agreed to it; before it, a client setting MXP
// over MSDP was sent MXP without ever agreeing to it.
TEST(ProtocolMxp, MxpIsNotSentWhenTheClientSetsMxpOverMsdpWithoutAgreeingToIt)
{
    ProtocolDescriptor context;
    feed_msdp_command(&context.descriptor, "MXP", "1");
    context.read_output();
    ASSERT_FALSE(context.descriptor.pProtocol->mxp_enabled);
    ASSERT_EQ(context.descriptor.pProtocol->variables.number(eMSDP_MXP), 1);

    EXPECT_EQ(ProtocolOutput(&context.descriptor, "\t(north\t)"), "north");
    MXPSendTag(&context.descriptor, "<B>");
    EXPECT_EQ(context.read_output(), "");
}

TEST(ProtocolMxp, MxpIsSentWhileAgreedAndOnOverMsdp)
{
    ProtocolDescriptor context;
    reply_to(context, telnet_sequence(DO, TELOPT_MXP));

    EXPECT_EQ(ProtocolOutput(&context.descriptor, "\t(north\t)"), MXP_NORTH_LINK);

    feed_msdp_command(&context.descriptor, "MXP", "0");
    context.read_output();
    EXPECT_EQ(ProtocolOutput(&context.descriptor, "\t(north\t)"), "north");
    MXPSendTag(&context.descriptor, "<B>");
    EXPECT_EQ(context.read_output(), "");
}

// Mudlet's exact answer to <VERSION> (Mudlet's TMxpVersionTagHandler), a line end on each side.
constexpr std::string_view MUDLET_VERSION_REPLY
    = "\n\033[1z<VERSION MXP=1.0 CLIENT=Mudlet VERSION=4.19.1>\n";

// A client that agreed to MXP and was sent the <VERSION> request, with that output already read.
class MxpAgreedDescriptor : public ProtocolDescriptor {
public:
    MxpAgreedDescriptor()
        : ProtocolDescriptor(msdp_agreement::none)
    {
        descriptor.connected = CON_NME;
        char player_text[MAX_INPUT_LENGTH] = { '\0' };
        feed_protocol_input(&descriptor, telnet_sequence(DO, TELOPT_MXP), player_text);
        read_output();
    }
};

// Feeds input to context in two reads, split before byte split_at, and returns the player's text.
std::string typed_text_of_split_reads(
    ProtocolDescriptor& context, std::string_view input, std::size_t split_at)
{
    char output[MAX_INPUT_LENGTH] = { '\0' };
    const std::string first_read(input.substr(0, split_at));
    const std::string second_read(input.substr(split_at));
    feed_protocol_input(&context.descriptor, first_read, output);
    feed_protocol_input(&context.descriptor, second_read, output);
    return output;
}

// Expects context to have read Mudlet's reply: its name and version recorded and announced. The
// announcement must be all context wrote since its output was last read.
void expect_mudlet_reply_read(ProtocolDescriptor& context, std::string_view label)
{
    const protocol_t* protocol = context.descriptor.pProtocol;
    EXPECT_EQ(protocol->variables.text(eMSDP_CLIENT_NAME), "Mudlet") << label;
    EXPECT_EQ(protocol->variables.text(eMSDP_CLIENT_VERSION), "4.19.1") << label;
    EXPECT_EQ(protocol->mxp_version, "1.0") << label;
    EXPECT_EQ(context.read_output(), expected_mxp_announcement("1.0")) << label;
}

TEST(ProtocolMxp, MudletReplyAtTheNamePromptIsReadAndTypesNothing)
{
    MxpAgreedDescriptor context;
    char output[MAX_INPUT_LENGTH] = { '\0' };

    feed_protocol_input(&context.descriptor, std::string(MUDLET_VERSION_REPLY), output);

    EXPECT_STREQ(output, "") << "a blank line at the name prompt disconnects the player";
    expect_mudlet_reply_read(context, "one read");
}

TEST(ProtocolMxp, MudletReplySplitAtAnyByteTypesNothing)
{
    for (std::size_t split_at = 1; split_at < MUDLET_VERSION_REPLY.size(); ++split_at) {
        MxpAgreedDescriptor context;
        const std::string label = "split before byte " + std::to_string(split_at);

        EXPECT_EQ(typed_text_of_split_reads(context, MUDLET_VERSION_REPLY, split_at), "") << label;
        expect_mudlet_reply_read(context, label);
    }
}

TEST(ProtocolMxp, MudletReplyReadOneByteAtATimeTypesNothing)
{
    MxpAgreedDescriptor context;
    char output[MAX_INPUT_LENGTH] = { '\0' };

    for (const char reply_byte : MUDLET_VERSION_REPLY) {
        feed_protocol_input(&context.descriptor, std::string(1, reply_byte), output);
    }

    EXPECT_STREQ(output, "");
    expect_mudlet_reply_read(context, "one byte per read");
}

TEST(ProtocolMxp, ReplyWithCrLfOrNoLineEndsTypesNothingHoweverSplit)
{
    const std::string tag = "\033[1z<VERSION MXP=1.0 CLIENT=Mudlet VERSION=4.19.1>";
    const std::vector<std::string> replies = { "\r\n" + tag + "\r\n", tag, "\r" + tag + "\r" };

    for (const std::string& reply : replies) {
        for (std::size_t split_at = 0; split_at <= reply.size(); ++split_at) {
            MxpAgreedDescriptor context;
            const std::string label = "reply of " + std::to_string(reply.size())
                + " bytes split before byte " + std::to_string(split_at);

            EXPECT_EQ(typed_text_of_split_reads(context, reply, split_at), "") << label;
            expect_mudlet_reply_read(context, label);
        }
    }
}

TEST(ProtocolMxp, TypedLinesAroundTheReplyReachTheGameIntact)
{
    const std::string reply(MUDLET_VERSION_REPLY);
    const std::vector<std::string> inputs = { "look\n" + reply, reply + "look\n",
        "look\r\n" + reply + "say hi\r\n" };
    // A typed line's CR passes and the LF after it is dropped with the reply's line ends; the game
    // reads a CR alone as a line end.
    const std::vector<std::string> expected_typed_text
        = { "look\n", "look\n", "look\rsay hi\r\n" };

    for (std::size_t index = 0; index < inputs.size(); ++index) {
        MxpAgreedDescriptor one_read;
        char output[MAX_INPUT_LENGTH] = { '\0' };
        const std::string label = "input " + std::to_string(index);
        feed_protocol_input(&one_read.descriptor, inputs[index], output);
        EXPECT_EQ(std::string(output), expected_typed_text[index]) << label << " in one read";
        expect_mudlet_reply_read(one_read, label);

        for (std::size_t split_at = 1; split_at < inputs[index].size(); ++split_at) {
            MxpAgreedDescriptor split;
            EXPECT_EQ(typed_text_of_split_reads(split, inputs[index], split_at),
                expected_typed_text[index])
                << label << " split before byte " << split_at;
        }
    }
}

TEST(ProtocolMxp, BlankLineTypedAfterTheReplyAndAnotherLineReachesTheGame)
{
    MxpAgreedDescriptor context;
    char output[MAX_INPUT_LENGTH] = { '\0' };
    feed_protocol_input(&context.descriptor, std::string(MUDLET_VERSION_REPLY) + "Bob\n", output);
    ASSERT_STREQ(output, "Bob\n");

    output[0] = '\0';
    feed_protocol_input(&context.descriptor, "\n", output);

    EXPECT_STREQ(output, "\n");
    EXPECT_EQ(context.descriptor.pProtocol->reply_wait, mxp_reply_wait::none);
}

TEST(ProtocolMxp, BlankLineReachesTheGameWhenNoReplyIsAwaited)
{
    ProtocolDescriptor without_mxp;
    char output[MAX_INPUT_LENGTH] = { '\0' };
    feed_protocol_input(&without_mxp.descriptor, "\n", output);
    EXPECT_STREQ(output, "\n");

    ProtocolDescriptor refused_mxp;
    reply_to(refused_mxp, telnet_sequence(DO, TELOPT_MXP));
    reply_to(refused_mxp, telnet_sequence(DONT, TELOPT_MXP));
    output[0] = '\0';
    feed_protocol_input(&refused_mxp.descriptor, "\r\n", output);
    EXPECT_STREQ(output, "\r\n");
}

TEST(ProtocolMxp, BlankLinesAreDroppedOnlyUntilTheSecondTypedLineWhenNoReplyComes)
{
    MxpAgreedDescriptor context;
    char output[MAX_INPUT_LENGTH] = { '\0' };

    feed_protocol_input(&context.descriptor, "\n\nBob\n\npassword\n\n", output);

    EXPECT_STREQ(output, "Bob\npassword\n\n");
    EXPECT_EQ(context.read_output(), "");
    EXPECT_EQ(context.descriptor.pProtocol->variables.text(eMSDP_CLIENT_NAME), "Unknown");
}

TEST(ProtocolMxp, EnteringTheGameEndsTheWaitSoBlankLinesReachTheGame)
{
    MxpAgreedDescriptor context;
    ASSERT_EQ(context.descriptor.pProtocol->reply_wait, mxp_reply_wait::awaiting_reply);
    char output[MAX_INPUT_LENGTH] = { '\0' };

    MSDPNoteGameEntry(&context.descriptor);
    feed_protocol_input(&context.descriptor, "\n", output);

    EXPECT_STREQ(output, "\n") << "a blank line in the game interrupts a spell being cast";
    EXPECT_EQ(context.descriptor.pProtocol->reply_wait, mxp_reply_wait::none);
}

TEST(ProtocolMxp, UnrequestedReplyIsReadButLeavesTheLineEndsAfterItAlone)
{
    ProtocolDescriptor context;
    context.descriptor.pProtocol->mxp_enabled = true;
    ASSERT_EQ(context.descriptor.pProtocol->reply_wait, mxp_reply_wait::none);
    char output[MAX_INPUT_LENGTH] = { '\0' };

    feed_protocol_input(
        &context.descriptor, mxp_version_reply("MXP=1.0 CLIENT=Mudlet VERSION=4.19.1") + "\n", output);

    EXPECT_STREQ(output, "\n");
    EXPECT_EQ(context.descriptor.pProtocol->reply_wait, mxp_reply_wait::none);
    expect_mudlet_reply_read(context, "unrequested reply");
}

TEST(ProtocolMxp, LiteralFfTypedWhileTheReplyIsAwaitedStartsATypedLine)
{
    MxpAgreedDescriptor context;
    char output[MAX_INPUT_LENGTH] = { '\0' };

    feed_protocol_input(&context.descriptor, "\xff\xff\n", output);

    EXPECT_STREQ(output, "\xff\n") << "the line end after typed text reaches the game";
}

// The start of Mudlet's <VERSION> reply, up to where the tests below interrupt it.
constexpr std::string_view MUDLET_REPLY_START = "\033[1z<VERSION MXP=1.0";

TEST(ProtocolMxp, MxpSwitchedOffInsideAReplyAbandonsItAndStopsMxp)
{
    MxpAgreedDescriptor context;
    protocol_t* protocol = context.descriptor.pProtocol;
    char output[MAX_INPUT_LENGTH] = { '\0' };
    feed_protocol_input(&context.descriptor, std::string(MUDLET_REPLY_START), output);
    ASSERT_EQ(protocol->read_mode, input_mode::mxp_line_tag);

    feed_protocol_input(&context.descriptor, telnet_sequence(DONT, TELOPT_MXP), output);

    EXPECT_STREQ(output, "");
    EXPECT_EQ(context.read_output(), telnet_sequence(WONT, TELOPT_MXP));
    EXPECT_FALSE(protocol->mxp_enabled);
    EXPECT_EQ(protocol->read_mode, input_mode::text);
    EXPECT_EQ(protocol->mxp_tag_input, "");

    feed_protocol_input(&context.descriptor, " CLIENT=Mudlet>", output);

    EXPECT_STREQ(output, " CLIENT=Mudlet>") << "the rest of an abandoned reply is typed text";
    EXPECT_EQ(protocol->variables.text(eMSDP_CLIENT_NAME), "Unknown");
    EXPECT_EQ(ProtocolOutput(&context.descriptor, "\t(north\t)"), "north");
    MXPSendTag(&context.descriptor, "<B>");
    EXPECT_EQ(context.read_output(), "");
}

TEST(ProtocolMxp, WindowSizeInsideAReplyAbandonsItAndIsApplied)
{
    for (const int height : { 10, 13, 62 }) {
        MxpAgreedDescriptor context;
        protocol_t* protocol = context.descriptor.pProtocol;
        protocol->naws_enabled = true;
        char output[MAX_INPUT_LENGTH] = { '\0' };
        std::string window_size("\0\x50\0", 3);
        window_size.push_back(static_cast<char>(height));
        const std::string label = "height " + std::to_string(height);
        feed_protocol_input(&context.descriptor, std::string(MUDLET_REPLY_START), output);

        feed_protocol_input(&context.descriptor, naws_report(window_size), output);

        EXPECT_STREQ(output, "") << label;
        EXPECT_EQ(protocol->screen_width, 80) << label;
        EXPECT_EQ(protocol->screen_height, height) << label;
        EXPECT_EQ(protocol->read_mode, input_mode::text) << label;
        EXPECT_EQ(protocol->mxp_version, "Unknown") << "an abandoned reply is not read; " << label;
        EXPECT_EQ(context.read_output(), "") << label;
    }
}

TEST(ProtocolMxp, DoubledIacInsideAReplyIsPartOfItHoweverSplit)
{
    const std::string reply = "\033[1z<VERSION MXP=1.0 CLIENT=Mudlet\xff\xff VERSION=4.19.1>";
    const std::size_t first_iac = reply.find('\xff');
    MxpAgreedDescriptor partway;
    char output[MAX_INPUT_LENGTH] = { '\0' };
    feed_protocol_input(&partway.descriptor, reply.substr(0, first_iac + 2), output);
    EXPECT_EQ(partway.descriptor.pProtocol->mxp_tag_input, "<VERSION MXP=1.0 CLIENT=Mudlet\xff")
        << "IAC IAC is one 0xFF in the reply";

    for (const std::size_t split_at : { reply.size(), first_iac, first_iac + 1, first_iac + 2 }) {
        MxpAgreedDescriptor context;
        const std::string label = "split before byte " + std::to_string(split_at);

        EXPECT_EQ(typed_text_of_split_reads(context, reply, split_at), "") << label;
        EXPECT_EQ(context.descriptor.pProtocol->read_mode, input_mode::text) << label;
        expect_mudlet_reply_read(context, label);
    }
}

TEST(MSDPProtocol, SendReturnsWhetherItWroteAndFallsBackToAtcpForStrings)
{
    ProtocolDescriptor context;
    protocol_t* protocol = context.descriptor.pProtocol;
    MSDPSetString(&context.descriptor, eMSDP_CHARACTER_NAME, "Aragorn");
    MSDPSetNumber(&context.descriptor, eMSDP_HEALTH, 87);

    EXPECT_FALSE(MSDPSend(&context.descriptor, eMSDP_NONE));
    EXPECT_FALSE(MSDPSend(&context.descriptor, eMSDP_MAX));
    EXPECT_TRUE(MSDPSend(&context.descriptor, eMSDP_HEALTH));
    context.read_output();

    protocol->msdp_enabled = false;
    protocol->atcp_enabled = true;
    EXPECT_TRUE(MSDPSend(&context.descriptor, eMSDP_CHARACTER_NAME));
    EXPECT_EQ(context.read_output(), expected_atcp_pair("CHARACTER_NAME", "Aragorn"));

    protocol->atcp_enabled = false;
    EXPECT_FALSE(MSDPSend(&context.descriptor, eMSDP_CHARACTER_NAME));
    EXPECT_FALSE(MSDPSend(&context.descriptor, eMSDP_HEALTH));
    EXPECT_EQ(context.read_output(), "");
}

TEST(MSDPProtocol, SendLogsAndDropsAStringThatFillsTheBuffer)
{
    ScopedDescriptorList descriptor_list_scope;
    ProtocolDescriptor context;
    // The framing allowance MSDPSend's limit adds to the name and value lengths.
    constexpr std::size_t packet_overhead = 12;
    const std::string name = "CHARACTER_NAME";
    const std::string largest_value(MAX_VARIABLE_LENGTH - 1 - name.size() - packet_overhead, 'A');

    MSDPSetString(&context.descriptor, eMSDP_CHARACTER_NAME, largest_value.c_str());
    EXPECT_TRUE(MSDPSend(&context.descriptor, eMSDP_CHARACTER_NAME));
    EXPECT_EQ(context.read_output(), expected_msdp_pair(name, largest_value));

    const std::string one_too_long = largest_value + "A";
    MSDPSetString(&context.descriptor, eMSDP_CHARACTER_NAME, one_too_long.c_str());
    testing::internal::CaptureStderr();
    EXPECT_FALSE(MSDPSend(&context.descriptor, eMSDP_CHARACTER_NAME));
    const std::string logged = testing::internal::GetCapturedStderr();

    EXPECT_EQ(context.read_output(), "");
    EXPECT_NE(logged.find("MSDPSend: CHARACTER_NAME 4096 bytes (exceeds MAX_VARIABLE_LENGTH of 4096)."),
        std::string::npos)
        << logged;
}

TEST(MSDPProtocol, UpdateLogsAValueTooLongToSendOnceAndSendsItOnceItFits)
{
    ScopedDescriptorList descriptor_list_scope;
    ProtocolDescriptor context;
    protocol_t* protocol = context.descriptor.pProtocol;
    // The framing allowance MSDPSend's limit adds to the name and value lengths.
    constexpr std::size_t packet_overhead = 12;
    const std::string name = "CHARACTER_NAME";
    const std::string too_long_value(MAX_VARIABLE_LENGTH - name.size() - packet_overhead, 'A');
    enable_msdp_reports(protocol, { eMSDP_CHARACTER_NAME });
    MSDPSetString(&context.descriptor, eMSDP_CHARACTER_NAME, too_long_value.c_str());

    testing::internal::CaptureStderr();
    MSDPUpdate(&context.descriptor);
    const std::string first_pulse_log = testing::internal::GetCapturedStderr();
    testing::internal::CaptureStderr();
    MSDPUpdate(&context.descriptor);
    const std::string second_pulse_log = testing::internal::GetCapturedStderr();

    EXPECT_NE(first_pulse_log.find("MSDPSend: CHARACTER_NAME 4096 bytes"), std::string::npos)
        << first_pulse_log;
    EXPECT_EQ(second_pulse_log, "");
    EXPECT_FALSE(protocol->variables.is_dirty(eMSDP_CHARACTER_NAME));
    EXPECT_EQ(context.read_output(), "");

    const std::string other_too_long_value(too_long_value.size(), 'B');
    MSDPSetString(&context.descriptor, eMSDP_CHARACTER_NAME, other_too_long_value.c_str());
    testing::internal::CaptureStderr();
    MSDPFlush(&context.descriptor, eMSDP_CHARACTER_NAME);
    const std::string flush_log = testing::internal::GetCapturedStderr();

    EXPECT_NE(flush_log.find("MSDPSend: CHARACTER_NAME 4096 bytes"), std::string::npos)
        << flush_log;
    EXPECT_FALSE(protocol->variables.is_dirty(eMSDP_CHARACTER_NAME));

    MSDPSetString(&context.descriptor, eMSDP_CHARACTER_NAME, "Aragorn");
    MSDPUpdate(&context.descriptor);

    EXPECT_EQ(context.read_output(), expected_msdp_pair(name, "Aragorn"));
    EXPECT_FALSE(protocol->variables.is_dirty(eMSDP_CHARACTER_NAME));
}

TEST(MSDPProtocol, AFailedWriteKeepsTheVariableAndTheRestOfThePulseDirty)
{
    ScopedDescriptorList descriptor_list_scope;
    ProtocolDescriptor context;
    protocol_t* protocol = context.descriptor.pProtocol;
    // The reported variables, in the order MSDPUpdate sends them.
    const std::vector<variable_t> reported_variables
        = { eMSDP_HEALTH, eMSDP_MANA, eMSDP_MOVEMENT, eMSDP_ROOM_NAME };
    enable_msdp_reports(protocol, reported_variables);
    MSDPSetNumber(&context.descriptor, eMSDP_HEALTH, 45);
    MSDPSetNumber(&context.descriptor, eMSDP_MANA, 12);
    MSDPSetNumber(&context.descriptor, eMSDP_MOVEMENT, 80);
    // A value too long to send, which MSDPUpdate logs and marks clean if it goes on past the
    // failed write.
    const std::string too_long_room_name(MAX_VARIABLE_LENGTH, 'R');
    MSDPSetString(&context.descriptor, eMSDP_ROOM_NAME, too_long_room_name.c_str());
    context.set_send_buffer_full(true);

    EXPECT_FALSE(MSDPSend(&context.descriptor, eMSDP_HEALTH));
    MSDPFlush(&context.descriptor, eMSDP_HEALTH);
    EXPECT_TRUE(protocol->variables.is_dirty(eMSDP_HEALTH));

    testing::internal::CaptureStderr();
    MSDPUpdate(&context.descriptor);
    const std::string full_pulse_log = testing::internal::GetCapturedStderr();

    EXPECT_EQ(full_pulse_log, "");
    for (const variable_t variable : reported_variables) {
        EXPECT_TRUE(protocol->variables.is_dirty(variable)) << variable;
    }

    context.set_send_buffer_full(false);
    context.read_output();
    MSDPSetString(&context.descriptor, eMSDP_ROOM_NAME, "Bree");
    MSDPUpdate(&context.descriptor);

    EXPECT_EQ(context.read_output(),
        expected_msdp_pair("HEALTH", "45") + expected_msdp_pair("MANA", "12")
            + expected_msdp_pair("MOVEMENT", "80") + expected_msdp_pair("ROOM_NAME", "Bree"));
    for (const variable_t variable : reported_variables) {
        EXPECT_FALSE(protocol->variables.is_dirty(variable)) << variable;
    }
}

TEST(MSDPProtocol, SendPairAndListLogTheLengthOfAnOverlongName)
{
    ScopedDescriptorList descriptor_list_scope;
    ProtocolDescriptor context;
    const std::string long_name(MAX_VARIABLE_LENGTH - 6, 'V');

    testing::internal::CaptureStderr();
    MSDPSendPair(&context.descriptor, long_name.c_str(), "1");
    MSDPSendList(&context.descriptor, long_name.c_str(), "1");
    const std::string logged = testing::internal::GetCapturedStderr();

    EXPECT_EQ(context.read_output(), "");
    EXPECT_NE(logged.find("MSDPSendPair: Variable name has a length of 4090 bytes (too long with "
                          "its framing for MAX_VARIABLE_LENGTH of 4096)."),
        std::string::npos)
        << logged;
    EXPECT_NE(logged.find("MSDPSendList: Variable name has a length of 4090 bytes (too long with "
                          "its framing for MAX_VARIABLE_LENGTH of 4096)."),
        std::string::npos)
        << logged;
}

// The name reaches the log as it is, and each log entry is one line.
TEST(MSDPProtocol, SendPairLogsAnOverlongPairsNameWithItsPercentSigns)
{
    ScopedDescriptorList descriptor_list_scope;
    ProtocolDescriptor context;
    const std::string huge_value(MAX_VARIABLE_LENGTH, 'X');

    testing::internal::CaptureStderr();
    MSDPSendPair(&context.descriptor, "A%%B", huge_value.c_str());
    const std::string logged = testing::internal::GetCapturedStderr();

    EXPECT_NE(logged.find("MSDPSendPair: A%%B 4112 bytes (exceeds MAX_VARIABLE_LENGTH of 4096)."),
        std::string::npos)
        << logged;
    EXPECT_EQ(logged.find("\n\n"), std::string::npos) << logged;
}

TEST(MSDPProtocol, SendPairAndListSendNothingWithoutANameAValueOrAnOutOfBandProtocol)
{
    ProtocolDescriptor context;

    MSDPSendPair(&context.descriptor, nullptr, "1");
    MSDPSendPair(&context.descriptor, "HEALTH", nullptr);
    MSDPSendList(&context.descriptor, nullptr, "LIST");
    MSDPSendList(&context.descriptor, "COMMANDS", nullptr);
    EXPECT_EQ(context.read_output(), "");

    context.descriptor.pProtocol->msdp_enabled = false;
    MSDPSendPair(&context.descriptor, "HEALTH", "1");
    MSDPSendList(&context.descriptor, "COMMANDS", "LIST REPORT");
    EXPECT_EQ(context.read_output(), "");
}

TEST(MSDPProtocol, WriteMarksPendingOutOfBandDataAsWritten)
{
    ProtocolDescriptor context;

    MSDPSendPair(&context.descriptor, "HEALTH", "1");
    EXPECT_EQ(context.descriptor.pProtocol->write_oob, 0);

    context.descriptor.pProtocol->write_oob = 1;
    MSDPSendPair(&context.descriptor, "HEALTH", "2");
    EXPECT_EQ(context.descriptor.pProtocol->write_oob, 2);

    EXPECT_EQ(context.read_output(), expected_msdp_pair("HEALTH", "1") + expected_msdp_pair("HEALTH", "2"));
}

TEST(MSDPProtocol, MarkingServerVariablesDirtyLeavesClientSetAndGuiVariablesClean)
{
    msdp_variables_t variables;
    for (int variable_index = eMSDP_NONE + 1; variable_index < eMSDP_MAX; ++variable_index) {
        variables.mark_clean(static_cast<variable_t>(variable_index));
    }

    variables.mark_server_variables_dirty();

    EXPECT_TRUE(variables.is_dirty(eMSDP_CHARACTER_NAME));
    EXPECT_TRUE(variables.is_dirty(eMSDP_SERVER_ID));
    EXPECT_TRUE(variables.is_dirty(eMSDP_GROUP));
    EXPECT_FALSE(variables.is_dirty(eMSDP_CLIENT_NAME));
    EXPECT_FALSE(variables.is_dirty(eMSDP_SOUND));
    EXPECT_FALSE(variables.is_dirty(eMSDP_BUTTON_1));
}

TEST(MSDPProtocol, NumericConfigurableValueMaySkipLeadingSpacesButNotBeOnlySpaces)
{
    ProtocolDescriptor context;
    protocol_t* protocol = context.descriptor.pProtocol;

    feed_msdp_command(&context.descriptor, "ANSI_COLORS", "  0");
    EXPECT_EQ(protocol->variables.number(eMSDP_ANSI_COLORS), 0);

    feed_msdp_command(&context.descriptor, "ANSI_COLORS", "  1");
    EXPECT_EQ(protocol->variables.number(eMSDP_ANSI_COLORS), 1);

    feed_msdp_command(&context.descriptor, "ANSI_COLORS", "   ");
    EXPECT_EQ(protocol->variables.number(eMSDP_ANSI_COLORS), 1);
}

TEST(MSDPProtocol, UnknownSendUnreportResetAndListValuesChangeNothing)
{
    ProtocolDescriptor context;
    protocol_t* protocol = context.descriptor.pProtocol;
    enable_msdp_reports(protocol, { eMSDP_HEALTH });
    protocol->variables.mark_dirty(eMSDP_HEALTH);

    feed_msdp_command(&context.descriptor, "SEND", "NOT_A_VARIABLE");
    feed_msdp_command(&context.descriptor, "UNREPORT", "NOT_A_VARIABLE");
    feed_msdp_command(&context.descriptor, "RESET", "NOT_A_LIST");
    feed_msdp_command(&context.descriptor, "LIST", "NOT_A_LIST");

    EXPECT_EQ(context.read_output(), "");
    EXPECT_TRUE(protocol->variables.is_reported(eMSDP_HEALTH));
    EXPECT_TRUE(protocol->variables.is_dirty(eMSDP_HEALTH));
}

TEST(MSDPProtocol, SetStringIgnoresANullValueAMissingProtocolAndNumberVariables)
{
    descriptor_data descriptor_without_protocol {};
    MSDPSetString(nullptr, eMSDP_CHARACTER_NAME, "Aragorn");
    MSDPSetString(&descriptor_without_protocol, eMSDP_CHARACTER_NAME, "Aragorn");

    ProtocolDescriptor context;
    protocol_t* protocol = context.descriptor.pProtocol;
    protocol->variables.mark_clean(eMSDP_CHARACTER_NAME);
    protocol->variables.mark_clean(eMSDP_HEALTH);
    const char* missing_value = nullptr;

    MSDPSetString(&context.descriptor, eMSDP_CHARACTER_NAME, missing_value);
    MSDPSetString(&context.descriptor, eMSDP_HEALTH, "12");

    EXPECT_EQ(protocol->variables.text(eMSDP_CHARACTER_NAME), "");
    EXPECT_FALSE(protocol->variables.is_dirty(eMSDP_CHARACTER_NAME));
    EXPECT_TRUE(std::holds_alternative<int>(protocol->variables.value(eMSDP_HEALTH)));
    EXPECT_EQ(protocol->variables.number(eMSDP_HEALTH), 0);
    EXPECT_FALSE(protocol->variables.is_dirty(eMSDP_HEALTH));
}

TEST(MSDPProtocol, SetTableAndSetArrayIgnoreANullValue)
{
    ProtocolDescriptor context;
    protocol_t* protocol = context.descriptor.pProtocol;
    MSDPSetTable(&context.descriptor, eMSDP_ROOM, "\x01VNUM\x02"
                                                  "1101");
    MSDPSetArray(&context.descriptor, eMSDP_ROOM_EXITS, "\x02n");
    const std::string room_before = protocol->variables.text(eMSDP_ROOM);
    const std::string exits_before = protocol->variables.text(eMSDP_ROOM_EXITS);
    protocol->variables.mark_clean(eMSDP_ROOM);
    protocol->variables.mark_clean(eMSDP_ROOM_EXITS);
    const char* missing_value = nullptr;

    MSDPSetTable(&context.descriptor, eMSDP_ROOM, missing_value);
    MSDPSetArray(&context.descriptor, eMSDP_ROOM_EXITS, missing_value);

    EXPECT_EQ(protocol->variables.text(eMSDP_ROOM), room_before);
    EXPECT_FALSE(protocol->variables.is_dirty(eMSDP_ROOM));
    EXPECT_EQ(protocol->variables.text(eMSDP_ROOM_EXITS), exits_before);
    EXPECT_FALSE(protocol->variables.is_dirty(eMSDP_ROOM_EXITS));
}

// The size of a struct with no padding between its members: their sizes added, rounded up to the
// struct's alignment.
constexpr std::size_t unpadded_size(std::size_t members_size, std::size_t alignment)
{
    return (members_size + alignment - 1) / alignment * alignment;
}

TEST(ProtocolLayout, ProtocolHasNoPaddingBetweenFields)
{
    constexpr std::size_t members_size = sizeof(protocol_t::variables)
        + sizeof(protocol_t::mxp_version) + sizeof(protocol_t::mxp_tag_input)
        + sizeof(protocol_t::last_ttype)
        + sizeof(protocol_t::write_oob) + sizeof(protocol_t::pending_input_length)
        + sizeof(protocol_t::subnegotiation_input_length)
        + sizeof(protocol_t::discarded_input_length) + sizeof(protocol_t::xterm_256_support)
        + sizeof(protocol_t::screen_width) + sizeof(protocol_t::screen_height)
        + sizeof(protocol_t::room_sight_sent) + sizeof(protocol_t::in_game_updates)
        + sizeof(protocol_t::served_mode)
        + sizeof(protocol_t::option_states) + sizeof(protocol_t::read_mode)
        + sizeof(protocol_t::reply_wait)
        + sizeof(protocol_t::input_overflow_logged)
        + sizeof(protocol_t::negotiated) + sizeof(protocol_t::mxp_blocked)
        + sizeof(protocol_t::pending_input) + sizeof(protocol_t::subnegotiation_input)
        + sizeof(protocol_t::ttype_enabled) + sizeof(protocol_t::echo_enabled) + sizeof(protocol_t::naws_enabled)
        + sizeof(protocol_t::charset_enabled) + sizeof(protocol_t::msdp_enabled) + sizeof(protocol_t::mssp_enabled)
        + sizeof(protocol_t::atcp_enabled) + sizeof(protocol_t::msp_enabled) + sizeof(protocol_t::mxp_enabled)
        + sizeof(protocol_t::mccp_enabled) + sizeof(protocol_t::eor_enabled)
        + sizeof(protocol_t::sga_enabled) + sizeof(protocol_t::told_unreport_ignored)
        + sizeof(protocol_t::client_asked_for_data) + sizeof(protocol_t::told_nothing_asked)
        + sizeof(protocol_t::logged_command_limit);

    EXPECT_EQ(sizeof(protocol_t), unpadded_size(members_size, alignof(protocol_t)));
}

TEST(ProtocolLayout, VariableNameHasNoPaddingBetweenFields)
{
    constexpr std::size_t members_size = sizeof(variable_name_t::name)
        + sizeof(variable_name_t::default_text) + sizeof(variable_name_t::variable)
        + sizeof(variable_name_t::minimum) + sizeof(variable_name_t::maximum)
        + sizeof(variable_name_t::default_number) + sizeof(variable_name_t::is_string)
        + sizeof(variable_name_t::configurable) + sizeof(variable_name_t::write_once)
        + sizeof(variable_name_t::gui) + sizeof(variable_name_t::needs_no_character);

    EXPECT_EQ(sizeof(variable_name_t), unpadded_size(members_size, alignof(variable_name_t)));
}

TEST(ProtocolLayout, MsspEntryHasNoPaddingBetweenFields)
{
    constexpr std::size_t members_size = sizeof(MSSP_t::name) + sizeof(MSSP_t::value);

    EXPECT_EQ(sizeof(MSSP_t), unpadded_size(members_size, alignof(MSSP_t)));
}

} // namespace
