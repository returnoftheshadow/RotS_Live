/* ************************************************************************
 *   File: comm.h                                        Part of CircleMUD *
 *  Usage: header file: prototypes of public communication functions       *
 *                                                                         *
 *  All rights reserved.  See license.doc for complete information.        *
 *                                                                         *
 *  Copyright (C) 1993 by the Trustees of the Johns Hopkins University     *
 *  CircleMUD is based on DikuMUD, Copyright (C) 1990, 1991.               *
 ************************************************************************ */

#ifndef COMM_H
#define COMM_H

#include <array>
#include <cstddef>
#include <ctime>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <stdarg.h>

#include "platdef.h"
#include "utils.h" /* For the TRUE macro */

// Parsed command-line options for server startup (populated by parse_startup_options).
struct StartupOptions {
    // Listening TCP port (-p or trailing positional arg; defaults to DFLT_PORT).
    sh_int port;
    // Runtime data directory (-d; defaults to DFLT_DIR).
    std::string dir;
    // Mini-MUD boot mode (-m; implies no_rent_check).
    bool mini_mud;
    // New-MUD boot mode (-n; implies no_rent_check).
    bool new_mud;
    // Skip rent checks during boot (-q, -m, or -n).
    bool no_rent_check;
    // Restrict new connections at startup (-r).
    bool restrict_game;
    // Disable shop loading and special procedures (-s).
    bool no_specials;
    // Expect a 4-byte peer-IP proxy header on incoming connections (-x).
    bool has_proxy;
    // The seed given with --random-seed; empty when the server draws its own at boot.
    std::optional<unsigned int> random_seed;
};

// Sends messg to every descriptor in CON_PLYNG. No-op if messg is null.
void send_to_all(const char* messg);
// Sends messg to ch if connected and in CON_PLYNG. No-op if messg is null/empty or ch/desc is null.
void send_to_char(const char* messg, const struct char_data* ch);
// Sends message to the CON_PLYNG descriptor whose character has abs_number == character_id.
void send_to_char(const char* message, int character_id);
// Returns player.name for the CON_PLYNG character with abs_number == character_id, or nullptr.
const char* get_char_name(int character_id);
// Returns the CON_PLYNG character with abs_number == character_id, or NULL if not online.
struct char_data* get_character(int character_id);
// Sends messg to every CON_PLYNG descriptor except ch->desc.
// Bug: dereferences ch without checking for null.
void send_to_except(const char* messg, const struct char_data* ch);
// Sends messg to every character with a descriptor in world[room].
// Bug: indexes world[room] without checking room bounds.
void send_to_room(const char* messg, int room);
// Same as send_to_room, skipping ch.
void send_to_room_except(const char* messg, int room, const struct char_data* ch);
// Same as send_to_room, skipping ch1 and ch2.
void send_to_room_except_two(const char* messg, int room, const struct char_data* ch1, const struct char_data* ch2);
// Sends messg to awake, non-writing outdoor CON_PLYNG players (skipping DARK rooms for
// OUTDOORS_LIGHT). Bug: dereferences descriptor->character without checking for null.
void send_to_outdoor(const char* messg, int mode);
// Sends messg to awake, non-writing outdoor CON_PLYNG players in sector_type (0..12).
// Bug: dereferences descriptor->character without checking for null.
void send_to_sector(const char* messg, int sector_type);
// Legacy declaration with no definition in the current codebase.
void perform_to_all(char* messg, struct char_data* ch);
// Closes d's socket and clears snoop links. A CON_PLYNG character is saved and left link-dead
// (CON_LINKLS); any other character is freed. d is unlinked and freed unless it was left
// CON_LINKLS with drop_all false; when freed under a link-dead character, character->desc is
// left dangling for the caller to clear.
void close_socket(struct descriptor_data* d, int drop_all = TRUE);
// Moves descriptors whose fixed state_deadline has reached now to CON_CLOSE and scrubs
// forgot-password secret buffers.
void check_state_deadlines(time_t now);
// Interrupts ch's active delay by setting delay.wait_value = 0 and delay.subcmd = -1.
void break_spell(struct char_data* ch);
// Clears wait flags, zeroes delay counters, and removes wait_ch from waiting_list.
void abort_delay(char_data* wait_ch);
/* Ends <ch>'s delay and carries out what it was waiting for: the delayed command, or the rest of
 * the script DO_WAIT paused. A forced completion (delay.subcmd set to -1 first, as WAIT_STATE and
 * raw_kill do when they replace or end a delay) runs the command's interrupted branch, or the
 * rest of the paused script. Either can free ch; a caller that uses ch afterwards watches it with
 * a freed_watch. */
void complete_delay(struct char_data* ch);
/* Runs one pulse of the waiting list: every waiting character's delay goes down by one, and each
 * that runs out is completed (a paused script resumes, a delayed command runs). A character
 * freed while its delay completes is not touched again. */
void process_waiting_list();
// The capacity of mob_age_message's result, NUL included.
inline constexpr std::size_t MOB_AGE_MESSAGE_SIZE = 255;
// The "has been here for ..." line for victim, without a line break; empty (first byte NUL) for
// players and orc-friend pets, which show no age. A name too long for the buffer is cut short.
std::array<char, MOB_AGE_MESSAGE_SIZE> mob_age_message(const struct char_data* victim);
// The capacity of msdp_class_value's result, NUL included.
inline constexpr std::size_t MSDP_CLASS_VALUE_SIZE = 32;
// The MSDP CLASS value for character: the standard class's name when its profession points match
// one, otherwise its level in each profession at the level cap, as "27w 18r 12t 12m" (warrior,
// ranger, mystic, mage, by their creation-menu letters). Empty for a character without
// profession data.
std::array<char, MSDP_CLASS_VALUE_SIZE> msdp_class_value(const struct char_data& character);
// The capacity of msdp_server_time_value's result: "HH:MM" and its NUL.
inline constexpr std::size_t MSDP_SERVER_TIME_SIZE = 6;
// The MSDP SERVER_TIME value for clock_time: its 24-hour clock, as "HH:MM".
std::array<char, MSDP_SERVER_TIME_SIZE> msdp_server_time_value(const std::tm& clock_time);
// Pops or allocates a MAX_INPUT_LENGTH-byte txt_block, copying and truncating line if non-null.
struct txt_block* get_from_txt_block_pool(const char* line = 0);
// Returns a txt_block to txt_block_pool for reuse.
void put_to_txt_block_pool(struct txt_block*);

// Formats a printf-style message (up to 2046 chars) and sends it via send_to_char.
void vsend_to_char(const struct char_data* ch, const char* format, ...);

// Formats str with $-tokens (names, pronouns, objects, $C colors) and sends to recipients
// selected by type (TO_*), filtering by visibility, wakefulness, PLR_WRITING, and spam_only.
void act(const char* str, int hide_invisible, struct char_data* ch,
    const struct obj_data* obj, void* vict_obj, int type, char spam_only = FALSE);

// Recipient selectors for act().
inline constexpr int TO_ROOM = 0; // Everyone in the room except ch.
inline constexpr int TO_VICT = 1; // Only vict_obj (cast to char_data*).
inline constexpr int TO_NOTVICT = 2; // Everyone in the room except ch and vict_obj.
inline constexpr int TO_CHAR = 3; // Only ch.

// Writes the length bytes at text, which may include NUL bytes, to the socket desc. Returns 0 when
// all were written or desc is 0 or INVALID_SOCKET_HANDLE; -2 when the socket would block before
// any byte was written; and -1 for any other failure, including a block after some bytes were
// written.
int write_to_descriptor(SocketType desc, const char* text, std::size_t length);
// write_to_descriptor for the NUL-terminated text txt.
int write_to_descriptor(SocketType desc, const char* txt);
// Truncates txt in place at 255 bytes if longer and appends a pooled copy to queue.
void write_to_q(char* txt, struct txt_q* queue);
// Appends txt to d's output buffer, promoting to LARGE_BUFSIZE if needed or marking overflow.
void write_to_output(const char* txt, struct descriptor_data* d);
// Returns writable bytes left before write_to_output enters overflow (0 if already overflowed).
int output_space_left(const struct descriptor_data* d);
// Forces d into the overflow state for this pulse so "**OVERFLOW**" is shown on flush.
void output_mark_overflow(struct descriptor_data* d);
// Returns the count of "\n\r" bytes append_lines would add when wrapping text from column 0.
int wrap_added_length(const char* text);
// Starts paged output of str on d (no-op if d is null); copies str if keep_internal is nonzero,
// otherwise borrows str directly until paging finishes.
void page_string(struct descriptor_data* d, char* str, int keep_internal);
// Parses CLI startup options into *options. Returns false and sets *error_message (if non-null)
// on invalid flags or arguments.
bool parse_startup_options(int argc, char** argv, StartupOptions* options, std::string* error_message);

// A function that returns a fresh random seed each time it is called.
using RandomSeedSource = unsigned int();

// Seeds the random numbers behind number() and dice(): with requested_seed when it is set,
// otherwise with a seed from draw_fresh_seed. Logs the seed used, so the run's random numbers
// can be repeated by passing it to --random-seed.
void seed_random_numbers(
    std::optional<unsigned int> requested_seed, RandomSeedSource& draw_fresh_seed);

// Returns a seed taken from the system clock, which differs from one boot to the next.
unsigned int draw_clock_seed();

// Reads a random seed: decimal digits only, from 0 to the largest unsigned int. On failure it
// leaves out_seed unchanged and, when out_error_message is not null, says why.
bool parse_random_seed_value(std::string_view text, unsigned int& out_seed, std::string* out_error_message);

// Prints a backtrace of up to ten stack frames to stderr and exits with status 1; installed for
// SIGSEGV.
void sigsegv_handler(int sig);

struct GameRunSettings;

// Opens the listening socket on settings.port, boots the world, runs the game loop until
// shutdown and closes the sockets; exits with status 52 instead of returning when a reboot was
// requested. GameRunSettings states what each setting does.
void run_the_game(GameRunSettings settings);

// 1 when connections arrive through the proxy server, set from the -x option at start-up.
extern int has_proxy;

// 1 when shops are not loaded and special routines are neither assigned nor run, set from the
// -s option at start-up.
extern int no_specials;

// The command log, last_cmds in the data directory; opened by main() before the game runs.
extern FILE* fpCommand;

// Trims one blank from each end of a prompt built in <prompt>: returns where the prompt to send
// starts, one past a leading blank, and cuts off a trailing blank. An empty prompt is returned as
// it is; no byte before <prompt> is read or written. A null <prompt> is logged and gives null.
char* trim_prompt_blanks(char* prompt);

/* #define SEND_TO_Q(messg, desc)  write_to_q((messg), &(desc)->output) */
#define SEND_TO_Q(messg, desc) write_to_output((messg), desc)

#define USING_SMALL(d) ((d)->output == (d)->small_outbuf)
#define USING_LARGE(d) (!USING_SMALL(d))

// Special-procedure pointer type and lookup tables (implemented in spec_ass.cpp).
typedef int (*special_func_ptr)(char_data* host, char_data* character, int cmd, char* argument, int call_flag, waiting_type* wait_list);
// Maps a mob special-program number to its procedure as void*, or 0 if unknown.
void* virt_program_number(int number);

// Typed equivalent of virt_program_number; returns 0 if number is unknown.
special_func_ptr get_special_function(int number);

#endif /* COMM_H */
