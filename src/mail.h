/* ************************************************************************
 *   File: mail.h                                        Part of CircleMUD *
 *  Usage: header file for mail system                                     *
 *                                                                         *
 *  All rights reserved.  See license.doc for complete information.        *
 *                                                                         *
 *  Copyright (C) 1993 by the Trustees of the Johns Hopkins University     *
 *  CircleMUD is based on DikuMUD, Copyright (C) 1990, 1991.               *
 ************************************************************************ */

#ifndef MAIL_H
#define MAIL_H

#include <cstddef>

// Block-allocated MUD mail system (originally by Jeremy Elson).

// Interpreter command numbers handled by the postmaster spec_proc.

inline constexpr int CMD_CHECK = 153;
inline constexpr int CMD_RECEIVE = 154;
inline constexpr int CMD_MAIL = 155;

/* minimum level a player must be to send mail	*/
inline constexpr int MIN_MAIL_LEVEL = 10;

/* # of gold coins required to send mail	*/
inline constexpr int STAMP_PRICE = 200;

/* Maximum size of mail in bytes (arbitrary)	*/
inline constexpr int MAX_MAIL_SIZE = 4000;

/* Max size of player names			*/
inline constexpr int NAME_SIZE = 15;

// Allocation block size in bytes for the mail file.
// Must remain large enough that HEADER_BLOCK_DATASIZE > 0.
inline constexpr int BLOCK_SIZE = 100;

// Scans MAIL_FILE at boot to build the in-memory mail index and free-block list.
// Creates an empty file if missing. Returns 1 on success, or 0 if file length is not a multiple
// of BLOCK_SIZE.
int scan_file(void);

// Returns 1 if recipient (case-insensitive) has at least one queued message, or 0 otherwise.
int has_mail(const char* recipient);

// Splits message_pointer into BLOCK_SIZE chunks, writes them to MAIL_FILE (reusing free_list
// blocks before growing the file), and indexes the message in mail_index.
// No-op if message_pointer is null or any string is empty.
void store_mail(char* to, const char* from, char* message_pointer);

// Retrieves the oldest queued message for recipient, marks its blocks deleted, and returns a
// heap-allocated formatted string (caller frees) or nullptr on error.
// Stale: never defined; the 3-parameter read_delete in mail.cpp is not declared in this header.
char* read_delete(char* recipient, char* recipient_formatted);

inline constexpr std::size_t INT_SIZE = sizeof(int);
inline constexpr std::size_t CHAR_SIZE = sizeof(char);
inline constexpr std::size_t LONG_SIZE = sizeof(long);

// Text payload capacity of a header block (excluding the NUL terminator).
inline constexpr std::size_t HEADER_BLOCK_DATASIZE =
    (BLOCK_SIZE - 1 - ((CHAR_SIZE * (NAME_SIZE + 1) * 2) + (3 * LONG_SIZE)));

// Text payload capacity of a continuation data block (excluding the NUL terminator).
inline constexpr std::size_t DATA_BLOCK_DATASIZE = (BLOCK_SIZE - LONG_SIZE - 1);

// Sentinel values stored in block_type / next_block fields (non-negative values are byte offsets).
inline constexpr int HEADER_BLOCK = -1; // First block of a stored message.
inline constexpr int LAST_BLOCK = -2; // Marks the final block in a message chain.
inline constexpr int DELETED_BLOCK = -3; // Reclaimed block available on the free list.

// First BLOCK_SIZE on-disk record of a mail message; block_type is HEADER_BLOCK when active
// (kept separate from next_block so scan_file() can distinguish header blocks from data blocks).
struct header_block_type_d {
    long block_type; // HEADER_BLOCK when active, DELETED_BLOCK when freed.
    long next_block; // Byte offset of the first continuation block, or LAST_BLOCK.
    char from[NAME_SIZE + 1]; // Sender name (NUL-terminated).
    char to[NAME_SIZE + 1]; // Lowercased recipient name (NUL-terminated).
    long mail_time; // Unix timestamp when the message was stored.
    char txt[HEADER_BLOCK_DATASIZE + 1]; // Leading chunk of the message body.
};

// Continuation BLOCK_SIZE on-disk record linked from a header or prior data block.
struct data_block_type_d {
    long block_type; // Next block byte offset (>= 0), LAST_BLOCK, or DELETED_BLOCK.
    char txt[DATA_BLOCK_DATASIZE + 1]; // Continuation chunk of the message body.
};

typedef struct header_block_type_d header_block_type;
typedef struct data_block_type_d data_block_type;

// Singly linked list node holding a byte offset into MAIL_FILE (used for free_list and per-user
// message queues).
struct position_list_type_d {
    long position; // Byte offset of a BLOCK_SIZE record in MAIL_FILE.
    struct position_list_type_d* next; // Next offset node, or nullptr.
};

typedef struct position_list_type_d position_list_type;

// In-memory index node mapping a lowercased recipient name to their queued header-block offsets.
struct mail_index_type_d {
    char recipient[NAME_SIZE + 1]; // Lowercased recipient name.
    position_list_type* list_start; // Stack of header-block offsets (newest at head).
    struct mail_index_type_d* next; // Next recipient entry in mail_index, or nullptr.
};

typedef struct mail_index_type_d mail_index_type;

#endif /* MAIL_H */
