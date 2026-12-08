/* ************************************************************************
 *   File: boards.h                                      Part of CircleMUD *
 *  Usage: header file for bulletin boards                                 *
 *                                                                         *
 *  All rights reserved.  See license.doc for complete information.        *
 *                                                                         *
 *  Copyright (C) 1993 by the Trustees of the Johns Hopkins University     *
 *  CircleMUD is based on DikuMUD, Copyright (C) 1990, 1991.               *
 ************************************************************************ */

#ifndef BOARDS_H
#define BOARDS_H

#include "platdef.h" /* For byte typedefs */
#include <stdio.h> /* FILE, for write_board_message_html */

// Exact number of standard boards in board_info[].
inline constexpr int NUM_OF_BOARDS = 24;
// #define NUM_OF_BOARDS      (board_info_type::num_of_boards)
// Per-board message capacity limits.
inline constexpr int MAX_BOARD_MESSAGES = 100;
inline constexpr int MAX_BIG_BOARD_MESSAGES = 500;
inline constexpr int MAX_MAIL_MESSAGES = 1000;
// Legacy message length cap (unused by current board storage).
inline constexpr int MAX_MESSAGE_LENGTH = 4096;

// Directories for binary board files (*.boa) and exported HTML files.
inline constexpr char BOARD_DIR[] = "boards";
inline constexpr char BOARD_HTML_DIR[] = "boards";

// Total slots in the shared global message body pool (msg_storage[]).
inline constexpr int INDEX_SIZE = (((NUM_OF_BOARDS - 2) * MAX_BOARD_MESSAGES) + (2 * MAX_BIG_BOARD_MESSAGES) + MAX_MAIL_MESSAGES + 5);

// Metadata for a single post stored on a board or mail board.
struct board_msginfo {
    // Index in the shared msg_storage[] pool; 0 in never-used (zero-filled) entries, -1 after
    // reset_board() or a failed find_slot().
    int slot_num;
    int msg_num; // Monotonic post number (or recipient player idnum on mail_info_type).
    char* heading; // Heap-allocated formatted heading string (owned by the board).
    int level; // Level of the posting character.
    int post_time; // Unix timestamp when the post was created.
    int heading_len; // Serialized byte length of heading including NUL.
    int message_len; // Serialized byte length of body including NUL.
};

// Runtime state and operations for a bulletin board object and its backing file.
struct board_info_type {
    static byte num_of_boards; // Board constructor count (off by 1: mail_info_type bumps twice).
    byte lnum; // Local board index (0..N), used to index ch->specials.board_point[].
    long vnum; // Object virtual number of this board (0 for virtual boards like mail).
    int read_lvl; // Minimum character level required to list or read posts.
    int write_lvl; // Minimum character level required to post a message.
    int remove_lvl; // Configured minimum level to remove posts (not checked by remove_msg).
    char short_name[50]; // Base filename without directory or extension (also used for HTML).
    char filename[50]; // Relative path to the binary board file ("boards/<short_name>.boa").
    char title[50]; // Human-readable board title written to HTML exports.
    int rnum; // Object real number, or -1 if vnum is 0 or not loaded.

    int last_message; // Highest sequential msg_num assigned on this board.
    int num_of_msgs; // Number of active posts currently stored in msg_index[].
    int max_of_msgs; // Allocated capacity of msg_index[].
    byte tmp_allflag; // Transient flag read by approve_msg(): non-zero includes already-read posts.
    byte is_changed; // Non-zero when posts have been added and the board needs flush/save.

    struct board_msginfo* msg_index; // Heap-allocated array of max_of_msgs post headers.

    // Starts interactive composition of a new post with headline arg.
    // Assigns msg_num to num if num > 0, otherwise increments last_message.
    virtual void write_message(struct char_data* ch, char* arg, int num = 0);

    // Displays the board header and list of approved posts to ch.
    // Returns 1 if the board command was handled, 0 if ch has no descriptor or arg does not
    // target "board"/"bulletin".
    virtual int show_board(struct char_data* ch, char* arg, int allflag);

    // Searches msg_index for post number msg.
    // When softflag is 0, requires an exact match; when non-zero, finds the first post >= msg.
    // Returns a 1-based index into msg_index, or -1 if not found.
    virtual int select_msg(int msg, int softflag = 0);

    // Displays a single post selected by number, "next", or "last".
    // When nextflag is non-zero, advances ch's last-read cursor (MSG_CURMSG).
    // Returns 1 on display or error message, -1 if no matching post exists, or 0 on bad input.
    virtual int display_msg(struct char_data* ch, char* arg, int nextflag);

    // Deletes the post numbered in arg if ch is its author or at least LEVEL_AREAGOD.
    // Returns 1 if handled (including permission/not-found messages), or 0 if arg is not a
    // positive number.
    int remove_msg(struct char_data* ch, char* arg);

    // Returns the number of posts on this board approved for ch beyond cur_num.
    int count_msg(char_data* ch, int cur_num);

    // Removes posts whose message body slot is still empty (e.g. aborted writes).
    void flush_board();

    // Persists the board binary file and HTML index/body exports, or unlinks the binary file
    // when num_of_msgs is 0.
    void save_board();

    // Loads posts from filename into msg_index and msg_storage; resets the board if corrupt.
    void load_board();

    // Releases all headers and message slots for this board, zeroes msg_index, and unlinks
    // filename.
    void reset_board();

    // Gets or sets msg_index[i].msg_num.
    virtual int msg_msgnum(int i) { return msg_index[i].msg_num; }
    virtual void msg_msgnum(int i, int j) { msg_index[i].msg_num = j; }

    // Checks whether ch may see msg given cursor cur_num and writes its display number to *num.
    // Returns 1 if approved, 0 otherwise. Hides "IMM"-prefixed posts from mortals.
    virtual int approve_msg(char_data* ch, board_msginfo* msg, int cur_num, int* num);

    // Creates a board backed by "boards/<file>.boa" and loads any existing posts from disk.
    board_info_type(int objnum, int l_read, int l_write, int l_rem,
        int max_msg, const char* file, const char* titlename);

    // Default constructor, used only implicitly as mail_info_type's base (which leaks this
    // 1-slot msg_index and increments num_of_boards a second time).
    board_info_type();
};

// Virtual board subclass storing per-recipient mail entries keyed by player idnum.
struct mail_info_type : board_info_type {
    int number; // Unused board-specific identifier.

    // Parses one or more recipient names before ':' in arg, creates an index entry per recipient
    // sharing one msg_storage slot, and starts interactive message editing.
    virtual void write_message(struct char_data* ch, char* arg, int num = 0);

    // Returns 1 if msg belongs to ch (matching idnum, or ch->specials2.idnum < 0 for system
    // flushes) and increments *num to the 1-based display index for ch.
    virtual int approve_msg(char_data* ch, board_msginfo* msg, int cur_num, int* num);

    // Constructs the mail board and loads existing entries from "boards/<file>.boa".
    mail_info_type(int objnum, int l_read, int l_write, int l_rem,
        int max_msg, const char* file, const char* titlename);
};
#define VNUM (vnum)
#define READ_LVL (read_lvl)
#define WRITE_LVL (write_lvl)
#define REMOVE_LVL (remove_lvl)
#define FILENAME (filename)
#define RNUM (rnum)

#define G_VNUM(i) ((i)->vnum)
#define G_READ_LVL(i) ((i)->read_lvl)
#define G_WRITE_LVL(i) ((i)->write_lvl)
#define G_REMOVE_LVL(i) ((i)->remove_lvl)
#define G_FILENAME(i) ((i)->filename)
#define G_RNUM(i) ((i)->rnum)

#define NEW_MSG_INDEX (msg_index[num_of_msgs])
#define MSG_HEADING(j) (msg_index[j].heading)
#define MSG_SLOTNUM(j) (msg_index[j].slot_num)
#define MSG_POSTTIME(j) (msg_index[j].post_time)
#define MSG_LEVEL(j) (msg_index[j].level)
#define MSG_CURMSG(ch) (ch->specials.board_point[lnum])

/* One message body for the web export: '\n' becomes "<br>", '\r' is dropped. */
void write_board_message_html(FILE* ht_fl, const char* text, int len);

#endif /* BOARDS_H */
