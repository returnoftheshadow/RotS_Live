/* ************************************************************************
 *   File: mail.c                                        Part of CircleMUD *
 *  Usage: Internal funcs and player spec-procs of mud-mail system         *
 *                                                                         *
 *  All rights reserved.  See license.doc for complete information.        *
 *                                                                         *
 *  Copyright (C) 1993 by the Trustees of the Johns Hopkins University     *
 *  CircleMUD is based on DikuMUD, Copyright (C) 1990, 1991.               *
 ************************************************************************ */

// MUD mail and postmaster spec_proc (adapted from CircleMUD v3 beta by Jeremy Elson).
// History: history/mail.md#mail-system-installation-and-origin

#include "platdef.h"
#include <assert.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "rots/text_formatting/ascii.h"
#include "comm.h"
#include "db.h"
#include "handler.h"
#include "interpre.h"
#include "mail.h"
#include "mail_persistence.h"
#include "object_text.h"
#include "storage_services.h"
#include "structs.h"
#include "utils.h"

#include <utility>

void postmaster_send_mail(struct char_data* ch, int cmd, const char* arg, char_data* host);
void postmaster_check_mail(struct char_data* ch, int cmd, const char* arg, char_data* host);
void postmaster_receive_mail(struct char_data* ch, int cmd, const char* arg, char_data* host);

extern struct room_data* world;
extern struct index_data* mob_index;
extern struct obj_data* object_list;
int find_name(const char* name);
int _parse_name(const char* arg, char* name);

int scan_file(void)
{
    return storage().mail.load() ? 1 : 0;
}

int has_mail(const char* recipient)
{
    return storage().mail.has_letter(recipient) ? 1 : 0;
}

// Stamps the letter with the time and hands it to the storage.
// History: history/mail.md#store-mail-original-note
void store_mail(char* to, const char* from, char* message_pointer)
{
    if (!message_pointer) // sender probably aborted
        return;

    if (!*from || !*to || !*message_pointer) {
        log("SYSERR: Mail system -- non-fatal error #5.");
        return;
    }

    const MailLetter letter { from, time(0), message_pointer };
    storage().mail.deliver(to, letter);
} /* store mail */

// Takes the next message for recipient from the storage and returns a malloc'd formatted letter
// (using recipient_formatted and a good/evil banner chosen by is_good) or nullptr on error. Note:
// mail.h declares an unused 2-parameter overload instead of this 3-parameter definition.
// History: history/mail.md#read-delete-original-note
char* read_delete(const char* recipient, const char* recipient_formatted, int is_good)
{
    char *message, *tmstr, buf[200];
    size_t string_size;

    if (!*recipient || !*recipient_formatted) {
        log("SYSERR: Mail system -- non-fatal error #6.");
        return 0;
    }

    const std::optional<MailLetter> letter = storage().mail.take_next(recipient);
    if (!letter.has_value()) {
        return 0;
    }

    tmstr = asctime(localtime(&letter->sent_at));
    *(tmstr + strlen(tmstr) - 1) = '\0';

    if (is_good)
        sprintf(buf, " --- Postal Service of Gondor ---\n\r"
                     "Date: %s\n\r"
                     "  To: %s\n\r"
                     "From: %s\n\r\n\r",
            tmstr, recipient_formatted, letter->sender.c_str());
    else
        sprintf(buf, " !!! Subversive Messaging System !!!\n\r"
                     "Date: %s\n\r"
                     "  To: %s\n\r"
                     "From: %s\n\r\n\r",
            tmstr, recipient_formatted, letter->sender.c_str());

    string_size = (CHAR_SIZE * (strlen(buf) + strlen(letter->text.c_str()) + 1));
    message = (char*)malloc(string_size);
    strcpy(message, buf);
    message[strlen(buf)] = '\0';
    strcat(message, letter->text.c_str());
    message[string_size - 1] = '\0';

    return message;
}

// Postmaster mobile special procedure dispatching mail, check, and receive commands.
// The postmaster and its helpers process commands even when no_mail is set.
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

/* Find mailman removed - crashed the mud and isn't needed anyway... */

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
