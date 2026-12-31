/* ************************************************************************
 *   File: ban.c                                         Part of CircleMUD *
 *  Usage: banning/unbanning/checking sites and player names               *
 *                                                                         *
 *  All rights reserved.  See license.doc for complete information.        *
 *                                                                         *
 *  Copyright (C) 1993 by the Trustees of the Johns Hopkins University     *
 *  CircleMUD is based on DikuMUD, Copyright (C) 1990, 1991.               *
 ************************************************************************ */

#include "platdef.h"
#include <algorithm>
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "rots/text_formatting/argument_split.h"
#include "rots/text_formatting/ascii.h"
#include "comm.h"
#include "db.h"
#include "handler.h"
#include "interpre.h"
#include "new_character_names.h"
#include "structs.h"
#include "utils.h"

struct ban_list_element* ban_list = 0;
extern char* ban_types[];

// Loads banned sites from BAN_FILE into ban_list, overwriting the pointer without
// freeing any existing entries.
// Bug: site names are stored with their original casing from BAN_FILE, while isbanned
// lowercases hostnames and uses case-sensitive strstr, so uppercase entries never match.
void load_banned(void)
{
    FILE* fl;
    int i, date;
    char site_name[BANNED_SITE_LENGTH + 1], ban_type[100];
    char name[MAX_NAME_LENGTH + 1];
    struct ban_list_element* next_node;

    ban_list = 0;

    if (!(fl = fopen(BAN_FILE, "r"))) {
        perror("Unable to open banfile");
        return;
    }

    while (fscanf(fl, " %s %s %d %s ", ban_type, site_name, &date, name) == 4) {
        CREATE(next_node, struct ban_list_element, 1);
        strncpy(next_node->site, site_name, BANNED_SITE_LENGTH);
        next_node->site[BANNED_SITE_LENGTH] = '\0';
        strncpy(next_node->name, name, MAX_NAME_LENGTH);
        next_node->name[MAX_NAME_LENGTH] = '\0';
        next_node->date = date;

        for (i = BAN_NOT; i <= BAN_ALL; i++)
            if (!strcmp(ban_type, ban_types[i]))
                next_node->type = i;

        next_node->next = ban_list;
        ban_list = next_node;
    }

    fclose(fl);
}

// Checks whether hostname matches any entry in ban_list (as a substring) and returns
// the highest matching BAN_* level, or 0 if hostname is null, empty, or unmatched.
// Lowercases hostname in place.
// Bug: uses case-sensitive strstr against banned_node->site, so entries loaded from
// BAN_FILE with uppercase characters never match.
int isbanned(char* hostname)
{
    int i;
    struct ban_list_element* banned_node;
    char* nextchar;

    if (!hostname || !*hostname)
        return (0);

    i = 0;
    for (nextchar = hostname; *nextchar; nextchar++)
        *nextchar = ascii::to_lower(*nextchar);

    for (banned_node = ban_list; banned_node; banned_node = banned_node->next)
        if (strstr(hostname, banned_node->site))
            i = MAX(i, banned_node->type);

    return i;
}

// Recursively writes ban_list nodes from tail to head so load_banned (which prepends)
// preserves list order across reloads.
void _write_one_node(FILE* fp, const struct ban_list_element* node)
{
    if (node) {
        _write_one_node(fp, node->next);
        fprintf(fp, "%s %s %ld %s\n", ban_types[node->type],
            node->site, node->date, node->name);
    }
}

// Persists the current ban_list to BAN_FILE.
void write_ban_list(void)
{
    FILE* fl;

    if (!(fl = fopen(BAN_FILE, "w"))) {
        perror("write_ban_list");
        return;
    }

    _write_one_node(fl, ban_list);
    fclose(fl);
    return;
}

/* The ban file is read back with fscanf("%s"), so whitespace inside a site
 * would drop it and every later ban. Trims trailing blanks in place; false
 * when any whitespace is left inside. */
bool ban_site_ok(char* site)
{
    for (char* end = site + strlen(site); end > site && isspace((unsigned char)end[-1]); *--end = 0)
        ;
    for (const char* p = site; *p; p++)
        if (isspace((unsigned char)*p))
            return false;
    return true;
}

// Immortal command: with no argument, lists active site bans; otherwise adds a new
// all/select/new site ban and saves BAN_FILE.
ACMD(do_ban)
{
    char flag[MAX_INPUT_LENGTH], site[MAX_INPUT_LENGTH], format[50], *nextchar, *timestr;
    int i;
    struct ban_list_element* ban_node;

    if (IS_NPC(ch)) {
        send_to_char("You Beast!!\n\r", ch);
        return;
    }

    strcpy(buf, "");
    if (!*argument) {
        if (!ban_list) {
            send_to_char("No sites are banned.\n\r", ch);
            return;
        }
        strcpy(format, "%-39.39s  %-8.8s  %-10.10s  %-16.16s\n\r");
        sprintf(buf, format,
            "Banned Site Name",
            "Ban Type",
            "Banned On",
            "Banned By");
        send_to_char(buf, ch);
        sprintf(buf, format,
            "----------------------------------------",
            "----------------------------------------",
            "----------------------------------------",
            "----------------------------------------");
        send_to_char(buf, ch);

        for (ban_node = ban_list; ban_node; ban_node = ban_node->next) {
            if (ban_node->date) {
                timestr = asctime(localtime(&(ban_node->date)));
                *(timestr + 10) = 0;
                strcpy(site, timestr);
            } else
                strcpy(site, "Unknown");
            sprintf(buf, format, ban_node->site, ban_types[ban_node->type], site,
                ban_node->name);
            send_to_char(buf, ch);
        }
        return;
    }

    half_chop(argument, flag, site);
    if (!*site || !*flag) {
        send_to_char("Usage: ban {all | select | new} site_name\n\r", ch);
        return;
    }
    if (!ban_site_ok(site)) {
        send_to_char("A banned site can't contain spaces.\n\r", ch);
        return;
    }

    if (!(!str_cmp(flag, "select") || !str_cmp(flag, "all") || !str_cmp(flag, "new"))) {
        send_to_char("Flag must be ALL, SELECT, or NEW.\n\r", ch);
        return;
    }

    for (ban_node = ban_list; ban_node; ban_node = ban_node->next) {
        if (!str_cmp(ban_node->site, site)) {
            send_to_char(
                "That site has already been banned -- unban it to change the ban type.\n\r", ch);
            return;
        }
    }

    CREATE(ban_node, struct ban_list_element, 1);
    strncpy(ban_node->site, site, BANNED_SITE_LENGTH);
    for (nextchar = ban_node->site; *nextchar; nextchar++)
        *nextchar = ascii::to_lower(*nextchar);
    ban_node->site[BANNED_SITE_LENGTH] = '\0';
    strncpy(ban_node->name, GET_NAME(ch), MAX_NAME_LENGTH);
    ban_node->name[MAX_NAME_LENGTH] = '\0';
    ban_node->date = time(0);

    for (i = BAN_NEW; i <= BAN_ALL; i++)
        if (!str_cmp(flag, ban_types[i]))
            ban_node->type = i;

    ban_node->next = ban_list;
    ban_list = ban_node;

    sprintf(buf, "%s has banned %s for %s players.", GET_NAME(ch), site,
        ban_types[ban_node->type]);
    mudlog(buf, NRM, (sh_int)MAX(LEVEL_GOD, GET_INVIS_LEV(ch)), TRUE);
    send_to_char("Site banned.\n\r", ch);
    write_ban_list();
}

// Immortal command: removes a banned site by case-insensitive match and saves BAN_FILE.
// Bug: the IS_NPC(ch) check sends a denial message without returning, so NPCs fall
// through into the unban logic.
ACMD(do_unban)
{
    char site[MAX_INPUT_LENGTH];
    struct ban_list_element *ban_node, *prev_node;
    int found = 0;

    if (IS_NPC(ch)) {
        send_to_char("You are not godly enough for that!\n\r", ch);
    }

    one_argument(argument, site);
    if (!*site) {
        send_to_char("A site to unban might help.\n\r", ch);
        return;
    }

    ban_node = ban_list;
    while (ban_node && !found) {
        if (!str_cmp(ban_node->site, site))
            found = 1;
        else
            ban_node = ban_node->next;
    }

    if (!found) {
        send_to_char("That site is not currently banned.\n\r", ch);
        return;
    }

    /* first element in list */
    if (ban_node == ban_list)
        ban_list = ban_list->next;
    else {
        for (prev_node = ban_list; prev_node->next != ban_node;
             prev_node = prev_node->next)
            ;

        prev_node->next = ban_node->next;
    }

    send_to_char("Site unbanned.\n\r", ch);
    sprintf(buf, "%s removed the %s-player ban on %s.",
        GET_NAME(ch), ban_types[ban_node->type], ban_node->site);
    mudlog(buf, NRM, (sh_int)MAX(LEVEL_GOD, GET_INVIS_LEV(ch)), TRUE);

    RELEASE(ban_node);
    write_ban_list();
}

/**************************************************************************
 *  Code to check for invalid names (i.e., profanity, etc.)		  *
 *  Written by Sharon P. Goza						  *
 **************************************************************************/

char** invalid_list = NULL;
int num_invalid = 0;

extern struct char_data* mob_proto;
extern struct obj_data* obj_proto;
extern int top_of_mobt;
extern int top_of_objt;

void read_invalid_list(void);
void clear_invalid_list(void);

// Validates a proposed player character name against length limits, the reserved name
// "all", disallowed substrings in XNAME_FILE, and mobile/object prototype keywords.
// Returns 1 if valid, 0 if rejected. If XNAME_FILE cannot be opened, only the length is checked.
int valid_name(char* newname)
{
    int i;
    char* cptr;
    char tempname[MAX_NAME_LENGTH + 1];

    if (strlen(newname) < MIN_NAME_LENGTH || strlen(newname) > MAX_NAME_LENGTH) {
        return 0;
    }

    // Reload on every check so XNAME_FILE edits take effect without rebooting.
    read_invalid_list();

    // Allow any other name when the invalid-name list could not be loaded.
    if (!invalid_list)
        return 1;

    // Reject exact "all" here instead of XNAME_FILE so names like "Alleth" stay valid.
    if (str_cmp(newname, "all") == 0) {
        sprintf(buf, "Invalid name '%s' (matched '%s')",
            newname, "all");
        mudlog(buf, NRM, LEVEL_GOD, TRUE);
        clear_invalid_list();
        return 0;
    }

    for (i = 0, cptr = newname; *cptr && i < MAX_NAME_LENGTH;)
        tempname[i++] = ascii::to_lower(*cptr++);
    tempname[i] = 0;

    for (i = 0; i < num_invalid; i++)
        if (*invalid_list[i])
            if (strstr(tempname, invalid_list[i])) {
                sprintf(buf, "Invalid name '%s' (matched '%s')",
                    newname, invalid_list[i]);
                mudlog(buf, NRM, LEVEL_GOD, TRUE);
                clear_invalid_list();
                return 0;
            }

    for (i = 0; i < top_of_mobt; i++)
        if (isname(newname, mob_proto[i].player.name))
            break;
    if (i < top_of_mobt) {
        clear_invalid_list();
        return 0;
    }

    for (i = 0; i < top_of_objt; i++)
        if (isname(newname, obj_proto[i].name))
            break;
    if (i < top_of_objt) {
        clear_invalid_list();
        return 0;
    }

    clear_invalid_list();
    return 1;
}

std::optional<std::string> new_character_name_refusal(std::string_view name)
{
    const bool has_only_letters = !name.empty()
        && std::all_of(name.begin(), name.end(),
            [](char character) -> bool { return ascii::is_alpha(character); });
    if (!has_only_letters) {
        return "Character names may contain only letters.";
    }

    if (is_fill_word(name)) {
        return "That word cannot be used as a character name.";
    }

    if (name.size() < MIN_NAME_LENGTH || name.size() > MAX_NAME_LENGTH) {
        return "Character names must be " + std::to_string(MIN_NAME_LENGTH) + " to "
            + std::to_string(MAX_NAME_LENGTH) + " letters long.";
    }
    std::string checked_name(name);
    if (valid_name(checked_name.data())) {
        return std::nullopt;
    }
    return "That name contains a word that is not allowed, or is already used for something in the game.";
}

// Loads whitespace-delimited disallowed name substrings from XNAME_FILE into
// invalid_list and sets num_invalid.
// Bugs:
// - Uses unbounded fscanf("%s") into dummy[80] and 2*MAX_NAME_LENGTH-byte entries
//   (CREATE adds a byte per element).
// - Counts one extra entry when the file ends in whitespace; the extra slot is left
//   empty and skipped.
// - Leaks fp if rewind(fp) sets errno.
void read_invalid_list(void)
{
    FILE* fp;
    int i = 0;
    char dummy[80];

    if (!(fp = fopen(XNAME_FILE, "r"))) {
        perror("Unable to open invalid name file");
        return;
    }

    for (num_invalid = 0; !feof(fp); ++num_invalid)
        fscanf(fp, "%s", dummy);

    errno = 0;
    rewind(fp);
    if (errno) {
        perror("rewind");
        return;
    }

    CREATE(invalid_list, char*, num_invalid);
    for (i = 0; !feof(fp); ++i) {
        CREATE(invalid_list[i], char, MAX_NAME_LENGTH);

        // Terminate unused trailing slot on EOF so valid_name skips it.
        // History: history/ban.md#read-invalid-list-null-termination
        if (fscanf(fp, "%s", invalid_list[i]) == EOF) {
            *invalid_list[i] = 0;
            break;
        }
    }

    fclose(fp);
}

// Frees invalid_list and all entries allocated by read_invalid_list.
void clear_invalid_list(void)
{
    int i;

    if (!invalid_list)
        return;

    for (i = 0; i < num_invalid; ++i)
        RELEASE(invalid_list[i]);
    RELEASE(invalid_list);
}
