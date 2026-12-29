// Block-allocated MUD mail storage (adapted from CircleMUD v3 beta by Jeremy Elson).
// History: history/mail.md#mail-system-installation-and-origin

#include "current_mail_files.h"

#include "rots/text_formatting/ascii.h"
#include "db.h"
#include "mail.h"
#include "utils.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern int no_mail;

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
bool CurrentMailFiles::load()
{
    FILE* mail_file;
    header_block_type next_block;
    int total_messages = 0, block_num = 0;
    char buf[100];

    if (!(mail_file = fopen(MAIL_FILE, "r"))) {
        log("Mail file non-existant... creating new file.");
        mail_file = fopen(MAIL_FILE, "w");
        fclose(mail_file);
        return true;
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
        return false;
    }
    sprintf(buf, "   Mail file read -- %d messages.", total_messages);
    log(buf);
    return true;
}

// Returns true if recipient has mail in mail_index, false otherwise.
bool CurrentMailFiles::has_letter(const char* recipient) const
{
    if (find_char_in_index(recipient))
        return true;
    return false;
}

// Persists a message across one header block and zero or more chained data blocks in MAIL_FILE.
void CurrentMailFiles::deliver(const char* recipient, const MailLetter& letter)
{
    header_block_type header;
    data_block_type data;
    long last_address, target_address;
    const char* msg_txt = letter.text.c_str();
    char* tmp;
    int bytes_written = 0;
    int total_length = 0;

    total_length = strlen(msg_txt);
    assert(sizeof(header_block_type) == sizeof(data_block_type));
    assert(sizeof(header_block_type) == BLOCK_SIZE);

    memset(&header, 0, sizeof(header)); /* clear the record */
    header.block_type = HEADER_BLOCK;
    header.next_block = LAST_BLOCK;
    strncpy(header.txt, msg_txt, HEADER_BLOCK_DATASIZE);
    strncpy(header.from, letter.sender.c_str(), NAME_SIZE);
    strncpy(header.to, recipient, NAME_SIZE);
    for (tmp = header.to; *tmp; tmp++)
        *tmp = ascii::to_lower(*tmp);
    header.mail_time = letter.sent_at;
    header.txt[HEADER_BLOCK_DATASIZE] = header.from[NAME_SIZE] = header.to[NAME_SIZE] = '\0';

    target_address = pop_free_list(); /* find next free block */
    std::string recipient_copy = recipient; // index_mail() takes a non-const name.
    index_mail(recipient_copy.data(), target_address); /* add it to mail index in memory */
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
}

// Pops the message indexed first for recipient from mail_index and MAIL_FILE, marking its blocks
// DELETED_BLOCK.
std::optional<MailLetter> CurrentMailFiles::take_next(const char* recipient)
{
    header_block_type header;
    data_block_type data;
    mail_index_type *mail_pointer, *prev_mail;
    position_list_type* position_pointer;
    long mail_address, following_block;

    if (!(mail_pointer = find_char_in_index(recipient))) {
        log("SYSERR: Mail system -- post office spec_proc error?  Error #7.");
        return std::nullopt;
    }
    if (!(position_pointer = mail_pointer->list_start)) {
        log("SYSERR: Mail system -- non-fatal error #8.");
        return std::nullopt;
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
        return std::nullopt;
    }

    MailLetter letter;
    letter.sender = header.from;
    letter.sent_at = header.mail_time;
    letter.text = header.txt;
    following_block = header.next_block;

    /* mark the block as deleted */
    header.block_type = DELETED_BLOCK;
    write_to_file(&header, BLOCK_SIZE, mail_address);

    push_free_list(mail_address);

    while (following_block != LAST_BLOCK) {
        read_from_file(&data, BLOCK_SIZE, following_block);

        letter.text += data.txt;
        mail_address = following_block;
        following_block = data.block_type;
        data.block_type = DELETED_BLOCK;
        write_to_file(&data, BLOCK_SIZE, mail_address);
        push_free_list(mail_address);
    }

    return letter;
}
