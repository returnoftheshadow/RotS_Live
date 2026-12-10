/* ************************************************************************
 *   File: mail.c                                        Part of CircleMUD *
 *  Usage: Internal funcs and player spec-procs of mud-mail system         *
 *                                                                         *
 *  All rights reserved.  See license.doc for complete information.        *
 *                                                                         *
 *  Copyright (C) 1993 by the Trustees of the Johns Hopkins University     *
 *  CircleMUD is based on DikuMUD, Copyright (C) 1990, 1991.               *
 ************************************************************************ */

// Block-allocated MUD mail storage and postmaster spec_proc (adapted from CircleMUD v3 beta by
// Jeremy Elson).
// History: history/mail.md#mail-system-installation-and-origin

#include "platdef.h"
#include <assert.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "ascii.h"
#include "comm.h"
#include "db.h"
#include "handler.h"
#include "interpre.h"
#include "mail.h"
#include "object_text.h"
#include "structs.h"
#include "utils.h"

#include <utility>

void postmaster_send_mail(struct char_data* ch, int cmd, const char* arg, char_data* host);
void postmaster_check_mail(struct char_data* ch, int cmd, const char* arg, char_data* host);
void postmaster_receive_mail(struct char_data* ch, int cmd, const char* arg, char_data* host);

extern struct room_data* world;
extern struct index_data* mob_index;
extern struct obj_data* object_list;
extern int no_mail;
int find_name(const char* name);
int _parse_name(const char* arg, char* name);

mail_index_type* mail_index = 0; /* list of recs in the mail file  */
position_list_type* free_list = 0; /* list of free positions in file */
long file_end_pos = 0; /* length of file */

// Pushes a freed block byte offset onto the front of free_list.
void push_free_list(long pos)
{
    position_list_type* new_pos;

    new_pos = (position_list_type*)malloc(sizeof(position_list_type));
    new_pos->position = pos;
    new_pos->next = free_list;
    free_list = new_pos;
}

// Pops and returns a reusable block offset from free_list, or file_end_pos if empty.
long pop_free_list(void)
{
    position_list_type* old_pos;
    long return_value;

    if ((old_pos = free_list) != 0) {
        return_value = free_list->position;
        free_list = old_pos->next;
        RELEASE(old_pos);
        return return_value;
    } else
        return file_end_pos;
}

// Looks up searchee (case-insensitive) in mail_index, returning its entry or nullptr.
mail_index_type*
find_char_in_index(const char* searchee)
{
    mail_index_type* temp_rec;

    if (!*searchee) {
        log("SYSERR: Mail system -- non fatal error #1.");
        return 0;
    }

    for (temp_rec = mail_index;
         (temp_rec && str_cmp(temp_rec->recipient, searchee));
         temp_rec = temp_rec->next)
        ;

    return temp_rec;
}

// Writes size bytes from buf to MAIL_FILE at block-aligned offset filepos and updates file_end_pos.
// Bug: does not check fopen() for NULL, and returns without closing mail_file if
// filepos % BLOCK_SIZE != 0.
void write_to_file(const void* buf, int size, long filepos)
{
    FILE* mail_file;

    mail_file = fopen(MAIL_FILE, "r+b");

    if (filepos % BLOCK_SIZE) {
        log("SYSERR: Mail system -- fatal error #2!!!");
        no_mail = 1;
        return;
    }

    fseek(mail_file, filepos, SEEK_SET);
    fwrite(buf, size, 1, mail_file);

    /* find end of file */
    fseek(mail_file, 0L, SEEK_END);
    file_end_pos = ftell(mail_file);
    fclose(mail_file);
    return;
}

// Reads size bytes from MAIL_FILE at block-aligned offset filepos into buf.
// Bug: does not check fopen() for NULL, and returns without closing mail_file if
// filepos % BLOCK_SIZE != 0.
void read_from_file(void* buf, int size, long filepos)
{
    FILE* mail_file;

    mail_file = fopen(MAIL_FILE, "r+b");

    if (filepos % BLOCK_SIZE) {
        log("SYSERR: Mail system -- fatal error #3!!!");
        no_mail = 1;
        return;
    }

    fseek(mail_file, filepos, SEEK_SET);
    fread(buf, size, 1, mail_file);
    fclose(mail_file);
    return;
}

// Inserts header-block offset pos into the in-memory mail_index for raw_name_to_index.
// Bug: copies raw_name_to_index into name_to_index[100] without bounds checking, then writes
// new_index->recipient[strlen(name_to_index)] = '\0' after strncpy(..., NAME_SIZE), writing out
// of bounds when strlen(name_to_index) > NAME_SIZE.
void index_mail(char* raw_name_to_index, long pos)
{
    mail_index_type* new_index;
    position_list_type* new_position;
    char name_to_index[100]; /* I'm paranoid.  so sue me. */
    char* src;
    int i;

    if (!raw_name_to_index || !*raw_name_to_index) {
        log("SYSERR: Mail system -- non-fatal error #4.");
        return;
    }

    for (src = raw_name_to_index, i = 0; *src;)
        name_to_index[i++] = ascii::to_lower(*src++);
    name_to_index[i] = 0;

    if (!(new_index = find_char_in_index(name_to_index))) {
        /* name not already in index.. add it */
        new_index = (mail_index_type*)malloc(sizeof(mail_index_type));
        strncpy(new_index->recipient, name_to_index, NAME_SIZE);
        new_index->recipient[strlen(name_to_index)] = '\0';
        new_index->list_start = 0;

        /* add to front of list */
        new_index->next = mail_index;
        mail_index = new_index;
    }

    /* now, add this position to front of position list */
    new_position = (position_list_type*)malloc(sizeof(position_list_type));
    new_position->position = pos;
    new_position->next = new_index->list_start;
    new_index->list_start = new_position;
}

// Scans MAIL_FILE at boot, indexing HEADER_BLOCK entries and pushing DELETED_BLOCK offsets.
// Bug: calls fclose(mail_file) without checking fopen(MAIL_FILE, "w") for NULL when creating
// a missing mail file.
int scan_file(void)
{
    FILE* mail_file;
    header_block_type next_block;
    int total_messages = 0, block_num = 0;
    char buf[100];

    if (!(mail_file = fopen(MAIL_FILE, "r"))) {
        log("Mail file non-existant... creating new file.");
        mail_file = fopen(MAIL_FILE, "w");
        fclose(mail_file);
        return 1;
    }

    while (fread(&next_block, sizeof(header_block_type), 1, mail_file)) {
        if (next_block.block_type == HEADER_BLOCK) {

            index_mail(next_block.to, block_num * BLOCK_SIZE);
            total_messages++;
        } else if (next_block.block_type == DELETED_BLOCK)
            push_free_list(block_num * BLOCK_SIZE);
        block_num++;
    }

    file_end_pos = ftell(mail_file);
    fclose(mail_file);
    sprintf(buf, "   %ld bytes read.", file_end_pos);
    log(buf);
    if (file_end_pos % BLOCK_SIZE) {
        log("SYSERR: Error booting mail system -- Mail file corrupt!");
        log("SYSERR: Mail disabled!");
        return 0;
    }
    sprintf(buf, "   Mail file read -- %d messages.", total_messages);
    log(buf);
    return 1;
} /* end of scan_file */

// Returns 1 if recipient has mail in mail_index, 0 otherwise.
int has_mail(const char* recipient)
{
    if (find_char_in_index(recipient))
        return 1;
    return 0;
}

// Persists a message across one header block and zero or more chained data blocks in MAIL_FILE.
// History: history/mail.md#store-mail-original-note
void store_mail(char* to, const char* from, char* message_pointer)
{
    header_block_type header;
    data_block_type data;
    long last_address, target_address;
    char* msg_txt = message_pointer;
    char* tmp;
    int bytes_written = 0;
    int total_length = 0;

    if (!message_pointer) // sender probably aborted
        return;

    total_length = strlen(message_pointer);
    assert(sizeof(header_block_type) == sizeof(data_block_type));
    assert(sizeof(header_block_type) == BLOCK_SIZE);

    if (!*from || !*to || !*message_pointer) {
        log("SYSERR: Mail system -- non-fatal error #5.");
        return;
    }
    memset(&header, 0, sizeof(header)); /* clear the record */
    header.block_type = HEADER_BLOCK;
    header.next_block = LAST_BLOCK;
    strncpy(header.txt, msg_txt, HEADER_BLOCK_DATASIZE);
    strncpy(header.from, from, NAME_SIZE);
    strncpy(header.to, to, NAME_SIZE);
    for (tmp = header.to; *tmp; tmp++)
        *tmp = ascii::to_lower(*tmp);
    header.mail_time = time(0);
    header.txt[HEADER_BLOCK_DATASIZE] = header.from[NAME_SIZE] = header.to[NAME_SIZE] = '\0';

    target_address = pop_free_list(); /* find next free block */
    index_mail(to, target_address); /* add it to mail index in memory */
    write_to_file(&header, BLOCK_SIZE, target_address);

    if (strlen(msg_txt) <= HEADER_BLOCK_DATASIZE)
        return; /* that was the whole message */

    bytes_written = HEADER_BLOCK_DATASIZE;
    msg_txt += HEADER_BLOCK_DATASIZE; /* move pointer to next bit of text */

    /* find the next block address, then rewrite the header
           to reflect where the next block is.	*/
    last_address = target_address;
    target_address = pop_free_list();
    header.next_block = target_address;
    write_to_file(&header, BLOCK_SIZE, last_address);

    /* now write the current data block */
    memset(&data, 0, sizeof(data)); /* clear the record */
    data.block_type = LAST_BLOCK;
    strncpy(data.txt, msg_txt, DATA_BLOCK_DATASIZE);
    data.txt[DATA_BLOCK_DATASIZE] = '\0';
    write_to_file(&data, BLOCK_SIZE, target_address);
    bytes_written += strlen(data.txt);
    msg_txt += strlen(data.txt);

    // Chain additional data blocks as needed: each block's block_type holds either the byte
    // offset of the next block (>= 0) or LAST_BLOCK (-2) for the final chunk.
    // History: history/mail.md#store-mail-block-chaining-design

    while (bytes_written < total_length) {
        last_address = target_address;
        target_address = pop_free_list();

        /* rewrite the previous block to link it to the next */
        data.block_type = target_address;
        write_to_file(&data, BLOCK_SIZE, last_address);

        /* now write the next block, assuming it's the last.  */
        data.block_type = LAST_BLOCK;
        strncpy(data.txt, msg_txt, DATA_BLOCK_DATASIZE);
        data.txt[DATA_BLOCK_DATASIZE] = '\0';
        write_to_file(&data, BLOCK_SIZE, target_address);

        bytes_written += strlen(data.txt);
        msg_txt += strlen(data.txt);
    }
} /* store mail */

// Pops the oldest message for recipient from mail_index and MAIL_FILE, marking its blocks
// DELETED_BLOCK, and returns a malloc'd formatted letter (using recipient_formatted and a
// good/evil banner chosen by is_good) or nullptr on error. Note: mail.h declares an unused
// 2-parameter overload instead of this 3-parameter definition.
// History: history/mail.md#read-delete-original-note
char* read_delete(const char* recipient, const char* recipient_formatted, int is_good)
{
    header_block_type header;
    data_block_type data;
    mail_index_type *mail_pointer, *prev_mail;
    position_list_type* position_pointer;
    long mail_address, following_block;
    char *message, *tmstr, buf[200];
    size_t string_size;

    if (!*recipient || !*recipient_formatted) {
        log("SYSERR: Mail system -- non-fatal error #6.");
        return 0;
    }
    if (!(mail_pointer = find_char_in_index(recipient))) {
        log("SYSERR: Mail system -- post office spec_proc error?  Error #7.");
        return 0;
    }
    if (!(position_pointer = mail_pointer->list_start)) {
        log("SYSERR: Mail system -- non-fatal error #8.");
        return 0;
    }

    if (!(position_pointer->next)) /* just 1 entry in list. */ {
        mail_address = position_pointer->position;
        RELEASE(position_pointer);

        /* now free up the actual name entry */
        if (mail_index == mail_pointer) { /* name is 1st in list */
            mail_index = mail_pointer->next;
            RELEASE(mail_pointer);
        } else {
            /* find entry before the one we're going to del */
            for (prev_mail = mail_index;
                 prev_mail->next != mail_pointer;
                 prev_mail = prev_mail->next)
                ;

            prev_mail->next = mail_pointer->next;
            RELEASE(mail_pointer);
        }
    } else {
        /* move to next-to-last record */
        while (position_pointer->next->next)
            position_pointer = position_pointer->next;

        mail_address = position_pointer->next->position;
        RELEASE(position_pointer->next);
        position_pointer->next = 0;
    }

    /* ok, now lets do some readin'! */
    read_from_file(&header, BLOCK_SIZE, mail_address);

    if (header.block_type != HEADER_BLOCK) {
        log("SYSERR: Oh dear.");
        no_mail = 1;
        log("SYSERR: Mail system disabled!  -- Error #9.");
        return 0;
    }

    tmstr = asctime(localtime(&header.mail_time));
    *(tmstr + strlen(tmstr) - 1) = '\0';

    if (is_good)
        sprintf(buf, " --- Postal Service of Gondor ---\n\r"
                     "Date: %s\n\r"
                     "  To: %s\n\r"
                     "From: %s\n\r\n\r",
            tmstr, recipient_formatted, header.from);
    else
        sprintf(buf, " !!! Subversive Messaging System !!!\n\r"
                     "Date: %s\n\r"
                     "  To: %s\n\r"
                     "From: %s\n\r\n\r",
            tmstr, recipient_formatted, header.from);

    string_size = (CHAR_SIZE * (strlen(buf) + strlen(header.txt) + 1));
    message = (char*)malloc(string_size);
    strcpy(message, buf);
    message[strlen(buf)] = '\0';
    strcat(message, header.txt);
    message[string_size - 1] = '\0';
    following_block = header.next_block;

    /* mark the block as deleted */
    header.block_type = DELETED_BLOCK;
    write_to_file(&header, BLOCK_SIZE, mail_address);

    push_free_list(mail_address);

    while (following_block != LAST_BLOCK) {
        read_from_file(&data, BLOCK_SIZE, following_block);

        string_size = (CHAR_SIZE * (strlen(message) + strlen(data.txt) + 1));
        message = (char*)realloc(message, string_size);
        strcat(message, data.txt);
        message[string_size - 1] = '\0';
        mail_address = following_block;
        following_block = data.block_type;
        data.block_type = DELETED_BLOCK;
        write_to_file(&data, BLOCK_SIZE, mail_address);
        push_free_list(mail_address);
    }

    return message;
}

// Postmaster mobile special procedure dispatching mail, check, and receive commands.
// Bug: neither postmaster nor the postmaster_* helpers call mail_ok(ch) or check no_mail.
SPECIAL(postmaster)
{
    if (!ch->desc)
        return 0; /* so mobs don't get caught here */

    switch (cmd) {
    case CMD_MAIL: /* mail */
        postmaster_send_mail(ch, cmd, arg, host);
        return 1;
        break;
    case CMD_CHECK: /* check */
        postmaster_check_mail(ch, cmd, arg, host);
        return 1;
        break;
    case CMD_RECEIVE: /* receive */
        postmaster_receive_mail(ch, cmd, arg, host);
        return 1;
        break;
    default:
        return 0;
        break;
    }
}

// Returns 1 if the mail system is enabled, or notifies ch and returns 0 when no_mail is set.
int mail_ok(const struct char_data* ch)
{
    if (no_mail) {
        send_to_char("Sorry, the mail system is having technical difficulties.\n\r", ch);
        return 0;
    }

    return 1;
}

// Validates level, recipient, and stamp fee, then starts interactive mail editing on ch->desc.
void postmaster_send_mail(struct char_data* ch, int cmd, const char* arg, char_data* host)
{
    struct char_data* mailman;
    char buf[200], recipient[100], *tmp;

    mailman = host;

    if (GET_LEVEL(ch) < MIN_MAIL_LEVEL) {
        sprintf(buf, "$n tells you, 'Sorry, you have to be level %d to send mail!'", MIN_MAIL_LEVEL);
        act(buf, FALSE, mailman, 0, ch, TO_VICT);
        return;
    }

    if (!*arg) { /* you'll get no argument from me! */
        act("$n tells you, 'You need to specify an addressee!'",
            FALSE, mailman, 0, ch, TO_VICT);
        return;
    }

    if (GET_GOLD(ch) < STAMP_PRICE && GET_LEVEL(ch) < LEVEL_IMMORT) {
        sprintf(buf, "$n tells you, 'A stamp costs %d silver coins.'\n\r"
                     "$n tells you, '...which I see you can't afford.'",
            STAMP_PRICE / 100);
        act(buf, FALSE, mailman, 0, ch, TO_VICT);
        return;
    }

    _parse_name(arg, recipient);

    if (find_name(recipient) < 0) {
        act("$n tells you, 'No one by that name is registered here!'",
            FALSE, mailman, 0, ch, TO_VICT);
        return;
    }

    for (tmp = recipient; *tmp; tmp++)
        *tmp = ascii::to_lower(*tmp);

    act("$n starts to write some mail.", TRUE, ch, 0, 0, TO_ROOM);

    if (GET_LEVEL(ch) < LEVEL_IMMORT) {
        sprintf(buf, "$n tells you, 'I'll take %d silver coins for the stamp.'",
            STAMP_PRICE / 100);
        act(buf, FALSE, mailman, 0, ch, TO_VICT);
        GET_GOLD(ch) -= STAMP_PRICE;
    }

    sprintf(buf, "$n tells you, 'Write your message, use %%e when done.'");
    act(buf, FALSE, mailman, 0, ch, TO_VICT);
    SET_BIT(PLR_FLAGS(ch), PLR_MAILING | PLR_WRITING);

    ch->desc->name = (char*)str_dup(recipient);
    ch->desc->str = (char**)malloc(sizeof(char*));
    *(ch->desc->str) = 0;
    ch->desc->str_limit = MAX_MAIL_SIZE;
}

// Tells ch whether any mail is queued for their name.
void postmaster_check_mail(struct char_data* ch, int cmd, const char* arg, char_data* host)
{
    struct char_data* mailman;
    char buf[200], recipient[100], *tmp;

    mailman = host;

    _parse_name(GET_NAME(ch), recipient);

    for (tmp = recipient; *tmp; tmp++)
        *tmp = ascii::to_lower(*tmp);

    if (has_mail(recipient))
        sprintf(buf, "$n tells you, 'You have mail waiting.'");
    else
        sprintf(buf, "$n tells you, 'Sorry, you don't have any mail waiting.'");
    act(buf, FALSE, mailman, 0, ch, TO_VICT);
}

// Converts every queued message for ch into an ITEM_NOTE letter object and places it in ch's
// inventory.
void postmaster_receive_mail(struct char_data* ch, int cmd, const char* arg, char_data* host)
{
    struct char_data* mailman;
    char buf[200], recipient[100], *tmp;
    struct obj_data* tmp_obj;

    mailman = host;

    _parse_name(GET_NAME(ch), recipient);

    for (tmp = recipient; *tmp; tmp++)
        *tmp = ascii::to_lower(*tmp);

    if (!has_mail(recipient)) {
        sprintf(buf, "$n tells you, 'Sorry, you don't have any mail waiting.'");
        act(buf, FALSE, mailman, 0, ch, TO_VICT);
        return;
    }

    while (has_mail(recipient)) {
        tmp_obj = new obj_data();
        clear_object(tmp_obj);

        object_text::fields text;
        text.name = "mail paper letter";
        text.short_description = "a letter";
        text.description = "Someone has dropped a letter here.";

        tmp_obj->obj_flags.type_flag = ITEM_NOTE;
        tmp_obj->obj_flags.wear_flags = ITEM_TAKE | ITEM_HOLD;
        tmp_obj->obj_flags.weight = 1;
        tmp_obj->obj_flags.cost = 30;
        tmp_obj->obj_flags.cost_per_day = 10;
        char* const letter = read_delete(recipient, GET_NAME(ch), (GET_ALIGNMENT(ch) > 0));
        if (letter) {
            text.action_description = letter;
            free(letter);
        } else {
            text.action_description = "Mail system error - please report.  Error #11.\n\r";
        }
        tmp_obj->set_text(create_object_text(std::move(text)));

        tmp_obj->next = object_list;
        object_list = tmp_obj;

        obj_to_char(tmp_obj, ch);

        tmp_obj->item_number = -1;

        act("$n gives you a letter.", FALSE, mailman, 0, ch, TO_VICT);
        act("$N gives a letter to $n.", FALSE, ch, 0, mailman, TO_ROOM);
    }
}
