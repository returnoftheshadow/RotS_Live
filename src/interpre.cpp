/**************************************************************************
 *   File: interpreter.c                                 Part of CircleMUD *
 *  Usage: parse user commands, search for specials, call ACMD functions   *
 *                                                                         *
 *  All rights reserved.  See license.doc for complete information.        *
 *                                                                         *
 *  Copyright (C) 1993 by the Trustees of the Johns Hopkins University     *
 *  CircleMUD is based on DikuMUD, Copyright (C) 1990, 1991.               *
 **************************************************************************/

#include "platdef.h"
#include <algorithm>
#include <ctype.h>
#include <optional>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "account_errors.h"
#include "account_management.h"
#include "account_ppc.h"
#include "ascii.h"
#include "class_menu.h"
#include "color.h"
#include "comm.h"
#include "db.h"
#include "freed_watch.h"
#include "game_boot_options.h"
#include "handler.h"
#include "input_command_list.h"
#include "input_command_parser.h"
#include "interpre.h"
#include "limits.h"
#include "login_steps.h"
#include "mail.h"
#include "mob_progs/banker.h"
#include "mob_csv_extract.h"
#include "perf_monitor.h"
#include "pkill.h"
#include "player_id_record.h"
#include "profession_points.h"
#include "profs.h"
#include "protos.h"
#include "savebench.h"
#include "script.h"
#include "spells.h"
#include "standard_classes.h"
#include "structs.h"
#include "utils.h"

#include "big_brother.h"
#include "char_utils.h"

#define COMMANDO(number, min_pos, pointer, min_level,    \
    retired, subcommand, targfl1, targfl2,               \
    special_mask)                                        \
    {                                                    \
        cmd_info[(number)].command_pointer = (pointer);  \
        cmd_info[(number)].minimum_position = (min_pos); \
        cmd_info[(number)].retired_allowed = (retired);  \
        cmd_info[(number)].minimum_level = (min_level);  \
        cmd_info[(number)].subcmd = (subcommand);        \
        cmd_info[(number)].mask |= (special_mask);       \
        cmd_info[(number)].add_target(targfl1, targfl2); \
    }

#define ADD_TARGET(number, targfl1, targfl2) \
    cmd_info[(number)].add_target(targfl1, targfl2)

#define FULL_TARGET (131071 & ~TAR_SELF_NONO & ~TAR_IGNORE)

extern struct player_index_element* player_table;
extern struct char_data* character_list;
extern struct descriptor_data* descriptor_list;
extern struct index_data* mob_index;
extern int top_of_mobt;
extern struct index_data* obj_index;
extern struct room_data world;
extern struct skill_data skills[MAX_SKILLS];

extern int social_command_number;
extern char* wizlock_default;
extern char* wizlock_msg;
extern long top_idnum;
extern int top_of_p_table;
extern char* START_MESSG;
extern char* WELC_MESSG;
extern char* background;
extern int no_specials;
extern int restrict;
extern char* dirs[];
extern char* imotd;
extern char* motd;
extern char* MENU;

struct command_info cmd_info[MAX_CMD_LIST];

int new_player_select(struct descriptor_data*, char*);
[[nodiscard]] bool introduce_char(struct descriptor_data*);
void one_mobile_activity(struct char_data*);
int update_memory_list(struct char_data*);
int load_char(char*, struct char_file_u*);
void Crash_report_object_refreshes(const struct char_data* ch);
void msdp_room_update(const char_data* ch);
void stop_hiding(struct char_data*, char);
int valid_name(char*);
void report_mail(const struct char_data*);
void report_news(struct char_data*);
void init_char(struct char_data*);
void set_title(struct char_data*);
void do_start(struct char_data*);
int create_entry(const char*);
int find_action(const char*);
int isbanned(char*);
void echo_off(SocketType);
void echo_on(SocketType);

SPECIAL(intelligent);
SPECIAL(gen_board);

ACMD(do_obj2html);
ACMD(do_look);
ACMD(do_move);
ACMD(do_look);
ACMD(do_read);
ACMD(do_say);
ACMD(do_snoop);
ACMD(do_insult);
ACMD(do_quit);
ACMD(do_help);
ACMD(do_who);
ACMD(do_emote);
ACMD(do_echo);
ACMD(do_trans);
ACMD(do_stand);
ACMD(do_sit);
ACMD(do_rest);
ACMD(do_sleep);
ACMD(do_wake);
ACMD(do_force);
ACMD(do_get);
ACMD(do_drop);
ACMD(do_score);
ACMD(do_inventory);
ACMD(do_equipment);
ACMD(do_not_here);
ACMD(do_tell);
ACMD(do_wear);
ACMD(do_wield);
ACMD(do_grab);
ACMD(do_remove);
ACMD(do_put);
ACMD(do_shutdown);
ACMD(do_save);
ACMD(do_hit);
ACMD(do_give);
ACMD(do_stat);
ACMD(do_wizset);
ACMD(do_restyle);
ACMD(do_time);
ACMD(do_weather);
ACMD(do_load);
ACMD(do_vstat);
ACMD(do_purge);
ACMD(do_whisper);
ACMD(do_cast);
ACMD(do_at);
ACMD(do_goto);
ACMD(do_ask);
ACMD(do_drink);
ACMD(do_eat);
ACMD(do_pour);
ACMD(do_order);
ACMD(do_follow);
ACMD(do_refollow);
ACMD(do_rent);
ACMD(do_advance);
ACMD(do_close);
ACMD(do_open);
ACMD(do_lock);
ACMD(do_unlock);
ACMD(do_exits);
ACMD(do_enter);
ACMD(do_leave);
ACMD(do_write);
ACMD(do_flee);
ACMD(do_sneak);
ACMD(do_hide);
ACMD(do_ambush);
ACMD(do_trap);
ACMD(do_pick);
ACMD(do_bash);
ACMD(do_rescue);
ACMD(do_kick);
ACMD(do_examine);
ACMD(do_info);
ACMD(do_users);
ACMD(do_where);
ACMD(do_levels);
ACMD(do_consider);
ACMD(do_group);
ACMD(do_restore);
ACMD(do_return);
ACMD(do_switch);
ACMD(do_use);
ACMD(do_pracreset);
ACMD(do_poofset);
ACMD(do_teleport);
ACMD(do_gecho);
ACMD(do_wiznet);
ACMD(do_invis);
ACMD(do_wimpy);
ACMD(do_wizlock);
ACMD(do_dc);
ACMD(do_gsay);
ACMD(do_title);
ACMD(do_assist);
ACMD(do_report);
ACMD(do_split);
ACMD(do_toggle);
ACMD(do_vnum);
ACMD(do_action);
ACMD(do_practice);
ACMD(do_uptime);
ACMD(do_commands);
ACMD(do_ban);
ACMD(do_unban);
ACMD(do_date);
ACMD(do_zreset);
ACMD(do_gen_ps);
ACMD(do_gen_tog);
ACMD(do_gen_com);
ACMD(do_wizutil);
ACMD(do_color);
ACMD(do_syslog);
ACMD(do_show);
ACMD(do_ungroup);
ACMD(do_page);
ACMD(do_diagnose);
ACMD(do_reload);
ACMD(do_last);
ACMD(do_track);
ACMD(do_shape);
ACMD(do_zone);
ACMD(do_slay);
ACMD(do_set);
ACMD(do_alias);
ACMD(do_twohand);
ACMD(do_register);
ACMD(do_whois);
ACMD(do_knock);
ACMD(do_gather_food);
ACMD(do_map);
ACMD(do_findzone);
ACMD(do_setfree);
ACMD(do_ride);
ACMD(do_dismount);
ACMD(do_lead);
ACMD(do_afk);
ACMD(do_search);
ACMD(do_butcher);
ACMD(do_pray);
ACMD(do_light);
ACMD(do_blowout);
ACMD(do_disengage);
ACMD(do_orc_delay);
ACMD(do_affections);
ACMD(do_lose);
ACMD(do_jig);
ACMD(do_fame);
ACMD(do_rank);
ACMD(do_compare);
ACMD(do_wiztrack);
ACMD(do_mental);
ACMD(do_prepare);
ACMD(do_hunt);
ACMD(do_tame);
ACMD(do_calm);
ACMD(do_concentrate);
ACMD(do_specialize);
ACMD(do_pull);
ACMD(do_fish);
ACMD(do_whistle);
ACMD(do_recruit);
ACMD(do_stalk);
ACMD(do_cover);
ACMD(do_exploits);
ACMD(do_delete);
ACMD(do_small_map);
ACMD(do_board);
ACMD(do_petitio);
ACMD(do_top);
ACMD(do_account);
ACMD(do_whoacct);
ACMD(do_grouproll);
ACMD(do_shoot);
ACMD(do_rend);
ACMD(do_mark);
ACMD(do_blinding);
ACMD(do_bite);
ACMD(do_maul);
ACMD(do_bendtime);
ACMD(do_windblast);
ACMD(do_smash);
ACMD(do_cleave);
ACMD(do_overrun);
ACMD(do_frenzy);
ACMD(do_stomp);
ACMD(do_defend);
ACMD(do_debug);

void do_recover(char_data* character, char* argument, waiting_type* wait_list, int command, int sub_command);

void do_scan(char_data* character, char* argument, waiting_type* wait_list, int command, int sub_command);

void do_details(char_data* character, char* argument, waiting_type* wait_list, int command, int sub_command);

void do_renounce(char_data* character, char* argument, waiting_type* wait_list, int command, int sub_command);

void do_unprotect(char_data* character, char* argument, waiting_type* wait_list, int command, int sub_command);

/* these words are effectively ignored */
char* fill[] = {
    "in",
    "from",
    "with",
    "the",
    "on",
    "at",
    "to",
    "\n"
};

int search_block(char* arg, char** list, char exact)
{
    register int i, l;

    /* Make into lower case, and get length of string */
    for (l = 0; *(arg + l); l++)
        *(arg + l) = LOWER(*(arg + l));

    if (exact) {
        for (i = 0; **(list + i) != '\n'; i++)
            if (!strcmp(arg, *(list + i)))
                return i;
    } else {
        if (!l)
            l = 1; /* Avoid "" to match the first available string */
        for (i = 0; **(list + i) != '\n'; i++)
            if (!strncmp(arg, *(list + i), l))
                return i;
    }

    return -1;
}

int old_search_block(const char* argument, int begin, unsigned int length, const char** list, int mode)
{
    unsigned int guess, found, search;

    /* If the word contain 0 letters, then a match is already found */
    found = (length < 1);

    guess = 0;

    /* Search for a match */
    if (mode)
        while (!found && *(list[guess]) != '\n') {
            found = (length == strlen(list[guess]));
            for (search = 0; (search < length) && found; search++)
                found = (*(argument + begin + search) == *(list[guess] + search));
            guess++;
        }
    else {
        while (!found && *(list[guess]) != '\n') {
            found = 1;
            for (search = 0; (search < length) && found; search++)
                found = (*(argument + begin + search) == *(list[guess] + search));
            guess++;
        }
    }

    if (found)
        return guess;
    else
        return -1;
}

// Sends a position-specific refusal message to ch when GET_POS(ch) is below a command's
// minimum_position.
void report_wrong_position(const struct char_data* ch)
{
    switch (GET_POS(ch)) {
    case POSITION_DEAD:
        send_to_char("Lie still; you are DEAD!!! :-( \n\r", ch);
        break;

    case POSITION_INCAP:
        send_to_char("You are in a pretty bad shape, unable to do anything!\n\r", ch);
        break;

    case POSITION_STUNNED:
        send_to_char("All you can do right now is think about the stars!\n\r", ch);
        break;

    case POSITION_SLEEPING:
        send_to_char("In your dreams, or what?\n\r", ch);
        break;

    case POSITION_RESTING:
        send_to_char("Nah... You feel too relaxed to do that..\n\r", ch);
        break;

    case POSITION_SITTING:
        send_to_char("Maybe you should get on your feet first?\n\r", ch);
        break;

    case POSITION_FIGHTING:
        send_to_char("No way!  You're fighting for your life!\n\r", ch);
        break;
    }
}

// Sets this target to TARGET_CHAR pointing at ch (recording abs_number, or -1 if null).
void target_data::set_character(struct char_data* ch)
{
    ptr.ch = ch;
    ch_num = ch ? ch->abs_number : -1;
    type = TARGET_CHAR;
}

// Returns any pooled TARGET_TEXT block and resets this target to TARGET_NONE.
void target_data::cleanup()
{
    if (type == TARGET_TEXT)
        put_to_txt_block_pool(ptr.text);
    ptr.other = 0;
    type = TARGET_NONE;
    ch_num = 0;
}

// Deep-copies t2 (allocating a fresh pooled txt_block for TARGET_TEXT) after cleanup.
void target_data::operator=(target_data t2)
{
    cleanup();
    if (t2.type == TARGET_TEXT) {
        ptr.text = get_from_txt_block_pool();
        strcpy(ptr.text->text, t2.ptr.text->text);
    } else
        ptr.other = t2.ptr.other;

    type = t2.type;
    ch_num = t2.ch_num;
    choice = t2.choice;
}

// Returns 1 if type, ptr.other, and ch_num all match t2, else 0.
int target_data::operator==(target_data t2)
{
    if ((type == t2.type) && (ptr.other == t2.ptr.other) && (ch_num == t2.ch_num))
        return 1;

    return 0;
}

/*
 * The procedure takes the mask of ==possible== arguments,
 * assumes that they are not satisfied, and suggests
 * the correct usage to ch.
 */
void report_wrong_target(const struct char_data* ch, int mask, char has_arg)
{
    if (IS_SET(mask, TAR_TEXT_ALL)) {
        send_to_char("Strange. Please report to gods what you just did (1).\n\r",
            ch);
        return;
    }

    /* first, some argument exists. */
    if (has_arg) {
        if (IS_SET(mask, TAR_TEXT)) {
            send_to_char("Strange. You need a better argument for this.\n\r", ch);
            return;
        }

        if (IS_SET(mask, TAR_ALL)) {
            send_to_char("You need to do this to \"all\"\n\r", ch);
            return;
        }

        if (IS_SET(mask, TAR_CHAR_WORLD)) {
            send_to_char("Nobody by that name.\n\r", ch);
            return;
        }

        if (IS_SET(mask, TAR_CHAR_ROOM)) {
            send_to_char("Nobody here by that name.\n\r", ch);
            return;
        }

        if (IS_SET(mask, TAR_FIGHT_VICT)) {
            send_to_char("You need to fight somebody for this.\n\r", ch);
            return;
        }

        if (IS_SET(mask, TAR_OBJ_ROOM)) {
            send_to_char("Nothing here by that name.\n\r", ch);
            return;
        }

        if (IS_SET(mask, TAR_OBJ_INV)) {
            send_to_char("You don't have that.\n\r", ch);
            return;
        }

        if (IS_SET(mask, TAR_OBJ_EQUIP)) {
            send_to_char("You are not wearing that.\n\r", ch);
            return;
        }

        if (IS_SET(mask, TAR_OBJ_WORLD)) {
            send_to_char("There is nothing by that name.\n\r", ch);
            return;
        }

        if (IS_SET(mask, TAR_GOLD)) {
            send_to_char("You can do that with money only.\n\r", ch);
            return;
        }

        if (IS_SET(mask, TAR_DIR_NAME)) {
            send_to_char("Nothing here by that name.\n\r", ch);
            return;
        }

        if (IS_SET(mask, TAR_DIR_WAY)) {
            send_to_char("What direction is that?\n\r", ch);
            return;
        }

        if (IS_SET(mask, TAR_SELF_ONLY)) {
            send_to_char("You can do it to yourself only.\n\r", ch);
            return;
        }

        if (IS_SET(mask, TAR_IGNORE)) {
            send_to_char("Strange. Please report to gods what you just did (2).\n\r",
                ch);
            return;
        }
    } else { /* no argument */
        if (IS_SET(mask, TAR_NONE_OK)) {
            send_to_char("Strange. Please report to gods what you just did (3).\n\r", ch);
            return;
        }
        if (IS_SET(mask, TAR_TEXT)) {
            send_to_char("You need some argument here.\n\r", ch);
            return;
        }
        if (IS_SET(mask, TAR_FIGHT_VICT)) {
            send_to_char("Your victim is not here!\n\r", ch);
            return;
        }
        if (IS_SET(mask, TAR_SELF) || IS_SET(mask, TAR_SELF_ONLY)) {
            send_to_char("You can do that to self only.\n\r", ch);
            return;
        }
        if (IS_SET(mask, TAR_IGNORE)) {
            send_to_char("You need no argument here.\n\r", ch);
            return;
        }
    }
    send_to_char("You can not do it this way.\n\r", ch);
    return;
}

int target_check_one(struct char_data* ch, int mask, const struct target_data* t1)
/*
 * mask is the mask of possible targets,
 * t1 carries the target to check,
 * the proc returns the target status, or 0 if wrong target
 */
{
    int tmp;

    if (t1->type == TARGET_OTHER || t1->type == TARGET_VALUE || t1->type == TARGET_IGNORE)
        return 1;

    if (IS_SET(mask, TAR_IGNORE))
        return TAR_IGNORE;

    if (t1->type == TARGET_NONE) {
        if (IS_SET(mask, TAR_NONE_OK))
            return TAR_NONE_OK;
        if (IS_SET(mask, TAR_IGNORE))
            return TAR_IGNORE;
        return 0;
    }

    if (t1->type == TARGET_CHAR) {
        if (!char_exists(t1->ch_num))
            return 0;
        if (IS_SET(mask, TAR_SELF_NONO) && (t1->ptr.ch == ch))
            return 0;

        if (IS_SET(mask, TAR_SELF_ONLY) && (t1->ptr.ch == ch))
            return TAR_SELF_ONLY;
        if (IS_SET(mask, TAR_SELF) && (t1->ptr.ch == ch))
            return TAR_SELF;

        if (IS_SET(mask, TAR_FIGHT_VICT) && (t1->ptr.ch == ch->specials.fighting)
            && (t1->ptr.ch->in_room == ch->in_room))
            return TAR_FIGHT_VICT;

        if (!CAN_SEE(ch, t1->ptr.ch, (IS_SET(mask, TAR_DARK_OK)) ? 1 : 0) && (t1->ptr.ch != ch))
            return 0;

        if (IS_SET(mask, TAR_CHAR_ROOM) && (t1->ptr.ch->in_room == ch->in_room))
            return TAR_CHAR_ROOM;

        if (IS_SET(mask, TAR_CHAR_WORLD))
            return TAR_CHAR_WORLD;

        return 0;
    }

    if (t1->type == TARGET_OBJ) {
        if (!t1->ptr.obj)
            return 0;

        if (IS_SET(mask, TAR_OBJ_ROOM) && (t1->ptr.obj->in_room == ch->in_room))
            return TAR_OBJ_ROOM;
        if (IS_SET(mask, TAR_OBJ_EQUIP)) {
            for (tmp = 0; tmp < MAX_WEAR; tmp++)
                if (ch->equipment[tmp] == t1->ptr.obj)
                    return TAR_OBJ_EQUIP;
        }
        if (IS_SET(mask, TAR_OBJ_INV) && (t1->ptr.obj->carried_by == ch))
            return TAR_OBJ_INV;

        if (IS_SET(mask, TAR_OBJ_WORLD))
            return TAR_OBJ_WORLD;

        return 0;
    }
    if (t1->type == TARGET_TEXT) {
        if (!t1->ptr.text)
            return 0;

        if (IS_SET(mask, TAR_TEXT))
            return TAR_TEXT;
        if (IS_SET(mask, TAR_TEXT_ALL))
            return TAR_TEXT_ALL;

        return 0;
    }
    if ((t1->type == TARGET_OTHER) || (t1->type == TARGET_DIR) || (t1->type == TARGET_ALL) || (t1->type == TARGET_GOLD) || (t1->type == TARGET_VALUE))
        /* these are not checked */
        return mask;

    return mask;
}

char* target_from_word(struct char_data* ch, char* argument, int mask, struct target_data* t1)
/*
 * This one tries to take a target from argument string.
 * Possible targets are determined from the mask argument.
 * Returns the target in t1 and the remaining string as return value
 */
{
    int tmp, arg_i, tmpvalue;
    char word[MAX_INPUT_LENGTH];
    struct char_data* tmpch;
    struct obj_data* tmpobj;

    /***************************************************
    Okay, here we parse the argument line for two targets, if they are
    there. Priority is, from the highest.
    For no argument:
    TAR_NONE_OK, TARGET_IGNORE
    TAR_FIGHT_VICT
    TAR_SELF, TARGET_SELF_ONLY

    For some argument:
    TAR_TEXT_ALL - sends the whole line as a text argument, as for narrate.
    TAR_TEXT
    TARGET_ALL
    TAR_GOLD
    TAR_CHAR_ROOM
    TAR_CHAR_WORLD
    TAR_OBJ_ROOM
    TAR_OBJ_INV
    TAR_OBJ_EQUIP
    TAR_OBJ_WORLD
    TAR_DIRECTION (NAME, then WAY)
    TAR_VALUE
    **************************************************/

    arg_i = 0;
    while (argument[arg_i] && (argument[arg_i] <= ' '))
        arg_i++;
    t1->ptr.other = 0;
    t1->type = TARGET_NONE;
    t1->choice = TAR_IGNORE;
    t1->ch_num = 0;

    if (IS_SET(mask, TAR_TEXT_ALL)) {
        t1->ptr.text = get_from_txt_block_pool();
        strcpy(GET_TARGET_TEXT(t1), argument + arg_i);
        t1->type = TARGET_TEXT;
        t1->choice = TAR_TEXT_ALL;
        return argument + strlen(argument);
    }

    if (IS_SET(mask, TAR_IGNORE))
        return argument + arg_i;

    if (!argument[arg_i]) {
        if (IS_SET(mask, TAR_NONE_OK))
            return argument + arg_i;
        else if (IS_SET(mask, TAR_FIGHT_VICT) && (ch->specials.fighting)) {
            t1->ptr.ch = ch->specials.fighting;
            t1->ch_num = ch->specials.fighting->abs_number;
            t1->type = TARGET_CHAR;
            t1->choice = TAR_FIGHT_VICT;
            return argument + arg_i;
        } else if (IS_SET(mask, TAR_SELF) || IS_SET(mask, TAR_SELF_ONLY)) {
            t1->ptr.ch = ch;
            t1->ch_num = ch->abs_number;
            t1->type = TARGET_CHAR;
            t1->choice = TAR_SELF;
            return argument + arg_i;
        }
        if (IS_SET(mask, TAR_IGNORE))
            return argument;

        return 0;
    }

    // Parse the first token (optional leading digit prefix, quoted phrase, or word).
    // Bug: after parsing leading digits for TAR_GOLD, arg_i is not advanced past whitespace,
    // so inputs like "10 gold" leave word empty and fail to match "gold".
    tmpvalue = 0;
    tmp = arg_i;
    while (isdigit(argument[arg_i])) {
        tmpvalue = tmpvalue * 10 + argument[arg_i] - (int)('0');
        arg_i++;
    }
    if (argument[arg_i] == '.') {
        arg_i = tmp;
        tmpvalue = 0;
    }

    if (argument[arg_i] == '\'') {
        for (tmp = 0, arg_i++; argument[arg_i] && (argument[arg_i] != '\'');
             tmp++, arg_i++)
            word[tmp] = argument[arg_i];
        word[tmp] = 0;

        if (argument[arg_i] == '\'')
            arg_i++;
    } else {
        for (tmp = 0; argument[arg_i] && (argument[arg_i] > ' ');
             tmp++, arg_i++)
            word[tmp] = argument[arg_i];
        word[tmp] = 0;
    }

    if (IS_SET(mask, TAR_TEXT)) {
        t1->ptr.text = get_from_txt_block_pool();
        strcpy(GET_TARGET_TEXT(t1), word);
        t1->type = TARGET_TEXT;
        t1->choice = TAR_TEXT;
        return argument + arg_i;
    }
    if (IS_SET(mask, TAR_ALL) && !strcmp(word, "all")) {
        t1->type = TARGET_ALL;
        t1->ch_num = 0;
        t1->choice = TAR_ALL;
        return argument + arg_i;
    }
    // Match currency amounts (gold/silver/copper) in copper units.
    if (IS_SET(mask, TAR_GOLD) && tmpvalue && !strcmp(word, "gold")) {
        t1->type = TARGET_GOLD;
        t1->ch_num = tmpvalue * COPP_IN_GOLD;
        t1->choice = TAR_GOLD;
        return argument + arg_i;
    }
    if (IS_SET(mask, TAR_GOLD) && tmpvalue && !strcmp(word, "silver")) {
        t1->type = TARGET_GOLD;
        t1->ch_num = tmpvalue * COPP_IN_SILV;
        t1->choice = TAR_GOLD;
        return argument + arg_i;
    }
    if (IS_SET(mask, TAR_GOLD) && tmpvalue && !strcmp(word, "copper")) {
        t1->type = TARGET_GOLD;
        t1->ch_num = tmpvalue;
        t1->choice = TAR_GOLD;
        return argument + arg_i;
    }
    if (IS_SET(mask, TAR_CHAR_ROOM)) {
        tmpch = get_char_room_vis(ch, word, (IS_SET(mask, TAR_DARK_OK)) ? 1 : 0);
        if (tmpch) {
            t1->ptr.ch = tmpch;
            t1->ch_num = tmpch->abs_number;
            t1->type = TARGET_CHAR;
            t1->choice = TAR_CHAR_ROOM;
            return argument + arg_i;
        }
    }
    if (IS_SET(mask, TAR_CHAR_WORLD)) {
        tmpch = get_char_vis(ch, word, (IS_SET(mask, TAR_DARK_OK)) ? 1 : 0);
        if (tmpch) {
            t1->ptr.ch = tmpch;
            t1->ch_num = tmpch->abs_number;
            t1->choice = TAR_CHAR_WORLD;
            t1->type = TARGET_CHAR;
            return argument + arg_i;
        }
    }
    if (IS_SET(mask, TAR_OBJ_ROOM)) {
        tmpobj = get_obj_in_list(word, world[ch->in_room].contents);
        if (tmpobj) {
            t1->ptr.obj = tmpobj;
            t1->ch_num = 0;
            t1->type = TARGET_OBJ;
            t1->choice = TAR_OBJ_ROOM;
            return argument + arg_i;
        }
    }
    if (IS_SET(mask, TAR_OBJ_INV)) {
        tmpobj = get_obj_in_list(word, ch->carrying);
        if (tmpobj) {
            t1->ptr.obj = tmpobj;
            t1->ch_num = 0;
            t1->type = TARGET_OBJ;
            t1->choice = TAR_OBJ_INV;
            return argument + arg_i;
        }
    }
    if (IS_SET(mask, TAR_OBJ_EQUIP)) {
        for (tmp = 0; tmp < MAX_WEAR; tmp++)
            if (ch->equipment[tmp] && isname(word, ch->equipment[tmp]->name)) {
                t1->ptr.obj = ch->equipment[tmp];
                t1->ch_num = 0;
                t1->type = TARGET_OBJ;
                t1->choice = TAR_OBJ_EQUIP;
                return argument + arg_i;
            }
    }
    if (IS_SET(mask, TAR_OBJ_WORLD)) {
        tmpobj = get_obj(word);
        if (tmpobj) {
            t1->ptr.obj = tmpobj;
            t1->ch_num = 0;
            t1->type = TARGET_OBJ;
            t1->choice = TAR_OBJ_WORLD;
            return argument + arg_i;
        }
    }
    if (IS_SET(mask, TAR_DIR_NAME)) {
        for (tmp = 0; tmp < NUM_OF_DIRS; tmp++)
            if (EXIT(ch, tmp) && !str_cmp(EXIT(ch, tmp)->keyword, word)) {
                t1->ch_num = tmp;
                t1->type = TARGET_DIR;
                t1->choice = TAR_DIR_NAME;
                return argument + arg_i;
            }
    }
    if (IS_SET(mask, TAR_DIR_WAY)) {
        for (tmp = 0; tmp < NUM_OF_DIRS; tmp++)
            if (!strncmp(dirs[tmp], word, strlen(word))) {
                t1->ch_num = tmp;
                t1->type = TARGET_DIR;
                t1->choice = TAR_DIR_WAY;
                return argument + arg_i;
            }
    }
    if (IS_SET(mask, TAR_VALUE) && (isdigit(*word) || (*word == '-'))) {
        tmp = atoi(word);
        t1->ch_num = tmp;
        t1->type = TARGET_VALUE;
        t1->choice = TAR_VALUE;
        return argument + arg_i;
    }

    /* wrong target */
    return 0;
}

// Re-validates pre-parsed delayed-command targets t1 and t2 against cmd_info[cmd] as
// target_check() does, with extra_second_target_mask added to every second-target mask
// the command tries.
static int target_check_with_extra_second_target_mask(struct char_data* ch, int cmd,
    const struct target_data* t1, const struct target_data* t2, int extra_second_target_mask)
{
    struct command_info* this_command;
    int tmp, tc, res, last_tc, check, last_check;

    this_command = &cmd_info[cmd];
    last_check = last_tc = check = res = 0;

    for (tc = 0; tc < 32; tc++) {
        if (cmd_info[cmd].target_mask[tc]) {
            check = target_check_one(ch, 1 << tc, t1);

            if (check) {
                const int second_target_mask
                    = cmd_info[cmd].target_mask[tc] | extra_second_target_mask;
                res = target_check_one(ch, second_target_mask, t2) != 0;
                last_check = check;
                last_tc = tc;
            } else
                res = 0;

            if (res)
                return 1;
        }
    }

    if (!last_check) { /* couldn't parse the first argument */
        for (tc = 0, tmp = 0; tc < 32; tc++)
            if (cmd_info[cmd].target_mask[tc])
                tmp |= 1 << tc;

        if (t1->type != TARGET_OTHER)
            tmp = t1->choice;

        report_wrong_target(ch, tmp, (t1->type == TARGET_NONE) ? 0 : 1);
    } else {
        if (t2->type != TARGET_OTHER)
            tmp = t2->choice;
        else
            tmp = cmd_info[cmd].target_mask[last_tc];

        report_wrong_target(ch, tmp, (t2->type == TARGET_NONE) ? 0 : 1);
    }

    return 0;
}

// Re-validates pre-parsed delayed-command targets t1 and t2 against cmd_info[cmd].
// Reports a target error and returns 0 if no mask entry matches, else returns 1.
int target_check(struct char_data* ch, int cmd, const struct target_data* t1,
    const struct target_data* t2)
{
    return target_check_with_extra_second_target_mask(ch, cmd, t1, t2, 0);
}

int delayed_command_target_check(char_data* character, const waiting_type* delayed_command)
{
    if (character == nullptr || delayed_command == nullptr) {
        log("SYSERR: delayed_command_target_check called with a null character or delayed "
            "command.");
        return 0;
    }

    int extra_second_target_mask = 0;
    const int spell_index = delayed_command->subcmd;
    const bool is_spell_cast
        = delayed_command->cmd == CMD_CAST && spell_index > 0 && spell_index < MAX_SKILLS;
    if (is_spell_cast) {
        // Only sight carries over: do_cast re-checks location rules and names its own reason.
        extra_second_target_mask = skills[spell_index].targets & TAR_DARK_OK;
    }

    return target_check_with_extra_second_target_mask(character, delayed_command->cmd,
        &delayed_command->targ1, &delayed_command->targ2, extra_second_target_mask);
}

// Parses argument into t1 and t2 according to cmd_info[cmd].target_mask.
// Sends a usage hint via report_wrong_target and returns 0 on failure, else returns 1.
int target_parser(struct char_data* ch, int cmd, char* argument,
    struct target_data* t1, struct target_data* t2)
{
    struct command_info* this_command;
    int tmp, tc, res, last_tc = 0, target_modif;
    char *newarg, *last_newarg;

    this_command = &cmd_info[cmd];

    t1->ptr.other = 0;
    t1->type = TARGET_NONE;
    t1->ch_num = 0;
    t2->ptr.other = 0;
    t2->type = TARGET_NONE;
    t2->ch_num = 0;

    /** Selecting TARGET1  **/
    target_modif = 0;
    newarg = last_newarg = NULL;

    if (cmd_info[cmd].target_mask[20])
        target_modif = TAR_DARK_OK;
    if (cmd_info[cmd].target_mask[21])
        target_modif |= TAR_IN_OTHER;
    for (tc = 0; tc < 32; tc++)
        if (cmd_info[cmd].target_mask[tc]) {
            newarg = target_from_word(ch, argument, (1 << tc) | target_modif, t1);

            if (newarg) {
                res = (target_from_word(ch, newarg, cmd_info[cmd].target_mask[tc], t2) != 0);
                last_newarg = newarg;
                last_tc = tc;
            } else
                res = 0;

            if (res)
                return 1;
        }
    if (!last_newarg) { /* could not parse the first argument */
        while (*argument && (*argument <= ' '))
            argument++;
        for (tc = 0, tmp = 0; tc < 32; tc++)
            if (cmd_info[cmd].target_mask[tc])
                tmp |= (1 << tc);
        report_wrong_target(ch, tmp, (*argument) ? 1 : 0);
    } else
        report_wrong_target(ch, cmd_info[cmd].target_mask[last_tc],
            (*last_newarg) ? 1 : 0);
    return 0;
}

// Expands a matching leading alias keyword from ch->specials.alias in line, truncating
// the result to MAX_INPUT_LENGTH - 1 bytes.
void replace_aliases(const struct char_data* ch, char* line)
{
    char new_line[MAX_INPUT_LENGTH * 2];
    int begin, tmp;
    struct alias_list* list;

    for (begin = 0; (*(line + begin) == ' '); begin++)
        ;
    new_line[0] = 0;

    if (ch->specials.alias) {
        for (list = ch->specials.alias; list; list = list->next) {
            tmp = strlen(list->keyword);
            if (!strncmp(line + begin, list->keyword, tmp) && *(line + begin + tmp) <= ' ')
                break;
        }
        if (list) {
            strcpy(new_line, list->command);
            begin += strlen(list->keyword);
        }
    }

    strcat(new_line, line + begin);
    new_line[MAX_INPUT_LENGTH - 1] = 0;
    strcpy(line, new_line);
}

// Copies text into out_buffer with only A-Z lowercased, cut to fit with room for the terminator.
static void copy_lowercased(std::string_view text, char (&out_buffer)[MAX_INPUT_LENGTH])
{
    const std::size_t copied_length
        = std::min(text.size(), static_cast<std::size_t>(MAX_INPUT_LENGTH - 1));
    std::transform(text.begin(), text.begin() + copied_length, out_buffer,
        [](char character) -> char { return static_cast<char>(LOWER(character)); });
    out_buffer[copied_length] = '\0';
}

void command_interpreter(struct char_data* ch, char* argument_chr,
    struct waiting_type* argument_wtl)
{
    int look_at, cmd, subcmd, begin, mode, may_not_perform;
    char argument[MAX_INPUT_LENGTH];
    char local_buf[MAX_INPUT_LENGTH];
    char* argument_raw = "";
    struct waiting_type *argument_info, interp_argument_info;
    extern int no_specials;

    bzero((char*)&interp_argument_info, sizeof(waiting_type));
    look_at = begin = mode = subcmd = 0;

    /* should only happen if someone other than ch causes this function call */
    if (ch->delay.wait_value > 0) {
        send_to_char("You are busy with something else.\n\r", ch);
        return;
    }

    if (argument_wtl) {
        argument_info = argument_wtl;
        argument_raw = "";
        mode = 1;
    } else {
        if (argument_chr == nullptr) {
            const std::string message
                = std::string("SYSERR: ") + __func__ + ": called with a null command line";
            log(message.c_str());
            return;
        }
        argument_raw = argument_chr;
        argument_info = &interp_argument_info;
        mode = 0;
        /* are they AFK? remove the flag */
        if (IS_SET(PLR_FLAGS(ch), PLR_ISAFK)) {
            REMOVE_BIT(PLR_FLAGS(ch), PLR_ISAFK);
            send_to_char("You return to your keyboard.\n\r", ch);

            // Let Big Brother know that the character is back.
            game_rules::big_brother& bb_instance = game_rules::big_brother::instance();
            bb_instance.on_character_returned(ch);
        }
    }

    /* there's nothing special going on with this guy */
    if (!mode) {
        const std::string_view raw_line = view_terminated_text(argument_raw, MAX_INPUT_LENGTH);
        const typed_line parsed = parse_typed_line(raw_line);

        // Handlers receive a pointer into this copy of the line, so it stays a terminated buffer.
        bzero(argument, MAX_INPUT_LENGTH);
        const std::size_t copied_length
            = std::min(parsed.text.size(), static_cast<std::size_t>(MAX_INPUT_LENGTH - 1));
        std::copy_n(parsed.text.begin(), copied_length, argument);

        /* Use do_shape level */
        if (parsed.starts_with_shape_marker && (GET_LEVEL(ch) >= cmd_info[CMD_SHAPE].minimum_level) && !(RETIRED(ch))) {
            shape_center(ch, argument + 1);
            return;
        }

        /*
         * Already shaping.  Don't check for retirement.  If they're in here
         * somehow they have to be able to get out.
         */
        if ((ch->specials.position == POSITION_SHAPING) && (GET_LEVEL(ch) >= cmd_info[CMD_SHAPE].minimum_level)) { /* do_shape */
            shape_center(ch, argument_raw);
            return;
        }

        // A shortcut's handler receives the whole line with the shortcut character replaced by a
        // space; a word's handler receives the text after the word.
        if (parsed.kind == typed_line_kind::BLANK) {
            return;
        } else if (parsed.kind == typed_line_kind::SAY_SHORTCUT) {
            cmd = CMD_SAY;
            argument[0] = ' ';
        } else if (parsed.kind == typed_line_kind::WIZNET_SHORTCUT) {
            cmd = CMD_WIZNET;
            argument[0] = ' ';
        } else if (parsed.kind == typed_line_kind::EMOTE_SHORTCUT) {
            cmd = CMD_EMOTE;
            argument[0] = ' ';
        } else {
            cmd = find_command_number(parsed.command_word, COMMAND_NAMES);
            look_at = static_cast<int>(std::min(parsed.command_word.size(), copied_length));
        }
    } else {
        /* A delayed or program-called command has no typed text: its specials and handler are
         * given an empty argument. */
        argument[0] = '\0';

        /* if you're hazed, you have a 10% chance of forgetting targ1 */
        if (IS_AFFECTED(ch, AFF_HAZE))
            if (!number(0, 9)) {
                argument_info->targ1.cleanup();
                argument_info->targ2.cleanup();
            }

        cmd = argument_info->cmd;
        subcmd = argument_info->subcmd;
        if (!delayed_command_target_check(ch, argument_info)) {
            return;
        }
    }

    /* lacking minimum level requirement */
    if (cmd > 0 && GET_LEVEL(ch) < cmd_info[cmd].minimum_level)
        cmd = -1;

    /* retired players can't use this command */
    if (cmd > 0 && !cmd_info[cmd].retired_allowed && RETIRED(ch))
        cmd = -1;

    if (cmd <= 0) {
        /* Only a typed word can name a social (find_action takes an empty one for whichever
         * social it tries first). */
        subcmd = -1;
        if (!mode) {
            const std::string_view social_word = read_social_word(argument + begin);
            copy_lowercased(social_word, local_buf);
            subcmd = find_action(local_buf);
        }
        if (subcmd >= 0)
            cmd = CMD_SOCIAL;
        else
            cmd = -1;
    }
    if (cmd <= 0) {
        send_to_char("Unrecognized command.\n\r", ch);
        return;
    }

    /*
     * unhide hiders; commands with CMD_MASK_NO_UNHIDE shouldn't
     * unhide people.  If someone snuck into a room (and therefore
     * has the small hide value and SNUCK_IN hide_flag), they
     * should not be unhidden if they're:
     *  - still hidden from their initial entrance
     *  - they're using the hide command
     * Additionally, since practi{c,s}e can be used to either list
     * information (a case that shouldn't unhide you) or cause your
     * character to do very noticeable, physical activity (a case
     * that should unhide you), we check for it specially.
     */
    if (cmd_info[cmd].minimum_position > POSITION_SLEEPING)
        if (!IS_SET(cmd_info[cmd].mask, CMD_MASK_NO_UNHIDE) && !(cmd == CMD_HIDE && IS_SET(ch->specials2.hide_flags, HIDING_SNUCK_IN)) && !((cmd == CMD_PRACTICE || cmd == CMD_PRACTISE) && !*(argument + begin + look_at)))
            stop_hiding(ch, TRUE);

    /* is ch frozen? imps can't be frozen.. */
    if (!IS_NPC(ch) && PLR_FLAGGED(ch, PLR_FROZEN) && GET_LEVEL(ch) < LEVEL_IMPL) {
        send_to_char("You try, but are restrained and cannot move...\n\r", ch);
        return;
    }

    /* now we execute the function */
    if (cmd > 0 && (cmd_info[cmd].command_pointer)) {
        const PerfCommandScope perf_command(cmd);
        /* are we in the right position? */
        if (GET_POS(ch) < cmd_info[cmd].minimum_position)
            report_wrong_position(ch);
        else {
            may_not_perform = 0;
            if (!mode) { /* Parse the target into ch->delay */
                argument_info->wait_value = 0;
                argument_info->cmd = cmd;
                argument_info->subcmd = (cmd == CMD_SOCIAL) ? subcmd : cmd_info[cmd].subcmd;
                may_not_perform = target_parser(ch, cmd, argument + begin + look_at,
                    &argument_info->targ1,
                    &argument_info->targ2);
                may_not_perform = !may_not_perform;
            }
            if (!no_specials && !may_not_perform) {
                /* A procedure that frees ch ends the command (special returns 1 for it), and the
                 * targets' procedures are not asked: argument_info can be ch's own delay. */
                freed_watch actor_watch(ch);
                may_not_perform |= special(ch, cmd, argument + begin + look_at,
                    SPECIAL_COMMAND, argument_info, NOWHERE);
                if (!actor_watch.freed()) {
                    // Skip SPECIAL_TARGET and block execution for CMD_SELL (crash workaround).
                    if (cmd != CMD_SELL) {
                        may_not_perform |= special(ch, cmd, argument + begin + look_at,
                            SPECIAL_TARGET, argument_info, NOWHERE);
                    } else {
                        may_not_perform = 1;
                    }
                }
            }

            /*
             * if the command has a target of TAR_CHAR_ROOM, a
             * move penalty applies.  this is to keep people from
             * spamming things like 'kill uruk' or 'pat uruk'
             */

            if (!may_not_perform) {
                /* execute the command */
                ((*cmd_info[cmd].command_pointer)(ch, argument + begin + look_at, argument_info, cmd,
                    mode ? subcmd : cmd_info[cmd].subcmd));
            }
        }
        if (!mode) {
            argument_info->targ1.cleanup();
            argument_info->targ2.cleanup();
        }
        return;
    }

    if (cmd > 0 && (cmd_info[cmd].command_pointer == 0))
        send_to_char("Sorry, but that command has yet to be implemented...\n\r", ch);
    else
        send_to_char("Huh?!?\n\r", ch);
}

void argument_interpreter(const char* argument, char* first_arg, char* second_arg)
{
    int look_at, found, begin;

    found = begin = 0;

    do {
        /* Find first non blank */
        for (; *(argument + begin) == ' '; begin++)
            ;

        /* Find length of first word */
        for (look_at = 0; *(argument + begin + look_at) > ' '; look_at++)
            /* Make all letters lower case, AND copy them to first_arg */
            *(first_arg + look_at) = LOWER(*(argument + begin + look_at));

        *(first_arg + look_at) = '\0';
        begin += look_at;
    } while (fill_word(first_arg));

    do {
        /* Find first non blank */
        for (; *(argument + begin) == ' '; begin++)
            ;

        /* Find length of first word */
        for (look_at = 0; *(argument + begin + look_at) > ' '; look_at++)
            /* Make all letters lower case, AND copy them to second_arg */
            *(second_arg + look_at) = LOWER(*(argument + begin + look_at));

        *(second_arg + look_at) = '\0';
        begin += look_at;
    } while (fill_word(second_arg));
}

int is_number(const char* str)
{
    int look_at;

    if (*str == '\0')
        return (0);

    for (look_at = 0; *(str + look_at) != '\0'; look_at++)
        if ((*(str + look_at) < '0') || (*(str + look_at) > '9'))
            return 0;

    return 1;
}

char* one_argument(char* argument, char* first_arg)
/*
 * find the first sub-argument of a string, return pointer to first char
 * in primary argument, following the sub-arg
 */
{
    int found, begin, look_at;

    found = begin = 0;

    do {
        // Bug: passes signed char to isspace (UB on Latin-1 bytes).
        for (; isspace(*(argument + begin)); begin++)
            ;

        /* Find length of first word */
        /* Make all letters lower case, AND copy them to first_arg */
        if (*(argument + begin) == '\'') {
            /* A word that opens with a quote comes back empty, with only the quote consumed. */
            *first_arg = '\0';
            look_at = 1;
        } else {
            for (look_at = 0; *(argument + begin + look_at) > ' '; look_at++)
                *(first_arg + look_at) = LOWER(*(argument + begin + look_at));
        }

        *(first_arg + look_at) = '\0';
        begin += look_at;
    } while (fill_word(first_arg));

    return (argument + begin);
}

int fill_word(char* argument)
{
    return (search_block(argument, fill, TRUE) >= 0);
}

int is_abbrev(const char* arg1, const char* arg2)
/* determine if a given string is an abbreviation of another string */
{
    if (!*arg1)
        return (0);

    for (; *arg1; arg1++, arg2++)
        if (LOWER(*arg1) != LOWER(*arg2))
            return (0);

    return (1);
}

void half_chop(const char* string, char* arg1, char* arg2)
{
    // Bug: passes signed char to isspace (UB on Latin-1 bytes).
    for (; isspace(*string); string++)
        ;

    if (*string == '\'') {
        for (string++; (*string != '\'') && *string; string++, arg1++)
            *arg1 = *string;

        if (*string == '\'')
            string++;
    } else
        for (; !isspace(*string) && *string; string++, arg1++)
            *arg1 = *string;

    *arg1 = '\0';

    for (; isspace(*string); string++)
        ;

    for (; (*arg2 = *string); string++, arg2++)
        ;
}

void* virt_program_number(int);

int activate_char_special(char_data* character, char_data* victim, int cmd, char* argument,
    int callflag, waiting_type* wait_data, int in_room)
{
    special_func tmp_func;

    if (IS_MOB(character) && mob_index && character->nr <= top_of_mobt) { /* a mob with no index entry has no program */
        tmp_func = mob_index[character->nr].func;
        if (tmp_func && (IS_SET(character->specials2.act, MOB_SPEC) && !no_specials)) {
            if (tmp_func(character, victim, cmd, argument, callflag, wait_data)) {
                return 1;
            }
        } else if (character->specials.store_prog_number) {
            tmp_func = (special_func)virt_program_number(character->specials.store_prog_number);
            if (tmp_func && tmp_func(character, victim, cmd, argument, callflag, wait_data)) {
                return 1;
            }
        } else if (character->specials.union1.prog_number) {
            if (intelligent(character, victim, cmd, argument, callflag, wait_data)) {
                return 1;
            }
        }
    } else if (!IS_NPC(character) && character->specials.store_prog_number) {
        tmp_func = (special_func)virt_program_number(character->specials.store_prog_number);
        if (tmp_func && tmp_func(character, victim, cmd, argument, callflag, wait_data)) {
            return 1;
        }
    }

    return 0;
}

void* virt_obj_program_number(int);

// Invokes host's object special procedure (obj_index[item_number].func, else
// obj_flags.prog_number). Returns 1 if handled, 0 otherwise.
int activate_obj_special(struct obj_data* host, struct char_data* ch, int cmd,
    char* arg, int callflag, struct waiting_type* wtl)
{
    SPECIAL(*tmpfunc);

    if ((void*)(obj_index[host->item_number].func)) {
        if ((*obj_index[host->item_number].func)((struct char_data*)(host), ch, cmd, arg, callflag, wtl))
            return 1;
    } else if (host->obj_flags.prog_number) {
        tmpfunc = (SPECIAL(*))virt_obj_program_number(host->obj_flags.prog_number);
        if (tmpfunc((char_data*)(host), ch, cmd, arg, callflag, wtl))
            return 1;
    }
    return 0;
}

int special(struct char_data* ch, int cmd, char* arg, int callflag,
    struct waiting_type* wtl, int in_room)
{
    int j, remote_mode;
    struct char_data* tmpch;

    if (in_room != ch->in_room)
        remote_mode = 1;
    else
        remote_mode = 0;

    if (in_room == NOWHERE) {
        in_room = ch->in_room;
        remote_mode = 0;
    }

    if (in_room == NOWHERE)
        return FALSE;

    /* Any procedure can free ch, its own host or anyone or anything else here (a death, a script
     * it sets off). Once ch is gone no other procedure is offered the command, and wtl, which can
     * be ch's own delay, is not read again. */
    freed_watch actor_watch(ch);

    if (callflag == SPECIAL_DEATH) {
        /* in this case, specials are called on ch itself */
        if (activate_char_special(ch, ch, cmd, arg, callflag, wtl, in_room))
            return 1;
        if (actor_watch.freed()) {
            return 1;
        }
        return 0;
    }

    if ((callflag == SPECIAL_TARGET) || (callflag == SPECIAL_DAMAGE)) { /* instead of room, checking targets */
        if (!wtl)
            return 0;

        /* The first target's procedure can free an object named as the second target. */
        obj_data* second_target_object = nullptr;
        if (wtl->targ2.type == TARGET_OBJ) {
            second_target_object = wtl->targ2.ptr.obj;
        }
        freed_watch second_target_object_watch(second_target_object);

        switch (wtl->targ1.type) {
        case TARGET_ROOM:
            if (!wtl->targ1.ptr.room)
                break;
            if ((void*)(wtl->targ1.ptr.room->funct))
                if ((*wtl->targ1.ptr.room->funct)(ch, 0, cmd, arg, callflag, 0))
                    return 1;
            break;

        case TARGET_OBJ:
            // Bug: dereferences wtl->targ1.ptr.obj without a null check and omits
            // obj_flags.prog_number dispatch (unlike activate_obj_special).
            if (wtl->targ1.ptr.obj->item_number < 0)
                break;
            if ((void*)(obj_index[wtl->targ1.ptr.obj->item_number].func))
                if ((*obj_index[wtl->targ1.ptr.obj->item_number].func)(wtl->targ1.ptr.ch, ch, cmd, arg, callflag, wtl))
                    return 1;
            break;

        case TARGET_CHAR:
            tmpch = wtl->targ1.ptr.ch;
            // Verify ch_num before dereferencing tmpch in case the target died since parsing
            // (callers passing a character must set ch_num; 0 checks character #0).
            if (!char_exists(wtl->targ1.ch_num))
                break;
            if (activate_char_special(tmpch, ch, cmd, arg, callflag, wtl, in_room))
                return 1;
            break;
        }
        if (actor_watch.freed()) {
            return 1;
        }

        switch (wtl->targ2.type) {
        case TARGET_ROOM:
            if (!wtl->targ2.ptr.room)
                break;
            if ((void*)(wtl->targ2.ptr.room->funct))
                if ((*wtl->targ2.ptr.room->funct)(ch, 0, cmd, arg, callflag, 0))
                    return 1;
            break;

        case TARGET_OBJ:
            if (second_target_object_watch.freed()) {
                break;
            }
            // Bug: dereferences wtl->targ2.ptr.obj without a null check and omits
            // obj_flags.prog_number dispatch (unlike activate_obj_special).
            if (wtl->targ2.ptr.obj->item_number < 0)
                break;
            if ((void*)(obj_index[wtl->targ2.ptr.obj->item_number].func))
                if ((*obj_index[wtl->targ2.ptr.obj->item_number].func)(wtl->targ2.ptr.ch, ch, cmd, arg, callflag, wtl))
                    return 1;
            break;

        case TARGET_CHAR:
            tmpch = wtl->targ2.ptr.ch;
            if (!char_exists(wtl->targ2.ch_num))
                break;
            if (activate_char_special(tmpch, ch, cmd, arg, callflag, wtl, in_room))
                return 1;
            break;
        }
        if (actor_watch.freed()) {
            return 1;
        }
        return 0;
    }

    room_data& room = world[in_room];

    /* special in room? */
    if (room.funct) {
        if ((*room.funct)(ch, ch, cmd, arg, callflag, 0)) {
            return 1;
        }
        if (actor_watch.freed()) {
            return 1;
        }
    }

    if (!remote_mode) {
        /* special in equipment list? */
        for (j = 0; j <= (MAX_WEAR - 1); j++) {
            obj_data* worn = ch->equipment[j];
            if (!worn || worn->item_number < 0) {
                continue;
            }
            if (activate_obj_special(worn, ch, cmd, arg, callflag, wtl)) {
                return 1;
            }
            if (actor_watch.freed()) {
                return 1;
            }
        }

        /* special in inventory? While an item is there the offer goes on from it, wherever its
         * procedure moved it; once it is freed, from the item that came after it, if ch still
         * carries that one. */
        obj_data* item = ch->carrying;
        while (item) {
            obj_data* following = item->next_content;
            freed_watch item_watch(item);
            if (item->item_number >= 0) {
                if (activate_obj_special(item, ch, cmd, arg, callflag, wtl)) {
                    return 1;
                }
                if (actor_watch.freed()) {
                    return 1;
                }
            }
            if (!item_watch.freed()) {
                item = item->next_content;
            } else if (is_on_content_list(ch->carrying, following)) {
                item = following;
            } else {
                item = nullptr;
            }
        }
    }

    /* special in mobile present? */
    char_data* person = room.people;
    while (person) {
        char_data* following = person->next_in_room;
        freed_watch person_watch(person);
        if (activate_char_special(person, ch, cmd, arg, callflag, wtl, in_room)) {
            return 1;
        }
        if (actor_watch.freed()) {
            return 1;
        }
        person = next_person_after_trigger(room, person, person_watch.freed(), following);
    }

    /* special in object present? */
    obj_data* object = room.contents;
    while (object) {
        obj_data* following = object->next_content;
        freed_watch object_watch(object);
        if (object->item_number >= 0 && obj_index[object->item_number].func) {
            const special_func object_procedure = obj_index[object->item_number].func;
            if (object_procedure(reinterpret_cast<char_data*>(object), ch, cmd, arg, callflag, wtl)) {
                return 1;
            }
            if (actor_watch.freed()) {
                return 1;
            }
        }
        object = next_content_after_trigger(room, object, object_watch.freed(), following);
    }

    return 0;
}

// Populates cmd_info[] with handler pointers, position/level minimums, subcommands,
// masks, and target rules during server boot.
void assign_command_pointers(void)
{
    int position;

    for (position = 0; position < MAX_CMD_LIST; position++)
        cmd_info[position].command_pointer = 0;

    COMMANDO(1, POSITION_STANDING, do_move, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(2, POSITION_STANDING, do_move, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(3, POSITION_STANDING, do_move, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(4, POSITION_STANDING, do_move, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(5, POSITION_STANDING, do_move, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(6, POSITION_STANDING, do_move, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(7, POSITION_STANDING, do_enter, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(8, POSITION_RESTING, do_exits, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, CMD_MASK_NO_UNHIDE);
    COMMANDO(9, POSITION_FIGHTING, do_flee, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(10, POSITION_RESTING, do_get, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(11, POSITION_RESTING, do_drink, 0, TRUE, SCMD_DRINK,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(12, POSITION_RESTING, do_eat, 0, TRUE, SCMD_EAT,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(13, POSITION_RESTING, do_wear, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(14, POSITION_RESTING, do_wield, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(15, POSITION_RESTING, do_look, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, CMD_MASK_NO_UNHIDE);
    COMMANDO(16, POSITION_DEAD, do_score, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, CMD_MASK_NO_UNHIDE);
    COMMANDO(17, POSITION_RESTING, do_say, 0, TRUE, 0,
        TAR_TEXT_ALL, FULL_TARGET, 1);
    COMMANDO(18, POSITION_RESTING, do_gen_com, 0, TRUE, SCMD_YELL,
        TAR_TEXT_ALL, FULL_TARGET, 0);
    COMMANDO(19, POSITION_RESTING, do_tell, 0, TRUE, SCMD_TELL,
        TAR_CHAR_WORLD | TAR_DARK_OK, TAR_TEXT_ALL, 0);
    COMMANDO(20, POSITION_DEAD, do_inventory, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, CMD_MASK_NO_UNHIDE);
    COMMANDO(21, POSITION_DEAD, do_quit, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(22, POSITION_DEAD, do_action, 0, TRUE, 0,
        TAR_CHAR_ROOM | TAR_NONE_OK, FULL_TARGET, 0);
    COMMANDO(23, POSITION_FIGHTING, do_hit, 0, TRUE, SCMD_HIT,
        FULL_TARGET, FULL_TARGET, CMD_MASK_MOVE_PENALTY);
    COMMANDO(24, POSITION_RESTING, do_insult, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(25, POSITION_DEAD, do_help, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, CMD_MASK_NO_UNHIDE);
    COMMANDO(26, POSITION_DEAD, do_who, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, CMD_MASK_NO_UNHIDE);
    COMMANDO(27, POSITION_DEAD, do_emote, 1, TRUE, 0,
        TAR_TEXT_ALL, FULL_TARGET, 0);
    COMMANDO(28, POSITION_SLEEPING, do_echo, LEVEL_AREAGOD, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(29, POSITION_SLEEPING, do_stand, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(30, POSITION_RESTING, do_sit, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(31, POSITION_RESTING, do_rest, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(32, POSITION_SLEEPING, do_sleep, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(33, POSITION_SLEEPING, do_wake, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(34, POSITION_SLEEPING, do_force, LEVEL_GOD + 1, FALSE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(35, POSITION_SLEEPING, do_trans, LEVEL_GOD + 1, FALSE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(36, POSITION_SLEEPING, do_board, 0, TRUE, SCMD_NEWS,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(37, POSITION_SLEEPING, do_equipment, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, CMD_MASK_NO_UNHIDE);
    COMMANDO(38, POSITION_STANDING, do_not_here, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(39, POSITION_STANDING, do_not_here, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(40, POSITION_STANDING, do_not_here, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(41, POSITION_STANDING, do_not_here, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(42, POSITION_RESTING, do_drop, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(43, POSITION_SLEEPING, do_goto, LEVEL_IMMORT, FALSE, 0,
        TAR_TEXT_ALL, FULL_TARGET, 0);
    COMMANDO(44, POSITION_RESTING, do_weather, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, CMD_MASK_NO_UNHIDE);
    COMMANDO(45, POSITION_SLEEPING, do_read, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(46, POSITION_STANDING, do_pour, 0, TRUE, SCMD_POUR,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(47, POSITION_RESTING, do_grab, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(48, POSITION_RESTING, do_remove, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(49, POSITION_RESTING, do_put, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(50, POSITION_DEAD, do_shutdown, LEVEL_GRGOD, FALSE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(51, POSITION_SLEEPING, do_save, LEVEL_GOD, FALSE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(52, POSITION_FIGHTING, do_hit, 0, TRUE, SCMD_HIT,
        FULL_TARGET, FULL_TARGET, CMD_MASK_MOVE_PENALTY);
    COMMANDO(53, POSITION_SLEEPING, do_petitio, LEVEL_GRGOD, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(54, POSITION_RESTING, do_give, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(55, POSITION_DEAD, do_quit, 0, TRUE, SCMD_QUIT,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(56, POSITION_DEAD, do_stat, 0, TRUE, 0,
        TAR_TEXT | TAR_NONE_OK, TAR_IGNORE, CMD_MASK_NO_UNHIDE);
    COMMANDO(57, POSITION_SLEEPING, do_rank, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, CMD_MASK_NO_UNHIDE);
    COMMANDO(58, POSITION_DEAD, do_time, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, CMD_MASK_NO_UNHIDE);
    COMMANDO(59, POSITION_DEAD, do_load, LEVEL_GOD, FALSE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(60, POSITION_DEAD, do_purge, LEVEL_GOD, FALSE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(61, POSITION_DEAD, do_shutdown, LEVEL_GRGOD - 1, FALSE, SCMD_SHUTDOWN,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(62, POSITION_STANDING, do_compare, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(63, POSITION_STANDING, do_wiztrack, LEVEL_GOD, FALSE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(64, POSITION_DEAD, do_gen_com, 0, TRUE, SCMD_SING,
        TAR_TEXT_ALL, FULL_TARGET, 0);
    COMMANDO(65, POSITION_RESTING, do_whisper, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(66, POSITION_FIGHTING, do_cast, 1, TRUE, 0,
        TAR_TEXT, FULL_TARGET, CMD_MASK_STAMINA_PENALTY);
    COMMANDO(67, POSITION_DEAD, do_at, LEVEL_GOD + 1, FALSE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(68, POSITION_RESTING, do_ask, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(69, POSITION_RESTING, do_order, 1, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(70, POSITION_RESTING, do_drink, 0, TRUE, SCMD_SIP,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(71, POSITION_RESTING, do_eat, 0, TRUE, SCMD_TASTE,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(72, POSITION_DEAD, do_snoop, LEVEL_AREAGOD, FALSE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(73, POSITION_RESTING, do_follow, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(74, POSITION_STANDING, do_rent, 1, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(75, POSITION_STANDING, do_not_here, 1, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(76, POSITION_DEAD, do_advance, LEVEL_GOD + 2, FALSE, 0,
        FULL_TARGET, FULL_TARGET, 0);

    COMMANDO(77, POSITION_SITTING, do_open, 0, TRUE, 0,
        TAR_OBJ_ROOM | TAR_OBJ_INV | TAR_OBJ_EQUIP, TAR_IGNORE, 0);
    ADD_TARGET(77, TAR_DIR_NAME, TAR_DIR_WAY | TAR_NONE_OK);

    COMMANDO(78, POSITION_SITTING, do_close, 0, TRUE, 0,
        TAR_OBJ_ROOM | TAR_OBJ_INV | TAR_OBJ_EQUIP, TAR_IGNORE, 0);
    ADD_TARGET(78, TAR_DIR_NAME, TAR_DIR_WAY | TAR_NONE_OK);

    COMMANDO(79, POSITION_SITTING, do_lock, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(80, POSITION_SITTING, do_unlock, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(81, POSITION_STANDING, do_leave, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(82, POSITION_RESTING, do_write, 1, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(83, POSITION_RESTING, do_grab, 1, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(84, POSITION_FIGHTING, do_flee, 1, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(85, POSITION_STANDING, do_sneak, 1, TRUE, 0,
        FULL_TARGET, FULL_TARGET, CMD_MASK_NO_UNHIDE);
    COMMANDO(86, POSITION_STANDING, do_hide, 1, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(87, POSITION_STANDING, do_ambush, 1, TRUE, 0,
        TAR_CHAR_ROOM | TAR_TEXT | TAR_NONE_OK, TAR_IGNORE,
        CMD_MASK_NO_UNHIDE);
    COMMANDO(88, POSITION_STANDING, do_pick, 1, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(89, POSITION_STANDING, do_butcher, 0, TRUE, SCMD_SCALP,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(90, POSITION_DEAD, do_bash, 1, TRUE, 0,
        TAR_NONE_OK | TAR_CHAR_ROOM | TAR_FIGHT_VICT | TAR_DIR_NAME,
        TAR_IGNORE, CMD_MASK_MOVE_PENALTY);
    /* Never TAR_CHAR_WORLD: rescue only works in the room, and a word that names
     * nobody here has to reach do_rescue as text for 'leader', 'master' and
     * 'followers' -- any mob of that name elsewhere would otherwise win it. */
    COMMANDO(91, POSITION_FIGHTING, do_rescue, 1, TRUE, 0,
        FULL_TARGET & ~TAR_CHAR_WORLD, FULL_TARGET, 0);
    COMMANDO(92, POSITION_FIGHTING, do_kick, 1, TRUE, SCMD_KICK,
        TAR_FIGHT_VICT | TAR_CHAR_ROOM, TAR_IGNORE, CMD_MASK_MOVE_PENALTY);
    COMMANDO(93, POSITION_RESTING, do_practice, 1, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(94, POSITION_RESTING, do_examine, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, CMD_MASK_NO_UNHIDE);
    COMMANDO(95, POSITION_RESTING, do_get, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(96, POSITION_DEAD, do_info, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, CMD_MASK_NO_UNHIDE);
    COMMANDO(97, POSITION_RESTING, do_say, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(98, POSITION_RESTING, do_practice, 1, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(99, POSITION_STANDING, do_use, 1, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(100, POSITION_DEAD, do_where, 1, TRUE, 0,
        FULL_TARGET, FULL_TARGET, CMD_MASK_NO_UNHIDE);
    COMMANDO(101, POSITION_DEAD, do_levels, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, CMD_MASK_NO_UNHIDE);
    COMMANDO(102, POSITION_DEAD, do_wizutil, LEVEL_GOD, FALSE, 0,
        TAR_TEXT, TAR_CHAR_WORLD | TAR_SELF, 0);
    COMMANDO(103, POSITION_SLEEPING, do_emote, 1, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(104, POSITION_DEAD, do_wizset, LEVEL_GOD, FALSE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(105, POSITION_DEAD, do_gen_ps, 0, TRUE, SCMD_WIZLIST,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(106, POSITION_RESTING, do_consider, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, CMD_MASK_NO_UNHIDE);
    COMMANDO(107, POSITION_SLEEPING, do_group, 1, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(108, POSITION_DEAD, do_restore, LEVEL_GOD + 1, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(109, POSITION_DEAD, do_return, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(110, POSITION_DEAD, do_switch, LEVEL_GRGOD, FALSE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(113, POSITION_DEAD, do_users, LEVEL_AREAGOD, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(114, POSITION_DEAD, do_gen_ps, 0, TRUE, SCMD_IMMLIST,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(115, POSITION_DEAD, do_afk, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(116, POSITION_SLEEPING, do_commands, LEVEL_IMMORT, TRUE, SCMD_WIZHELP,
        FULL_TARGET, FULL_TARGET, CMD_MASK_NO_UNHIDE);
    COMMANDO(117, POSITION_DEAD, do_gen_ps, 0, TRUE, SCMD_CREDITS,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(118, POSITION_DEAD, do_wiznet, 0, TRUE, 1,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(119, POSITION_DEAD, do_pracreset, LEVEL_GRGOD, FALSE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(120, POSITION_DEAD, do_poofset, LEVEL_GOD, TRUE, SCMD_POOFIN,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(121, POSITION_DEAD, do_poofset, LEVEL_GOD, TRUE, SCMD_POOFOUT,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(122, POSITION_DEAD, do_teleport, LEVEL_GOD, FALSE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(123, POSITION_DEAD, do_gecho, LEVEL_GRGOD, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(124, POSITION_DEAD, do_wiznet, LEVEL_IMMORT, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(125, POSITION_STANDING, do_search, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(126, POSITION_DEAD, do_invis, LEVEL_IMMORT + 1, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(127, POSITION_DEAD, do_specialize, 12, TRUE, 0,
        TAR_TEXT | TAR_NONE_OK, TAR_IGNORE, CMD_MASK_NO_UNHIDE);
    COMMANDO(128, POSITION_DEAD, do_set, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(129, POSITION_DEAD, do_ungroup, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(130, POSITION_FIGHTING, do_pray, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(131, POSITION_DEAD, do_wizlock, LEVEL_GRGOD, FALSE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(132, POSITION_STANDING, do_jig, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(133, POSITION_STANDING, do_not_here, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0); /* was block, can now be reused */
    COMMANDO(134, POSITION_DEAD, do_hunt, 0, TRUE, 0,
        TAR_IGNORE, TAR_IGNORE, 0);
    COMMANDO(135, POSITION_FIGHTING, do_disengage, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(136, POSITION_DEAD, do_alias, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, CMD_MASK_NO_UNHIDE);
    COMMANDO(137, POSITION_DEAD, do_wiznet, LEVEL_IMMORT, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(138, POSITION_STANDING, do_not_here, 1, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(139, POSITION_STANDING, do_not_here, 1, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(140, POSITION_STANDING, do_not_here, 1, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(141, POSITION_RESTING, do_not_here, 1, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0); /* was visible - now can be reused */
    COMMANDO(142, POSITION_DEAD, do_twohand, 0, TRUE, SCMD_TWOHANDED,
        FULL_TARGET, FULL_TARGET, CMD_MASK_NO_UNHIDE);
    COMMANDO(143, POSITION_RESTING, do_concentrate, 1, TRUE, 0,
        TAR_IGNORE, TAR_IGNORE, 0);
    COMMANDO(144, POSITION_DEAD, do_dc, LEVEL_GRGOD, FALSE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(145, POSITION_STANDING, do_butcher, 1, TRUE, SCMD_BUTCHER,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(146, POSITION_FIGHTING, do_assist, 1, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(147, POSITION_SITTING, do_split, 1, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(148, POSITION_SLEEPING, do_gsay, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(149, POSITION_RESTING, do_tell, 0, TRUE, SCMD_REPLY,
        TAR_TEXT_ALL, FULL_TARGET, 0);
    COMMANDO(150, POSITION_DEAD, do_twohand, 0, TRUE, SCMD_ONEHANDED,
        FULL_TARGET, FULL_TARGET, CMD_MASK_NO_UNHIDE);
    COMMANDO(151, POSITION_RESTING, do_knock, 0, TRUE, 0,
        TAR_DIR_NAME | TAR_NONE_OK, TAR_DIR_WAY | TAR_NONE_OK, 0);
    COMMANDO(152, POSITION_DEAD, do_small_map, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, CMD_MASK_NO_UNHIDE);
    COMMANDO(153, POSITION_STANDING, do_not_here, 1, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(154, POSITION_STANDING, do_not_here, 1, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(155, POSITION_SLEEPING, do_not_here, 1, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(156, POSITION_RESTING, do_register, LEVEL_IMMORT, FALSE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(157, POSITION_DEAD, do_vnum, LEVEL_IMMORT, FALSE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(158, POSITION_DEAD, do_whois, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, CMD_MASK_NO_UNHIDE);
    COMMANDO(159, POSITION_DEAD, do_uptime, LEVEL_IMMORT, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(160, POSITION_DEAD, do_commands, 0, TRUE, SCMD_COMMANDS,
        FULL_TARGET, FULL_TARGET, CMD_MASK_NO_UNHIDE);
    COMMANDO(161, POSITION_DEAD, do_commands, 0, TRUE, SCMD_SOCIALS,
        FULL_TARGET, FULL_TARGET, CMD_MASK_NO_UNHIDE);
    COMMANDO(162, POSITION_DEAD, do_ban, LEVEL_AREAGOD, FALSE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(163, POSITION_DEAD, do_unban, LEVEL_AREAGOD, FALSE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(164, POSITION_DEAD, do_date, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, CMD_MASK_NO_UNHIDE);
    COMMANDO(165, POSITION_DEAD, do_zreset, LEVEL_GOD, FALSE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(166, POSITION_DEAD, do_color, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, CMD_MASK_NO_UNHIDE);
    COMMANDO(167, POSITION_DEAD, do_show, LEVEL_IMMORT, FALSE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(168, POSITION_DEAD, do_board, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(169, POSITION_DEAD, do_gen_ps, LEVEL_IMMORT, TRUE, SCMD_HANDBOOK,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(170, POSITION_DEAD, do_gen_ps, 0, TRUE, SCMD_POLICIES,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(171, POSITION_DEAD, do_color, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, CMD_MASK_NO_UNHIDE);
    COMMANDO(172, POSITION_DEAD, do_help, 0, TRUE, 1,
        FULL_TARGET, FULL_TARGET, CMD_MASK_NO_UNHIDE);
    COMMANDO(173, POSITION_DEAD, do_findzone, LEVEL_IMMORT, FALSE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(174, POSITION_DEAD, do_setfree, LEVEL_IMPL, FALSE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(175, POSITION_STANDING, do_ride, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(176, POSITION_DEAD, do_wizutil, LEVEL_PERMIMM, FALSE, SCMD_SQUELCH,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(177, POSITION_FIGHTING, do_dismount, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(178, POSITION_RESTING, do_pull, 0, TRUE, 0,
        TAR_OBJ_ROOM, TAR_IGNORE, 0);
    COMMANDO(179, POSITION_DEAD, do_whistle, 0, TRUE, 0,
        TAR_IGNORE, TAR_IGNORE, 0);
    COMMANDO(180, POSITION_DEAD, do_kick, 0, TRUE, SCMD_SWING,
        TAR_CHAR_ROOM | TAR_FIGHT_VICT, TAR_IGNORE, CMD_MASK_MOVE_PENALTY);
    COMMANDO(181, POSITION_DEAD, do_gen_ps, 0, TRUE, SCMD_CLEAR,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(182, POSITION_DEAD, do_gen_ps, 0, TRUE, SCMD_CLEAR,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(183, POSITION_DEAD, do_gen_ps, 0, TRUE, SCMD_VERSION,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(184, POSITION_SLEEPING, do_gen_com, 0, TRUE, SCMD_CHAT,
        TAR_TEXT_ALL, FULL_TARGET, 0);
    COMMANDO(185, POSITION_SLEEPING, do_gen_com, 0, TRUE, SCMD_NARRATE,
        TAR_TEXT_ALL, FULL_TARGET, 0);
    COMMANDO(186, POSITION_DEAD, do_affections, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, CMD_MASK_NO_UNHIDE);
    COMMANDO(188, POSITION_DEAD, do_page, LEVEL_GOD, TRUE, SCMD_PAGE,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(189, POSITION_RESTING, do_report, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(190, POSITION_RESTING, do_diagnose, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, CMD_MASK_NO_UNHIDE);
    COMMANDO(191, POSITION_DEAD, do_reload, LEVEL_GRGOD, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(192, POSITION_DEAD, do_syslog, LEVEL_AREAGOD, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(193, POSITION_DEAD, do_last, LEVEL_AREAGOD, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(195, POSITION_STANDING, do_track, 0, TRUE, 0,
        TAR_TEXT | TAR_NONE_OK, TAR_IGNORE, 0);
    COMMANDO(196, POSITION_DEAD, do_gen_ps, 0, TRUE, SCMD_WHOAMI,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(197, POSITION_DEAD, do_vstat, LEVEL_GOD + 1, FALSE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(198, POSITION_RESTING, do_page, 0, TRUE, SCMD_BEEP,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(199, POSITION_RESTING, do_lose, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(200, POSITION_SHAPING, do_shape, LEVEL_IMMORT, FALSE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(201, POSITION_DEAD, do_zone, LEVEL_GOD, FALSE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(202, POSITION_FIGHTING, do_slay, LEVEL_GOD, FALSE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(203, POSITION_STANDING, do_gather_food, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(204, POSITION_RESTING, do_mental, 0, TRUE, 0,
        TAR_CHAR_ROOM | TAR_FIGHT_VICT, FULL_TARGET, CMD_MASK_MOVE_PENALTY);
    COMMANDO(205, POSITION_STANDING, do_prepare, 0, TRUE, 0,
        TAR_TEXT, FULL_TARGET, 0);
    COMMANDO(206, POSITION_RESTING, do_light, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(207, POSITION_RESTING, do_blowout, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(208, POSITION_DEAD, do_fame, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, CMD_MASK_NO_UNHIDE);
    COMMANDO(209, POSITION_DEAD, do_orc_delay, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(210, POSITION_STANDING, do_tame, 1, TRUE, 0,
        TAR_CHAR_ROOM, FULL_TARGET, 0);
    COMMANDO(211, POSITION_STANDING, do_calm, 1, TRUE, 0,
        TAR_CHAR_ROOM, FULL_TARGET, 0);
    COMMANDO(212, POSITION_STANDING, do_fish, 0, TRUE, 0,
        TAR_IGNORE, TAR_IGNORE, 0);
    COMMANDO(213, POSITION_STANDING, do_recruit, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(214, POSITION_STANDING, do_refollow, 0, TRUE, 0,
        TAR_IGNORE, TAR_IGNORE, 0);
    COMMANDO(215, POSITION_STANDING, do_stalk, 0, TRUE, 0,
        TAR_DIR_WAY, TAR_IGNORE, 0);
    COMMANDO(216, POSITION_STANDING, do_cover, 0, TRUE, 0,
        TAR_IGNORE, TAR_IGNORE, 0);
    COMMANDO(217, POSITION_FIGHTING, do_lead, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(218, POSITION_DEAD, do_exploits, 0, TRUE, 0,
        TAR_IGNORE, TAR_IGNORE, 0);
    COMMANDO(219, POSITION_DEAD, do_exploits, 0, TRUE, 0,
        TAR_IGNORE, TAR_IGNORE, 0);
    COMMANDO(220, POSITION_STANDING, do_trap, 1, TRUE, 0,
        TAR_TEXT | TAR_NONE_OK, TAR_CHAR_ROOM | TAR_NONE_OK,
        CMD_MASK_NO_UNHIDE);
    COMMANDO(221, POSITION_DEAD, do_account, LEVEL_GRGOD, FALSE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(223, POSITION_DEAD, do_whoacct, LEVEL_GRGOD, FALSE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(224, POSITION_DEAD, do_obj2html, LEVEL_GRGOD, FALSE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(225, POSITION_DEAD, do_delete, LEVEL_GRGOD, FALSE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(226, POSITION_DEAD, do_map, 0, TRUE, 0,
        FULL_TARGET, FULL_TARGET, CMD_MASK_NO_UNHIDE);
    COMMANDO(227, POSITION_DEAD, do_top, 0, TRUE, SCMD_TOP,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(228, POSITION_RESTING, do_grouproll, 0, TRUE, 0,
        TAR_IGNORE, TAR_IGNORE, 0);
    COMMANDO(229, POSITION_FIGHTING, do_shoot, 0, TRUE, 0,
        TAR_CHAR_ROOM | TAR_FIGHT_VICT, TAR_IGNORE, CMD_MASK_NO_UNHIDE);
    COMMANDO(230, POSITION_STANDING, do_recover, 0, TRUE, 0,
        FULL_TARGET, TAR_IGNORE, 0);
    COMMANDO(231, POSITION_STANDING, do_recover, 0, TRUE, 0,
        FULL_TARGET, TAR_IGNORE, 0);
    COMMANDO(232, POSITION_STANDING, do_scan, 0, TRUE, 0,
        FULL_TARGET, TAR_IGNORE, 0);
    COMMANDO(233, POSITION_DEAD, do_details, 0, TRUE, 0,
        TAR_TEXT | TAR_NONE_OK, TAR_IGNORE, CMD_MASK_NO_UNHIDE);
    COMMANDO(234, POSITION_FIGHTING, do_bite, 1, TRUE, 0,
        TAR_FIGHT_VICT | TAR_CHAR_ROOM, TAR_IGNORE, CMD_MASK_MOVE_PENALTY);
    COMMANDO(235, POSITION_FIGHTING, do_rend, 1, TRUE, SCMD_REND,
        TAR_FIGHT_VICT | TAR_CHAR_ROOM, TAR_IGNORE, CMD_MASK_MOVE_PENALTY);
    COMMANDO(236, POSITION_FIGHTING, do_maul, 1, TRUE, 0,
        TAR_FIGHT_VICT | TAR_CHAR_ROOM, TAR_IGNORE, CMD_MASK_MOVE_PENALTY);
    COMMANDO(237, POSITION_FIGHTING, do_mark, 0, TRUE, 0,
        TAR_CHAR_ROOM | TAR_FIGHT_VICT, TAR_IGNORE, CMD_MASK_NO_UNHIDE);
    COMMANDO(238, POSITION_FIGHTING, do_blinding, 0, TRUE, 0,
        TAR_CHAR_ROOM | TAR_FIGHT_VICT, TAR_IGNORE, CMD_MASK_NO_UNHIDE);
    COMMANDO(239, POSITION_FIGHTING, do_bendtime, 0, TRUE, 0,
        TAR_IGNORE, TAR_IGNORE, 0);
    COMMANDO(240, POSITION_FIGHTING, do_windblast, 0, TRUE, 0,
        TAR_IGNORE, TAR_IGNORE, 0);
    COMMANDO(241, POSITION_FIGHTING, do_smash, 0, TRUE, 0,
        TAR_FIGHT_VICT | TAR_CHAR_ROOM, TAR_IGNORE, CMD_MASK_MOVE_PENALTY);
    COMMANDO(242, POSITION_FIGHTING, do_frenzy, 0, TRUE, 0,
        TAR_IGNORE, TAR_IGNORE, 0);
    COMMANDO(243, POSITION_FIGHTING, do_stomp, 0, TRUE, 0,
        TAR_NONE_OK, TAR_IGNORE, CMD_MASK_MOVE_PENALTY);
    COMMANDO(244, POSITION_FIGHTING, do_cleave, 0, TRUE, 0,
        TAR_NONE_OK, TAR_IGNORE, CMD_MASK_MOVE_PENALTY);
    COMMANDO(245, POSITION_STANDING, do_overrun, 0, TRUE, 0,
        TAR_DIR_WAY, TAR_IGNORE, CMD_MASK_MOVE_PENALTY);
    COMMANDO(CMD_DEFEND, POSITION_FIGHTING, do_defend, 0, TRUE, 0,
        TAR_NONE_OK, TAR_IGNORE, 0);
    COMMANDO(247, POSITION_STANDING, do_renounce, 0, TRUE, 0,
        FULL_TARGET, TAR_IGNORE, 0);
    COMMANDO(248, POSITION_DEAD, do_mob_csv_extract, LEVEL_IMPL, FALSE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(249, POSITION_DEAD, do_savebench, LEVEL_IMPL, FALSE, 0,
        TAR_IGNORE, TAR_IGNORE, 0);
    COMMANDO(251, POSITION_DEAD, do_debug, LEVEL_GRGOD, TRUE, 0,
        TAR_NONE_OK, TAR_IGNORE, 0);
    COMMANDO(252, POSITION_STANDING, do_unprotect, 0, TRUE, 0,
        FULL_TARGET, TAR_IGNORE, 0);
    COMMANDO(253, POSITION_DEAD, do_vault, LEVEL_GRGOD, FALSE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(254, POSITION_DEAD, do_gameoptions, LEVEL_IMPL, FALSE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    COMMANDO(255, POSITION_DEAD, do_restyle, LEVEL_GRGOD, FALSE, 0,
        FULL_TARGET, FULL_TARGET, 0);
    /* The level shape script asks for (do_shape): scripts can slow the game. */
    COMMANDO(256, POSITION_DEAD, do_perf, LEVEL_GOD, TRUE, 0,
        FULL_TARGET, FULL_TARGET, 0);
}

/* *************************************************************************
 *  Stuff for controlling the non-playing sockets (get name, pwd etc)       *
 ************************************************************************* */

// Searches player_table case-insensitively for name; returns its index or -1 if absent.
int find_name(const char* name)
{
    int i;

    for (i = 0; i <= top_of_p_table; i++)
        if (!str_cmp((player_table + i)->name, name))
            return i;

    return -1;
}

bool parse_name(std::string_view argument, char* name)
{
    size_t name_start = 0;
    while (name_start < argument.size()
        && isspace(static_cast<unsigned char>(argument[name_start]))) {
        ++name_start;
    }
    const std::string_view letters = argument.substr(name_start);

    const bool fits = !letters.empty() && letters.size() <= static_cast<size_t>(MAX_PARSED_NAME_LENGTH);
    const bool accepted = fits
        && std::all_of(letters.begin(), letters.end(),
            [](unsigned char letter) -> bool { return isalpha(letter) != 0; });
    if (!accepted) {
        name[0] = '\0';
        return false;
    }

    letters.copy(name, letters.size());
    name[letters.size()] = '\0';
    return true;
}

// Returns 0 when 'arg' holds a name, 1 when it is refused; see parse_name.
int _parse_name(const char* arg, char* name)
{
    return parse_name(arg, name) ? 0 : 1;
}

namespace {

const char* kAccountStorageRoot = ACCOUNT_STORAGE_ROOT;
const char* kAccountOnlyPasswordMarker = "*ACCOUNT*";
const int kAccountActiveSessionAlternateCharacterLevel = 91;

struct AccountCharacterSelectionUnlock {
    std::vector<std::string> restricting_character_names;
};

std::unordered_map<std::string, AccountCharacterSelectionUnlock> g_account_character_selection_unlocks;

struct ActiveAccountCharacterSession {
    std::string normalized_character_name;
    std::string display_character_name;
    int level = 0;
    bool linkless = false;
    bool ownership_ambiguous = false;
};

// Sends the top-level account email login prompt.
void show_account_email_prompt(struct descriptor_data* d)
{
    SEND_TO_Q("Account email: ", d);
}

// Sends the email-verification code prompt.
void show_account_verification_prompt(struct descriptor_data* d)
{
    SEND_TO_Q("Verification code (or type RESEND/CANCEL): ", d);
}

// Clears cached account login strings (name, email, password, character name) on d.
void clear_account_login_state(struct descriptor_data* d)
{
    *d->account_name = '\0';
    *d->account_email = '\0';
    *d->account_password = '\0';
    *d->account_character_name = '\0';
}

// Copies account_name into d->account_name, NUL-terminated.
void set_account_login_name(struct descriptor_data* d, const std::string& account_name)
{
    strncpy(d->account_name, account_name.c_str(), MAX_INPUT_LENGTH - 1);
    d->account_name[MAX_INPUT_LENGTH - 1] = '\0';
}

// Copies email into d->account_email, NUL-terminated.
void set_account_login_email(struct descriptor_data* d, const std::string& email)
{
    strncpy(d->account_email, email.c_str(), MAX_INPUT_LENGTH - 1);
    d->account_email[MAX_INPUT_LENGTH - 1] = '\0';
}

// Copies character_name into d->account_character_name, NUL-terminated.
void set_account_character_name(struct descriptor_data* d, const std::string& character_name)
{
    strncpy(d->account_character_name, character_name.c_str(), MAX_INPUT_LENGTH - 1);
    d->account_character_name[MAX_INPUT_LENGTH - 1] = '\0';
}

// Stores kAccountOnlyPasswordMarker in d->pwd for account-authenticated new characters.
void set_account_only_character_password(struct descriptor_data* d)
{
    std::snprintf(d->pwd, sizeof(d->pwd), "%s", kAccountOnlyPasswordMarker);
}

// Formats character_name for display (returns "" if null).
std::string format_account_character_name_for_display(const char* character_name)
{
    if (character_name == nullptr)
        return "";

    return account::format_character_name_for_display(character_name);
}

// Returns true if character_name is listed in account_data.characters (normalized match).
bool account_links_character(const account::AccountData& account_data, const char* character_name)
{
    if (character_name == nullptr || !*character_name)
        return false;

    const std::string normalized_character_name = account::normalize_account_name(character_name);
    if (normalized_character_name.empty())
        return false;

    for (const std::string& linked_character : account_data.characters) {
        if (account::normalize_account_name(linked_character) == normalized_character_name)
            return true;
    }

    return false;
}

// Returns true if descriptor is authenticated as account_data.account_name.
bool descriptor_matches_account(const descriptor_data* descriptor, const account::AccountData& account_data)
{
    if (descriptor == nullptr || !*descriptor->account_name || account_data.account_name.empty())
        return false;

    return account::normalize_account_name(descriptor->account_name)
        == account::normalize_account_name(account_data.account_name);
}

// Returns true when connection_state represents an in-world character (CON_PLYNG or CON_LINKLS).
bool is_active_account_character_state(int connection_state)
{
    return connection_state == CON_PLYNG || connection_state == CON_LINKLS;
}

// Returns true if on-disk account ownership of character_name matches account_data.
bool linked_character_owner_matches_account(
    const account::AccountData& account_data, const std::string& character_name)
{
    std::string owner_account_name;
    if (!account::find_linked_character_owner_account(
            kAccountStorageRoot, character_name, &owner_account_name, nullptr))
        return false;

    return !owner_account_name.empty()
        && account::normalize_account_name(owner_account_name)
        == account::normalize_account_name(account_data.account_name);
}

// Outcome of matching an active descriptor/character against an account.
enum class AccountCharacterSessionMatch {
    None,
    Matched,
    AmbiguousRestriction,
};

// Classifies whether descriptor/character_name belongs to account_data, returning
// AmbiguousRestriction when descriptor matches the account but on-disk ownership does not.
AccountCharacterSessionMatch descriptor_or_character_matches_account(
    const descriptor_data* descriptor, const account::AccountData& account_data, const char* character_name)
{
    if (descriptor_matches_account(descriptor, account_data)) {
        if (!account_links_character(account_data, character_name))
            return AccountCharacterSessionMatch::None;

        if (linked_character_owner_matches_account(account_data, character_name))
            return AccountCharacterSessionMatch::Matched;

        return AccountCharacterSessionMatch::AmbiguousRestriction;
    }

    if (descriptor != nullptr && *descriptor->account_name)
        return AccountCharacterSessionMatch::None;

    if (!account_links_character(account_data, character_name))
        return AccountCharacterSessionMatch::None;

    return linked_character_owner_matches_account(account_data, character_name)
        ? AccountCharacterSessionMatch::Matched
        : AccountCharacterSessionMatch::None;
}

// Collects all other active (CON_PLYNG/CON_LINKLS) sessions belonging to account_data.
std::vector<ActiveAccountCharacterSession> active_account_character_sessions(
    const descriptor_data* current_descriptor, const account::AccountData& account_data)
{
    std::vector<ActiveAccountCharacterSession> sessions;

    for (descriptor_data* descriptor = descriptor_list; descriptor; descriptor = descriptor->next) {
        if (descriptor == current_descriptor)
            continue;
        if (!is_active_account_character_state(descriptor->connected))
            continue;

        char_data* character = descriptor->character;
        if (character == nullptr || IS_NPC(character))
            continue;
        if (character->desc != descriptor)
            continue;
        if (GET_NAME(character) == nullptr || !*GET_NAME(character))
            continue;
        const AccountCharacterSessionMatch session_match
            = descriptor_or_character_matches_account(descriptor, account_data, GET_NAME(character));
        if (session_match == AccountCharacterSessionMatch::None)
            continue;

        ActiveAccountCharacterSession session;
        session.normalized_character_name = account::normalize_account_name(GET_NAME(character));
        session.display_character_name = format_account_character_name_for_display(GET_NAME(character));
        session.level = session_match == AccountCharacterSessionMatch::AmbiguousRestriction
            ? kAccountActiveSessionAlternateCharacterLevel
            : GET_LEVEL(character);
        session.linkless = descriptor->connected == CON_LINKLS;
        session.ownership_ambiguous = session_match == AccountCharacterSessionMatch::AmbiguousRestriction;
        sessions.push_back(session);
    }

    return sessions;
}

// Returns the first active session at or below level 91, or nullptr if any session exceeds 91.
const ActiveAccountCharacterSession* first_restricting_active_account_session(
    const std::vector<ActiveAccountCharacterSession>& sessions)
{
    for (const ActiveAccountCharacterSession& session : sessions) {
        if (session.level > kAccountActiveSessionAlternateCharacterLevel)
            return nullptr;
    }

    for (const ActiveAccountCharacterSession& session : sessions) {
        if (session.level <= kAccountActiveSessionAlternateCharacterLevel)
            return &session;
    }

    return nullptr;
}

// Returns true if account_data owns any non-deleted linked character above level 91.
bool account_has_high_level_linked_character(const account::AccountData& account_data)
{
    for (const std::string& linked_character : account_data.characters) {
        char_file_u stored_character {};
        if (!account::read_account_character_file(
                kAccountStorageRoot, account_data.account_name, linked_character, &stored_character, nullptr))
            continue;

        if (IS_SET(stored_character.specials2.act, PLR_DELETED))
            continue;

        if (!linked_character_owner_matches_account(account_data, linked_character))
            continue;

        if (stored_character.level > kAccountActiveSessionAlternateCharacterLevel)
            return true;
    }

    return false;
}

// Returns an ambiguous-ownership session first, else nullptr if the account owns a high-level
// character, else the first restricting session from first_restricting_active_account_session.
const ActiveAccountCharacterSession* first_restricting_active_account_session_for_account(
    const account::AccountData& account_data, const std::vector<ActiveAccountCharacterSession>& sessions)
{
    for (const ActiveAccountCharacterSession& session : sessions) {
        if (session.ownership_ambiguous)
            return &session;
    }

    if (account_has_high_level_linked_character(account_data))
        return nullptr;

    return first_restricting_active_account_session(sessions);
}

// Returns true if selected_character_name matches one of the account's active sessions.
bool selected_character_is_active_account_session(
    const std::vector<ActiveAccountCharacterSession>& sessions, const std::string& selected_character_name)
{
    const std::string normalized_selection = account::normalize_account_name(selected_character_name);
    for (const ActiveAccountCharacterSession& session : sessions) {
        if (session.normalized_character_name == normalized_selection)
            return true;
    }

    return false;
}

// Returns true if any session in sessions has ambiguous on-disk ownership.
bool active_sessions_have_ambiguous_ownership(const std::vector<ActiveAccountCharacterSession>& sessions)
{
    for (const ActiveAccountCharacterSession& session : sessions) {
        if (session.ownership_ambiguous)
            return true;
    }

    return false;
}

// Normalized account name used as key in g_account_character_selection_unlocks.
std::string account_character_selection_unlock_key(const account::AccountData& account_data)
{
    return account::normalize_account_name(account_data.account_name);
}

// Checks whether a pending unlock for account_data is still valid against sessions,
// erasing stale or ambiguous unlock entries.
bool account_has_usable_character_selection_unlock(
    const account::AccountData& account_data,
    const std::vector<ActiveAccountCharacterSession>& sessions)
{
    const std::string unlock_key = account_character_selection_unlock_key(account_data);
    const auto unlock = g_account_character_selection_unlocks.find(unlock_key);
    if (unlock == g_account_character_selection_unlocks.end())
        return false;

    if (active_sessions_have_ambiguous_ownership(sessions)) {
        g_account_character_selection_unlocks.erase(unlock);
        return false;
    }

    if (first_restricting_active_account_session_for_account(account_data, sessions) == nullptr) {
        g_account_character_selection_unlocks.erase(unlock);
        return false;
    }

    for (const ActiveAccountCharacterSession& session : sessions) {
        if (session.level > kAccountActiveSessionAlternateCharacterLevel)
            continue;

        for (const std::string& granted_character_name : unlock->second.restricting_character_names) {
            if (session.normalized_character_name == granted_character_name)
                return true;
        }
    }

    g_account_character_selection_unlocks.erase(unlock);
    return false;
}

// Captures normalized names of current restricting sessions for a one-time unlock.
AccountCharacterSelectionUnlock build_account_character_selection_unlock(
    const std::vector<ActiveAccountCharacterSession>& sessions)
{
    AccountCharacterSelectionUnlock unlock;
    for (const ActiveAccountCharacterSession& session : sessions) {
        if (!session.ownership_ambiguous && session.level <= kAccountActiveSessionAlternateCharacterLevel)
            unlock.restricting_character_names.push_back(session.normalized_character_name);
    }

    return unlock;
}

// Returns true when no session restricts selection or the selected character is already active.
bool account_session_allows_character_selection(
    const account::AccountData& account_data,
    const std::vector<ActiveAccountCharacterSession>& sessions, const std::string& selected_character_name)
{
    if (first_restricting_active_account_session_for_account(account_data, sessions) == nullptr)
        return true;

    return selected_character_is_active_account_session(sessions, selected_character_name);
}

// Same as account_session_allows_character_selection, also accepting a usable one-time unlock.
bool account_session_allows_character_selection_with_unlock(
    const account::AccountData& account_data,
    const std::vector<ActiveAccountCharacterSession>& sessions,
    const std::string& selected_character_name)
{
    if (account_session_allows_character_selection(account_data, sessions, selected_character_name))
        return true;

    return account_has_usable_character_selection_unlock(account_data, sessions);
}

// Checks whether selection is allowed and consumes (erases) any one-time unlock used.
bool consume_account_character_selection_unlock(
    const account::AccountData& account_data,
    const std::vector<ActiveAccountCharacterSession>& sessions,
    const std::string& selected_character_name)
{
    if (account_session_allows_character_selection(account_data, sessions, selected_character_name))
        return true;

    if (!account_has_usable_character_selection_unlock(account_data, sessions))
        return false;

    g_account_character_selection_unlocks.erase(account_character_selection_unlock_key(account_data));
    vmudlog(BRF, "Account linked-character selection unlock consumed for %s selecting %s",
        account_data.account_name.c_str(), selected_character_name.c_str());
    return true;
}

// Formats the restriction notice naming restricting_session (empty string if null).
std::string active_account_session_restriction_message_for_session(
    const ActiveAccountCharacterSession* restricting_session)
{
    if (restricting_session == nullptr)
        return "";

    return "You are already connected as " + restricting_session->display_character_name
        + ". Reconnect to that character or log out before playing another character.\n\r";
}

// Formats the restriction notice for account_data's first restricting active session.
std::string active_account_session_restriction_message(
    const account::AccountData& account_data, const std::vector<ActiveAccountCharacterSession>& sessions)
{
    return active_account_session_restriction_message_for_session(
        first_restricting_active_account_session_for_account(account_data, sessions));
}

// Appends active-character status lines for sessions to *menu.
void append_active_account_session_status(std::string* menu, const std::vector<ActiveAccountCharacterSession>& sessions)
{
    if (menu == nullptr || sessions.empty())
        return;

    if (sessions.size() == 1) {
        const ActiveAccountCharacterSession& session = sessions.front();
        *menu += "Active character: " + session.display_character_name
            + " (level " + std::to_string(session.level) + ", "
            + (session.linkless ? "linkless" : "playing") + ")\n\r";
    } else {
        *menu += "Active characters:\n\r";
        for (const ActiveAccountCharacterSession& session : sessions) {
            *menu += "- " + session.display_character_name
                + " (level " + std::to_string(session.level) + ", "
                + (session.linkless ? "linkless" : "playing") + ")\n\r";
        }
    }
}

// Clears staged account object bytes and frees d->character when cancelling selection.
void discard_descriptor_character_selection(struct descriptor_data* d)
{
    if (d == nullptr || d->character == nullptr)
        return;

    clear_account_backed_object_bytes_for_character(d->character);
    d->character->desc = nullptr;
    free_char(d->character);
    d->character = nullptr;
    d->pos = -1;
}

// Logs an account event with the descriptor's email (or email_override) and host.
void mudlog_account_event(const struct descriptor_data* d, const char* action, const char* email_override = nullptr)
{
    const char* account_email = email_override;
    if ((account_email == nullptr || !*account_email) && d != nullptr)
        account_email = d->account_email;
    if (account_email == nullptr || !*account_email)
        account_email = "<unknown-account>";

    const char* host = (d != nullptr && *d->host) ? d->host : "<unknown-host>";
    vmudlog(BRF, "%s for %s [%s]", const_cast<char*>(action), const_cast<char*>(account_email), const_cast<char*>(host));
}

// Sends the character menu (account-aware variant with "Back to Account Menu" when logged in).
void show_character_menu_impl(struct descriptor_data* d)
{
    if (*d->account_name) {
        SEND_TO_Q("\n\r"
                  "Welcome to Arda!\n\r"
                  "0) Back to Account Menu.\n\r"
                  "1) Enter the game.\n\r"
                  "3) Read the background story.\n\r"
                  "4) Change password.\n\r"
                  "5) Delete this character.\n\r"
                  "6) View class powers.\n\r"
                  "\n\r"
                  "   Make your choice: ",
            d);
        return;
    }

    SEND_TO_Q(MENU, d);
}

// Sends the main account menu including linked-character count and active sessions.
void show_account_menu(struct descriptor_data* d, const account::AccountData& account_data)
{
    std::string menu = "\n\rAccount: " + account_data.normalized_email
        + "\n\rLinked characters: " + std::to_string(static_cast<unsigned long>(account_data.characters.size())) + "\n\r";
    append_active_account_session_status(&menu, active_account_character_sessions(d, account_data));
    menu += "\n\r"
            "1) List linked characters\n\r"
            "2) Play a linked character\n\r"
            "3) Add an existing character\n\r"
            "4) Create a new character\n\r"
            "5) Reset account password\n\r"
            "0) Log out\n\r"
            "\n\r"
            "Choice: ";
    SEND_TO_Q(menu.c_str(), d);
}

// Formats and sends the account's linked-character roster using its saved sort order.
void show_account_character_list(struct descriptor_data* d, const account::AccountData& account_data)
{
    account::RosterSort stored_sort = account::RosterSort::Account;
    account::roster_sort_from_string(account_data.roster_sort, &stored_sort);
    const std::string character_list = account::format_account_character_list(
        kAccountStorageRoot, account_data, stored_sort);
    SEND_TO_Q(character_list.c_str(), d);
}

// Logs the connection of the admitted character and shows the MOTD, a notice of load_result
// failed password attempts when there were any, and the character menu.
static void show_motd_and_character_menu(struct descriptor_data* d, int load_result)
{
    char buf[1000];

    vmudlog(BRF, "%s [%s] has connected.", GET_NAME(d->character), d->host);

    if (GET_LEVEL(d->character) >= LEVEL_IMMORT)
        SEND_TO_Q(imotd, d);
    else
        SEND_TO_Q(motd, d);

    if (load_result) {
        sprintf(buf, "\n\r\n\r%s%d LOGIN FAILURE%s SINCE LAST SUCCESSFUL LOGIN.%s\n\r",
            CC_FIX(d->character, CRED), load_result, (load_result > 1) ? "S" : "", CC_NORM(d->character));
        SEND_TO_Q(buf, d);
    }

    show_character_menu_impl(d);
    STATE(d) = CON_SLCT;
}

// Admits the connection's selected character and, when it is cleared to enter the game, shows
// the MOTD and the character menu. load_result is the failed password attempts to report.
void complete_existing_character_login(struct descriptor_data* d, int load_result)
{
    if (admit_selected_character(*d) == Admission::Admitted) {
        show_motd_and_character_menu(d, load_result);
    }
}

// Sends the linked-character selection prompt using d's current roster sort and filter.
void show_account_character_prompt(struct descriptor_data* d, const account::AccountData& account_data)
{
    const std::string prompt = account::format_account_character_prompt(kAccountStorageRoot, account_data,
        static_cast<account::RosterSort>(d->roster_sort),
        static_cast<account::RosterFilter>(d->roster_filter));
    SEND_TO_Q(prompt.c_str(), d);
}

// Persists d->roster_sort to account.json if d->roster_sort_dirty is set, then clears it.
// - Deferred until leaving the roster ("0" or selection) because write_account_file
//   invalidates the global account_cache used by save_char.
// - Reloads the account first so earlier writes (such as migration) are not overwritten
//   by a stale caller snapshot.
void persist_roster_sort_if_dirty(struct descriptor_data* d, account::AccountData& account_data)
{
    if (!d->roster_sort_dirty)
        return;

    account::AccountData current_account;
    std::string read_error;
    if (!account::read_account_file(kAccountStorageRoot, d->account_name, &current_account, &read_error)) {
        vmudlog(BRF, "Failed to reload account to persist roster sort for %s: %s",
            d->account_name, read_error.c_str());
        d->roster_sort_dirty = false;
        return;
    }

    account::RosterSort current_sort = static_cast<account::RosterSort>(d->roster_sort);
    const std::string current_sort_string = account::roster_sort_to_string(current_sort);
    if (current_account.roster_sort != current_sort_string) {
        current_account.roster_sort = current_sort_string;
        std::string persist_error;
        if (!account::write_account_file(kAccountStorageRoot, current_account, &persist_error))
            vmudlog(BRF, "Failed to persist roster sort for %s: %s",
                d->account_name, persist_error.c_str());
        else
            account_data.roster_sort = current_sort_string;
    }
    d->roster_sort_dirty = false;
}

// Binds d to account_data, displays/clears any login failure notice, and enters CON_ACCTMENU.
void handle_account_authenticated(struct descriptor_data* d, const account::AccountData& account_data)
{
    bind_connection_to_account(*d, account_data);
    mudlog_account_event(d, "Account login", account_data.normalized_email.c_str());

    const std::string login_failure_notice = account::format_account_login_failure_notice(account_data);
    if (!login_failure_notice.empty()) {
        SEND_TO_Q(login_failure_notice.c_str(), d);
        account::clear_account_login_failures(kAccountStorageRoot, account_data.account_name, nullptr);
    }

    show_account_menu(d, account_data);
    STATE(d) = CON_ACCTMENU;
}

// Validates email, stores it normalized on d, disables echo, and enters CON_ACCTPWD.
void start_account_login(struct descriptor_data* d, const char* email)
{
    std::string error_message;
    if (!account::is_valid_email(email, &error_message)) {
        SEND_TO_Q((error_message + "\n\rAccount email: ").c_str(), d);
        clear_account_login_state(d);
        STATE(d) = CON_NME;
        return;
    }

    set_account_login_email(d, account::normalize_email(email));
    SEND_TO_Q("Account password: ", d);
    echo_off(d->descriptor);
    STATE(d) = CON_ACCTPWD;
}

// Provisional timeout (seconds) the post-lockout password-reset menu stays open before closing.
static constexpr int ACCOUNT_RESET_MENU_TIMEOUT_SECONDS = 90;

// Sends the post-lockout menu offering a password reset or disconnect.
void show_account_reset_menu(struct descriptor_data* d)
{
    SEND_TO_Q("\n\r"
              "1) Reset your account password\n\r"
              "0) Disconnect\n\r"
              "\n\r"
              "This menu will close in 90 seconds.\n\r"
              "Choice: ",
        d);
}

} // namespace

bool grant_account_character_selection_unlock(
    const account::AccountData& account_data, std::string* error_message)
{
    const std::vector<ActiveAccountCharacterSession> active_sessions = active_account_character_sessions(nullptr, account_data);
    const std::string unlock_key = account_character_selection_unlock_key(account_data);
    if (first_restricting_active_account_session_for_account(account_data, active_sessions) == nullptr) {
        if (error_message != nullptr)
            *error_message = "That account does not currently have a restricting active linked character session.";
        return false;
    }

    if (active_sessions_have_ambiguous_ownership(active_sessions)) {
        g_account_character_selection_unlocks.erase(unlock_key);
        if (error_message != nullptr)
            *error_message = "That account has an active linked character with ambiguous account ownership.";
        return false;
    }

    if (g_account_character_selection_unlocks.find(unlock_key) != g_account_character_selection_unlocks.end()) {
        if (!account_has_usable_character_selection_unlock(account_data, active_sessions)) {
            g_account_character_selection_unlocks[unlock_key] = build_account_character_selection_unlock(active_sessions);
            return true;
        }

        if (error_message != nullptr)
            *error_message = "That account already has a pending linked-character selection unlock.";
        return false;
    }

    g_account_character_selection_unlocks[unlock_key] = build_account_character_selection_unlock(active_sessions);
    return true;
}

void clear_account_character_selection_unlocks_for_testing()
{
    g_account_character_selection_unlocks.clear();
}

void show_character_menu(struct descriptor_data* d)
{
    show_character_menu_impl(d);
}

// Replaces any existing d->character with a freshly allocated and registered char_data
// for account character selection.
static bool ensure_descriptor_character_for_account_selection(struct descriptor_data* d)
{
    if (d->character) {
        clear_account_backed_object_bytes_for_character(d->character);
        d->character->desc = nullptr;
        free_char(d->character);
        d->character = nullptr;
        d->pos = -1;
    }

    CREATE(d->character, struct char_data, 1);
    clear_char(d->character, MOB_VOID);
    register_pc_char(d->character);
    d->character->desc = d;
    SET_BIT(PRF_FLAGS(d->character), PRF_LATIN1);
    return true;
}

// True when body is the selected character itself, already in the game. A few old characters share
// a player ID, so the ID alone would put one player in control of another's character.
static bool is_own_body(const char_data& selected, const char_data& body)
{
    if (GET_IDNUM(&selected) != GET_IDNUM(&body)) {
        return false;
    }
    const char* selected_name = GET_NAME(&selected);
    const char* body_name = GET_NAME(&body);
    return ascii::equals_ignoring_case(selected_name, body_name);
}

// Turns the connection away when another character with its selected character's player ID is in
// the game. Code that finds players by ID, such as player-kill fame, could not tell the two
// apart. Returns true when refused; the connection has been told and is closing.
static bool refuse_shared_player_id(descriptor_data& connection)
{
    const char_data& selected = *connection.character;
    for (const char_data* other = character_list; other != nullptr; other = other->next) {
        const bool shared = !IS_NPC(other) && other != &selected && GET_IDNUM(other) == GET_IDNUM(&selected);
        if (!shared || is_own_body(selected, *other)) {
            continue;
        }

        clear_account_backed_object_bytes_for_character(connection.character);
        // The other character may be hidden, so only the log says that it is in the game, and only
        // to staff who could see both.
        SEND_TO_Q("This character cannot enter the game right now. Please contact an immortal.\n\r", &connection);
        STATE(&connection) = CON_CLOSE;
        const std::string player_id = std::to_string(GET_IDNUM(other));
        const std::string report = std::string("Refused login of ") + GET_NAME(&selected) + " [" + connection.host
            + "]: " + GET_NAME(other) + " is in the game with the same player ID, " + player_id + ".";
        const int least_level = std::max<int>({ LEVEL_GOD, GET_INVIS_LEV(other), GET_INVIS_LEV(&selected) });
        mudlog(report.c_str(), NRM, least_level, TRUE);
        return true;
    }
    return false;
}

// Joins the connection to its selected character's body when an immortal left that body to switch
// into a mob; the switched connection is closed. Returns true when joined, as
// reconnect_to_body_in_game does.
static bool reconnect_to_switched_body(descriptor_data& connection)
{
    for (char_data* mob = character_list; mob != nullptr; mob = mob->next) {
        if (!IS_NPC(mob) || mob->desc == nullptr || mob->desc->original == nullptr) {
            continue;
        }

        descriptor_data* switched_connection = mob->desc;
        if (!is_own_body(*connection.character, *switched_connection->original)) {
            continue;
        }

        SEND_TO_Q("Disconnecting.", switched_connection);
        end_snoops(*switched_connection);
        free_char(connection.character);
        connection.character = switched_connection->original;
        connection.character->desc = &connection;
        switched_connection->character = nullptr;
        switched_connection->original = nullptr;
        STATE(switched_connection) = CON_CLOSE;
        // The connection is freed as it closes; the mob stays in the game.
        mob->desc = nullptr;
        if (!switched_connection->descriptor) {
            // Link-dead: the game loop closes only connections that still have a socket.
            close_socket(switched_connection, TRUE);
        }
        connection.character->specials.timer = 0;
        SEND_TO_Q("Reconnecting to unswitched char.", &connection);
        REMOVE_BIT(PLR_FLAGS(connection.character), PLR_MAILING | PLR_WRITING);
        clear_account_backed_object_bytes_for_character(connection.character);
        ppc_apply_account_to_character(connection.account_name, connection.character);
        STATE(&connection) = CON_PLYNG;
        if (!connection.pProtocol) {
            connection.pProtocol = ProtocolCreate();
        }
        ProtocolNegotiate(&connection);
        MSDPNoteGameEntry(&connection);
        msdp_room_update(connection.character);
        vmudlog(NRM, "%s [%s] has reconnected.", GET_NAME(connection.character), connection.host);
        return true;
    }

    return false;
}

// Joins the connection to its selected character's body when that body is already in the game:
// left by a switch, link-dead, or played by another connection, which is told its body has been
// usurped. Returns true when joined; the selected character is then freed and the connection is
// playing.
static bool reconnect_to_body_in_game(struct descriptor_data* d)
{
    struct char_data* tmp_ch;

    // First: a switched connection must let go of the body before another takes it.
    if (reconnect_to_switched_body(*d)) {
        return true;
    }

    for (tmp_ch = character_list; tmp_ch; tmp_ch = tmp_ch->next) {
        if (!IS_NPC(tmp_ch) && is_own_body(*d->character, *tmp_ch)) {
            if (!tmp_ch->desc || (!tmp_ch->desc->descriptor)) {
                SEND_TO_Q("Reconnecting.\n\r", d);
                act("$n has reconnected.", TRUE, tmp_ch, 0, 0, TO_ROOM);
                vmudlog(NRM, "%s [%s] has reconnected.", GET_NAME(d->character), d->host);

                if (tmp_ch->desc) {
                    end_snoops(*tmp_ch->desc);
                    tmp_ch->desc->character = 0;
                    close_socket(tmp_ch->desc, TRUE);
                }
            } else {
                vmudlog(NRM, "%s [%s] has re-logged in; disconnecting old socket.", GET_NAME(tmp_ch), d->host);
                SEND_TO_Q("This body has been usurped!\n\r", tmp_ch->desc);
                STATE(tmp_ch->desc) = CON_CLOSE;
                end_snoops(*tmp_ch->desc);
                tmp_ch->desc->character = 0;
                tmp_ch->desc = 0;
                SEND_TO_Q("You take over your own body, already in use!\n\r", d);
                act("$n has reconnected.\n\r$n's body has been taken over by a new spirit!", TRUE, tmp_ch, 0, 0, TO_ROOM);
            }

            clear_account_backed_object_bytes_for_character(d->character);
            free_char(d->character);
            tmp_ch->desc = d;
            d->character = tmp_ch;
            tmp_ch->specials.timer = 0;
            REMOVE_BIT(PLR_FLAGS(d->character), PLR_MAILING | PLR_WRITING);
            ppc_apply_account_to_character(d->account_name, d->character);
            STATE(d) = CON_PLYNG;
            if (!d->pProtocol)
                d->pProtocol = ProtocolCreate();
            ProtocolNegotiate(d);
            MSDPNoteGameEntry(d);
            msdp_room_update(d->character);
            return true;
        }
    }

    return false;
}

// A refused selection whose words are message, which ends in its own line ending.
static AccountCharacterSelection refused_selection(std::string_view message)
{
    AccountCharacterSelection selection;
    selection.refusal = message;
    return selection;
}

// A refused selection whose words are message and then detail, each on a line of its own.
static AccountCharacterSelection refused_selection(std::string_view message, std::string_view detail)
{
    AccountCharacterSelection selection;
    selection.refusal.append(message);
    selection.refusal.append("\n\r");
    selection.refusal.append(detail);
    selection.refusal.append("\n\r");
    return selection;
}

void bind_connection_to_account(descriptor_data& connection, const account::AccountData& account_data)
{
    set_account_login_name(&connection, account_data.account_name);
    set_account_login_email(&connection, account_data.normalized_email);
    connection.bad_pws = 0;
}

// Records player_id as given out, for the next boot. Logs a SYSERR when it could not be recorded.
static void record_player_id(long player_id)
{
    if (!player_id_record::remember(player_id_record::FILE_PATH, player_id)) {
        vmudlog(BRF, "SYSERR: could not record player ID %ld in %s; a later character could be given it again.",
            player_id, player_id_record::FILE_PATH);
    }
}

// Brings the player index up to date with a character read from character_path, and sets the
// character's player_index. Returns false, with out_error saying why, when the index cannot hold it.
static bool index_selected_character(char_file_u& in_out_stored_character, const std::string& character_path,
    std::string& out_error)
{
    const long highest_id = top_idnum;
    if (!update_player_index_entry_from_store(&in_out_stored_character, character_path.c_str(), &out_error)) {
        return false;
    }

    // A file repaired since the boot can hold an ID the record has never seen.
    if (top_idnum > highest_id) {
        record_player_id(top_idnum);
    }
    return true;
}

AccountCharacterSelection select_account_character(descriptor_data& connection,
    const account::AccountData& account_data, std::string_view character_name)
{
    struct descriptor_data* d = &connection;
    const std::string selected_character_name(character_name);
    struct char_file_u tmp_store;
    int player_i;
    std::string error_message;

    const std::vector<ActiveAccountCharacterSession> active_sessions = active_account_character_sessions(d, account_data);
    if (!account_session_allows_character_selection_with_unlock(account_data, active_sessions, selected_character_name)) {
        return refused_selection(active_account_session_restriction_message(account_data, active_sessions));
    }

    std::string object_file_bytes;
    if (account::read_account_character_file(kAccountStorageRoot, d->account_name, selected_character_name, &tmp_store, &error_message)) {
        if (!load_object_save_bytes_for_character(kAccountStorageRoot, selected_character_name, &object_file_bytes, &error_message)) {
            return refused_selection("That linked character is missing required object-save data in account storage.", error_message);
        }
        use_listed_name(tmp_store, selected_character_name);
        const std::string character_path = account::account_character_player_path(kAccountStorageRoot, d->account_name, selected_character_name);
        if (!index_selected_character(tmp_store, character_path, error_message)) {
            return refused_selection("That linked character cannot be loaded from account storage.", error_message);
        }
        player_i = tmp_store.player_index;
    } else {
        const std::string read_error = error_message;
        bool account_character_exists = false;
        std::string inspect_error;
        if (!account::inspect_account_character_file(kAccountStorageRoot, d->account_name, selected_character_name, &account_character_exists, &inspect_error)) {
            return refused_selection("That linked character could not be loaded from account storage.", inspect_error);
        }
        if (account_character_exists) {
            return refused_selection("That linked character could not be loaded from account storage.", read_error);
        }

        account::CharacterMigrationData migration;
        if (!account::ensure_character_migration(kAccountStorageRoot, d->account_name, selected_character_name, time(0), &migration, &error_message)) {
            return refused_selection("That linked character is not ready for account-backed play yet.", error_message);
        }

        if (migration.player_file.present) {
            vmudlog(BRF, "Migrated legacy character %s into account %s on first selection",
                migration.character_name.c_str(), d->account_name);
        }

        if (!account::read_account_character_file(kAccountStorageRoot, d->account_name, selected_character_name, &tmp_store, &error_message)) {
            return refused_selection("That linked character could not be loaded from account storage.", error_message);
        }
        use_listed_name(tmp_store, selected_character_name);
        const std::string character_path = account::account_character_player_path(kAccountStorageRoot, d->account_name, selected_character_name);
        if (!index_selected_character(tmp_store, character_path, error_message)) {
            return refused_selection("That linked character cannot be loaded from account storage.", error_message);
        }
        player_i = tmp_store.player_index;

        if (!load_object_save_bytes_for_character(kAccountStorageRoot, selected_character_name, &object_file_bytes, &error_message)) {
            return refused_selection("That linked character is missing required object-save data in account storage.", error_message);
        }
    }

    if (IS_SET(tmp_store.specials2.act, PLR_DELETED)) {
        return refused_selection("That linked character is deleted and cannot be selected.\n\r");
    }

    d->pos = player_i;
    const bool created_selection_character = ensure_descriptor_character_for_account_selection(d);
    store_to_char(&tmp_store, d->character);
    strncpy(d->pwd, tmp_store.pwd, MAX_PWD_LENGTH);
    d->pwd[MAX_PWD_LENGTH] = '\0';

    AccountCharacterSelection selection;
    selection.failed_logins = d->character->specials2.bad_pws;
    d->character->specials2.bad_pws = 0;
    save_char(d->character, d->character->specials2.load_room, 0);
    stage_account_backed_object_bytes_for_character(d->character, object_file_bytes.data(), object_file_bytes.size());
    if (!account::clear_account_character_runtime_support_files(kAccountStorageRoot, selected_character_name, &error_message)) {
        clear_account_backed_object_bytes_for_character(d->character);
        if (created_selection_character) {
            d->character->desc = nullptr;
            free_char(d->character);
            d->character = nullptr;
            d->pos = -1;
        }
        return refused_selection("That linked character could not prepare its runtime support files for account-backed play.", error_message);
    }

    selection.selected = true;
    return selection;
}

Admission admit_selected_character(descriptor_data& connection)
{
    struct descriptor_data* d = &connection;

    if (isbanned(d->host) == BAN_SELECT && !PLR_FLAGGED(d->character, PLR_SITEOK)) {
        clear_account_backed_object_bytes_for_character(d->character);
        SEND_TO_Q("Sorry, this character has not been cleared for login from your site!\n\r", d);
        STATE(d) = CON_CLOSE;
        vmudlog(NRM, "Connection attempt for %s denied from %s", GET_NAME(d->character), d->host);
        return Admission::Refused;
    }

    if (GET_LEVEL(d->character) < restrict) {
        clear_account_backed_object_bytes_for_character(d->character);
        SEND_TO_Q("The game is temporarily restricted.\r\nTry again later.", d);
        SEND_TO_Q(wizlock_msg, d);
        SEND_TO_Q("\n\r", d);
        STATE(d) = CON_CLOSE;
        vmudlog(NRM, "Request for login denied for %s [%s] (wizlock)", GET_NAME(d->character), d->host);
        return Admission::Refused;
    }

    if (reconnect_to_body_in_game(d)) {
        return Admission::Reconnected;
    }

    if (refuse_shared_player_id(*d)) {
        return Admission::Refused;
    }

    return Admission::Admitted;
}

bool claim_account_session(descriptor_data& connection,
    const account::AccountData& account_data, std::string& out_refusal)
{
    const std::vector<ActiveAccountCharacterSession> active_sessions = active_account_character_sessions(&connection, account_data);
    if (!consume_account_character_selection_unlock(account_data, active_sessions, GET_NAME(connection.character))) {
        out_refusal = active_account_session_restriction_message(account_data, active_sessions);
        return false;
    }

    return true;
}

// True while the connection's account still owns its selected character. Another connection can
// delete, rename or move the character while this one waits at the menu, and the name can then
// belong to a new character, so the player ID has to match too.
static bool still_owns_selected_character(const descriptor_data& connection)
{
    if (connection.account_name[0] == '\0') {
        return true;
    }

    const std::string name = GET_NAME(connection.character);
    std::string owner_account;
    std::string error_message;
    if (!account::find_linked_character_owner_account(kAccountStorageRoot, name, &owner_account, &error_message)) {
        vmudlog(NRM, "SYSERR: could not find the account that owns %s: %s", name.c_str(), error_message.c_str());
        return false;
    }

    if (!ascii::equals_ignoring_case(owner_account, connection.account_name)) {
        return false;
    }

    char_file_u stored_character { };
    const bool was_read = account::read_account_character_file(
        kAccountStorageRoot, owner_account, name, &stored_character, &error_message);
    if (!was_read) {
        // This says nothing about a new character, and the player may only be reconnecting to a
        // body already in the game.
        vmudlog(NRM, "SYSERR: could not check the player ID saved for %s: %s", name.c_str(), error_message.c_str());
        return true;
    }
    return stored_character.specials2.idnum == GET_IDNUM(connection.character);
}

// Gives character every saved value of stored_character, and ends its hiding, sneaking and race
// senses. Other values that are never saved stay, such as an immortal's invisibility and arrival
// texts, and abs_number, which looting protection goes by.
static void replace_saved_values(char_data& character, const char_file_u& stored_character)
{
    // store_to_char adds the saved affects to the old ones, and drops the old texts and aliases
    // without freeing them.
    while (character.affected != nullptr) {
        affect_remove(&character, character.affected);
    }
    // Hiding, sneaking and an old race's senses are not affects, so nothing above ends them.
    character.specials.affected_by = 0;
    GET_HIDING(&character) = 0;
    free_aliases(character);
    stop_editing_text({ &character.player.name, &character.player.title, &character.player.short_descr,
        &character.player.long_descr, &character.player.description });
    RELEASE(character.player.name);
    RELEASE(character.player.title);
    RELEASE(character.player.short_descr);
    RELEASE(character.player.long_descr);
    RELEASE(character.player.description);
    store_to_char(&stored_character, &character);
}

// Gives the connection's selected account character the values it is saved with now, and points
// connection.pos at its player index entry. Returns false when the saved character cannot be used;
// the connection has then been told and is closing. not_done completes "it ..." in the player's
// message and the log, such as "has not entered the game".
static bool reload_saved_character(descriptor_data& connection, const std::string& not_done)
{
    if (connection.account_name[0] == '\0') {
        return true;
    }

    const std::string name = GET_NAME(connection.character);
    char_file_u stored_character { };
    std::string error_message;
    bool usable = account::read_account_character_file(
        kAccountStorageRoot, connection.account_name, name, &stored_character, &error_message);
    if (usable && IS_SET(stored_character.specials2.act, PLR_DELETED)) {
        usable = false;
        error_message = "it is deleted.";
    }

    if (!usable) {
        clear_account_backed_object_bytes_for_character(connection.character);
        const std::string message = "This character could not be loaded, so it " + not_done
            + ". Please contact an immortal.\n\r";
        SEND_TO_Q(message.c_str(), &connection);
        STATE(&connection) = CON_CLOSE;
        vmudlog(NRM, "SYSERR: %s %s: the saved character could not be used: %s",
            name.c_str(), not_done.c_str(), error_message.c_str());
        return false;
    }

    use_listed_name(stored_character, name);
    const int player_index = ensure_player_index_entry(name.c_str());
    stored_character.player_index = player_index;
    connection.pos = player_index;
    replace_saved_values(*connection.character, stored_character);
    return true;
}

// Stages an account character's objects as they are saved now. The ones staged at selection may be
// out of date, or gone: another connection's login of the same character uses them up. Returns
// false when they cannot be read; the connection has then been told and is closing.
static bool stage_saved_objects(descriptor_data& connection)
{
    if (connection.account_name[0] == '\0') {
        return true;
    }

    const std::string name = GET_NAME(connection.character);
    std::string object_bytes;
    std::string error_message;
    if (!load_object_save_bytes_for_character(kAccountStorageRoot, name, &object_bytes, &error_message)) {
        clear_account_backed_object_bytes_for_character(connection.character);
        SEND_TO_Q("This character's saved belongings could not be read, so it has not entered the game. Please contact an immortal.\n\r", &connection);
        STATE(&connection) = CON_CLOSE;
        vmudlog(NRM, "SYSERR: %s was kept out of the game: saved objects could not be read: %s",
            name.c_str(), error_message.c_str());
        return false;
    }

    stage_account_backed_object_bytes_for_character(connection.character, object_bytes.data(), object_bytes.size());
    return true;
}

// Turns the connection away when its account no longer owns the selected character. Returns true
// when refused; the connection has been told and is closing.
static bool refuse_unowned_character(descriptor_data& connection)
{
    if (still_owns_selected_character(connection)) {
        return false;
    }

    clear_account_backed_object_bytes_for_character(connection.character);
    SEND_TO_Q("This character is no longer available on your account. Please log in again.\n\r", &connection);
    STATE(&connection) = CON_CLOSE;
    vmudlog(NRM, "%s [%s] was turned away: account %s no longer owns that character.",
        GET_NAME(connection.character), connection.host, connection.account_name);
    return true;
}

// Brings the selected character up to date (reload_saved_character) and returns true when it may
// be deleted from the menu. Otherwise tells the player why and leaves the connection at the
// character menu or closing.
static bool may_delete_selected_character(descriptor_data& connection)
{
    if (refuse_unowned_character(connection)) {
        return false;
    }

    if (!reload_saved_character(connection, "has not been deleted")) {
        return false;
    }

    const char_data& selected = *connection.character;
    bool in_game = false;
    for (const char_data* other = character_list; other != nullptr && !in_game; other = other->next) {
        in_game = !IS_NPC(other) && is_own_body(selected, *other);
    }

    const char* refusal = nullptr;
    if (in_game) {
        refusal = "\n\rThat character is in the game. Quit there first.\n\r";
    } else if (GET_LEVEL(&selected) >= LEVEL_GOD) {
        refusal = "\n\rYou are immortal. Forget it.\n\r";
    } else if (GET_LEVEL(&selected) > 20) {
        refusal = "\n\rPlease ask an Arata or higher to delete you.\n\r";
    }

    if (refusal == nullptr) {
        return true;
    }

    SEND_TO_Q(refusal, &connection);
    show_character_menu(&connection);
    STATE(&connection) = CON_SLCT;
    return false;
}

void enter_game(descriptor_data& connection)
{
    struct descriptor_data* d = &connection;
    char buf[1000];
    int tmp;
    long s;

    extern long secs_to_unretire(const struct char_data*);

    if (refuse_unowned_character(connection)) {
        return;
    }

    if (reconnect_to_body_in_game(d)) {
        return;
    }

    if (refuse_shared_player_id(connection)) {
        return;
    }

    if (!reload_saved_character(connection, "has not entered the game")) {
        return;
    }

    if (!stage_saved_objects(connection)) {
        return;
    }

    reset_char(d->character);
    // Only a character with no connection is freed by a login's casts (extract_char).
    if (!load_character(d->character)) {
        log("SYSERR: enter_game: the character was freed while logging in; "
            "closing the connection.");
        d->character = nullptr;
        STATE(d) = CON_CLOSE;
        return;
    }
    // extract_char with no room to go to sent the character back to the menu.
    if (d->character->in_room == NOWHERE) {
        vmudlog(NRM, "SYSERR: %s left the game while logging in; back to the menu.",
            GET_NAME(d->character));
        return;
    }
    // Apply account PPC before save_char so the just-loaded copy cannot overwrite a
    // sibling's newer PPC (also prefers an online sibling's in-memory PPC over disk).
    ppc_apply_account_to_character(d->account_name, d->character);
    save_char(d->character, d->character->in_room, 0);
    STATE(d) = CON_PLYNG;
    report_news(d->character);
    report_mail(d->character);
    send_to_char(WELC_MESSG, d->character);

    send_to_char("\n\r", d->character);

    /* if level 0, start out the new character */
    if (!GET_LEVEL(d->character)) {
        do_start(d->character);
        send_to_char(START_MESSG, d->character);
    }

    /* set character's energy to full on log-in */
    d->character->specials.ENERGY = ENE_TO_HIT;

    /* ensure character has correct practice sessions available on log-in */
    d->character->update_available_practice_sessions();

    if (!d->pProtocol)
        d->pProtocol = ProtocolCreate();
    ProtocolNegotiate(d);
    MSDPNoteGameEntry(d);

    // This look also sends the MSDP room information.
    do_look(d->character, "", 0, 0, 0);
    Crash_report_object_refreshes(d->character);

    /* report how long they must wait until unretire */
    if (IS_SET(PLR_FLAGS(d->character), PLR_RETIRED)) {
        if ((s = secs_to_unretire(d->character)) > 0) {
            sprintf(buf, "You may unretire in ");
            if ((tmp = (int)(s / 86400)))
                sprintf(buf + strlen(buf), "%d day%s.\r\n", tmp,
                    tmp == 1 ? "" : "s");
            else if ((tmp = (int)(s / 3600)))
                sprintf(buf + strlen(buf), "%d hour%s.\r\n", tmp,
                    tmp == 1 ? "" : "s");
            else if ((tmp = (int)(s / 60)))
                sprintf(buf + strlen(buf), "%d minute%s.\r\n", tmp,
                    tmp == 1 ? "" : "s");
            else
                sprintf(buf + strlen(buf), "%ld second%s.\r\n", s,
                    s == 1 ? "" : "s");
        } else {
            sprintf(buf, "You may unretire now.\r\nType leave to leave the retirement home.\r\n");
        }

        send_to_char(buf, d->character);
    }
    d->prompt_mode = 1;
    REMOVE_BIT(PRF_FLAGS(d->character), PRF_DISPTEXT);
    d->character->temp = 0;
    update_memory_list(d->character);
}

/* The tail of character creation, shared by the prompted and the skipped path so the two
   cannot drift apart. Leaves the connection in the state to continue from: the character menu,
   or where introduce_char sent a refused character's player. */
static void finish_new_character_creation(struct descriptor_data* d)
{
    /* Give them an autowimpy of 10 */
    WIMP_LEVEL(d->character) = 10;
    if (!introduce_char(d)) {
        // d->character may be freed and null here.
        return;
    }
    show_character_menu(d);
    STATE(d) = CON_SLCT;
    vmudlog(NRM, "%s [%s] new player.", GET_NAME(d->character), d->host);
}

static const char* const kDefaultColourSetPrompt = "\r\n"
                                                   "On RotS, you are allowed to create your own colour scheme.\r\n"
                                                   "However, many new players find this burdensome, and prefer\r\n"
                                                   "a quick way to enable colours; thus, we have made available\r\n"
                                                   "a default set of colours to satisfy those players who rather\r\n"
                                                   "dive into the game than muck around in the RotS manual pages.\r\n"
                                                   "\r\n"
                                                   "Please note that you may disable ANSI colours at any time by\r\n"
                                                   "typing 'colour off'; furthermore, we encourage you to read\r\n"
                                                   "our manual entry on how to define your own, personalized set\r\n"
                                                   "of colours via the 'help colour' or 'manual general colour'\r\n"
                                                   "commands.\r\n"
                                                   "\r\n"
                                                   "Do you wish to enable the default colour set (Y/N)? ";

/* A player's colour scheme and latin-1 choice live on the account, so ask for them only
   on the account's first character. On any later character, answering would overwrite a
   scheme the player already tuned; inherit it silently instead. Returns the state to
   continue from. */
static int begin_creation_appearance_prompts(struct descriptor_data* d)
{
    if (ppc_account_has_preferences(d->account_name)) {
        ppc_apply_account_to_character(d->account_name, d->character);
        finish_new_character_creation(d);
        return STATE(d);
    }

    SEND_TO_Q(kDefaultColourSetPrompt, d);
    return CON_COLOR;
}

// Why name may not be a new character's name, in words for the player, or nothing if it may be.
// The words never name the forbidden word that matched: staff keep that list.
static std::optional<std::string> new_character_name_refusal(const std::string& name)
{
    // fill_word lowercases the text it is given; valid_name logs the name as typed.
    std::string lowercased_name = name;
    if (fill_word(lowercased_name.data())) {
        return "That word cannot be used as a character name.";
    }
    if (name.size() < MIN_NAME_LENGTH || name.size() > MAX_NAME_LENGTH) {
        return "Character names must be " + std::to_string(MIN_NAME_LENGTH) + " to "
            + std::to_string(MAX_NAME_LENGTH) + " letters long.";
    }
    std::string checked_name = name;
    if (valid_name(checked_name.data())) {
        return std::nullopt;
    }
    return "That name contains a word that is not allowed, or is already used for something in the game.";
}

// Advances the login, account, character-creation, and menu state machine for d.
// Bug: passes signed char to isspace in multiple states (UB on Latin-1).
void nanny(struct descriptor_data* d, char* arg)
{
    char buf[1000];
    int player_i, load_result;
    char tmp_name[20];
    struct char_file_u tmp_store;

    int load_char(char* name, struct char_file_u* char_element);

    switch (STATE(d)) {
    case CON_NME: /* wait for input of name */
        if (!d->character) {
            CREATE(d->character, struct char_data, 1);
            clear_char(d->character, MOB_VOID);
            register_pc_char(d->character);
            d->character->desc = d;
            SET_BIT(PRF_FLAGS(d->character), PRF_LATIN1);
        }

        for (; isspace(*arg); arg++)
            continue;

        /* blank input = we disconnect you */
        if (!*arg) {
            STATE(d) = CON_CLOSE;
            return;
        }

        {
            account::AccountData account_data;
            std::string error_message;
            if (account::read_account_file_by_email(kAccountStorageRoot, arg, &account_data, &error_message)) {
                start_account_login(d, arg);
                return;
            }

            if (error_message == "No account exists for that email address.") {
                std::string normalized_email = account::normalize_email(arg);
                set_account_login_email(d, normalized_email);
                SEND_TO_Q("No account exists for that email address.\n\rCreate one? (Y/N): ", d);
                STATE(d) = CON_ACCTNEWCNF;
                return;
            }

            SEND_TO_Q((error_message + "\n\rAccount email: ").c_str(), d);
            clear_account_login_state(d);
            STATE(d) = CON_NME;
            return;
        }
        break;
    case CON_NMECNF: /* wait for conf. of new name */
        for (; isspace(*arg); arg++)
            continue;

        if (is_abbrev(arg, "yes")) {
            /* they're banned */
            if (isbanned(d->host) >= BAN_NEW) {
                vmudlog(NRM, "Request for new char %s denied from [%s] (siteban)",
                    GET_NAME(d->character), d->host);
                SEND_TO_Q("Sorry, new characters not allowed from your site!\n\r", d);
                STATE(d) = CON_CLOSE;
                return;
            }

            /* we're wizlocked */
            if (restrict) {
                SEND_TO_Q("Sorry, new players can't be created at the moment.\r\n",
                    d);
                SEND_TO_Q(wizlock_msg, d);
                SEND_TO_Q("\n\r", d);
                vmudlog(NRM, "Request for new char %s denied from %s (wizlock)",
                    GET_NAME(d->character), d->host);
                STATE(d) = CON_CLOSE;
                return;
            }

            // Checked again because the list of forbidden words may have changed since the name was typed.
            if (new_character_name_refusal(GET_NAME(d->character))) {
                SEND_TO_Q("Illegal name, please try another: ", d);
                RELEASE(GET_NAME(d->character));
                d->character->player.name = 0;
                // CON_NME would read the next name as an account email address.
                STATE(d) = *d->account_name ? CON_ACCTNEWCHAR : CON_NME;
                break;
            }

            SEND_TO_Q("New character.\n\r", d);
            if (*d->account_name) {
                set_account_only_character_password(d);
                SEND_TO_Q("What is your sex (M/F)? ", d);
                STATE(d) = CON_QSEX;
            } else {
                sprintf(buf, "Please enter a password for %s: ",
                    GET_NAME(d->character));
                SEND_TO_Q(buf, d);
                echo_off(d->descriptor);
                STATE(d) = CON_PWDGET;
            }

            vmudlog(BRF, "%s [%s] has connected (new character).",
                GET_NAME(d->character), d->host);
        } else if (is_abbrev(arg, "no")) {
            if (*d->account_name) {
                account::AccountData account_data;
                if (account::read_account_file(kAccountStorageRoot, d->account_name, &account_data, nullptr))
                    show_account_menu(d, account_data);
                else
                    show_account_email_prompt(d);
                RELEASE(GET_NAME(d->character));
                d->character->player.name = 0;
                STATE(d) = *d->account_name ? CON_ACCTMENU : CON_NME;
                break;
            }

            SEND_TO_Q("\n\rOk, what name would you like to use, then? ", d);
            RELEASE(GET_NAME(d->character));
            d->character->player.name = 0;
            STATE(d) = CON_NME;
        } else
            SEND_TO_Q("Please type yes or no: ", d);
        break;
    case CON_PWDNRM: /* get pwd for known player	*/
        /* turn echo back on */
        echo_on(d->descriptor);

        for (; isspace(*arg); arg++)
            continue;

        if (!*arg)
            close_socket(d);
        else {
            if (strncmp(CRYPT(arg, d->pwd), d->pwd, MAX_PWD_LENGTH)) {
                vmudlog(BRF, "Bad PW: %s [%s]",
                    GET_NAME(d->character), d->host);
                d->character->specials2.bad_pws++;
                save_char(d->character, d->character->specials2.load_room, 0);

                if (++(d->bad_pws) >= 5) { /* 5 strikes and you're out. */
                    SEND_TO_Q("Wrong password... disconnecting.\n\r", d);
                    STATE(d) = CON_CLOSE;
                } else {
                    SEND_TO_Q("Wrong password.\n\rPassword: ", d);
                    echo_off(d->descriptor);
                }
                return;
            }

            load_result = d->character->specials2.bad_pws;
            d->character->specials2.bad_pws = 0;
            save_char(d->character, d->character->specials2.load_room, 0);

            complete_existing_character_login(d, load_result);
        }
        break;
    case CON_ACCTPWD: /* get password for account login */
        echo_on(d->descriptor);

        for (; isspace(*arg); arg++)
            continue;

        if (!*arg) {
            close_socket(d);
            return;
        } else {
            account::AccountData account_data;
            std::string error_message;

            if (!account::authenticate_account_by_email(kAccountStorageRoot, d->account_email, arg, &account_data, &error_message)) {
                if (error_message == "Account email verification is still pending.") {
                    if (!account::start_email_verification(kAccountStorageRoot, account_data.account_name, time(0), &account_data, &error_message)) {
                        SEND_TO_Q((error_message + "\n\rAccount email: ").c_str(), d);
                        clear_account_login_state(d);
                        STATE(d) = CON_NME;
                        return;
                    }

                    if (account_data.email_verified) {
                        SEND_TO_Q("Your account was verified while you were logging in.\n\r", d);
                        handle_account_authenticated(d, account_data);
                        return;
                    }

                    set_account_login_name(d, account_data.account_name);
                    set_account_login_email(d, account_data.normalized_email);
                    *d->account_password = '\0';
                    d->bad_pws = 0;
                    SEND_TO_Q("Your account exists but its email address is still pending verification.\n\rA verification code has been emailed to you and is valid for 15 minutes.\n\r", d);
                    show_account_verification_prompt(d);
                    STATE(d) = CON_ACCTVERIFY;
                    return;
                }

                mudlog_account_event(d, "Bad account password");
                account::record_account_login_failure(kAccountStorageRoot, d->account_email, d->host, time(0), nullptr);
                if (++(d->bad_pws) >= 5) {
                    SEND_TO_Q("Invalid account credentials.\n\r", d);
                    d->state_deadline = time(0) + ACCOUNT_RESET_MENU_TIMEOUT_SECONDS;
                    show_account_reset_menu(d);
                    STATE(d) = CON_ACCTPWDFAIL;
                } else {
                    SEND_TO_Q("Invalid account credentials.\n\rAccount password: ", d);
                    echo_off(d->descriptor);
                }
                return;
            }

            handle_account_authenticated(d, account_data);
        }
        break;
    case CON_ACCTVERIFY:
        for (; isspace(*arg); arg++)
            continue;

        if (!*arg || is_abbrev(arg, "cancel")) {
            clear_account_login_state(d);
            d->bad_pws = 0;
            show_account_email_prompt(d);
            STATE(d) = CON_NME;
            return;
        }

        if (is_abbrev(arg, "resend")) {
            account::AccountData account_data;
            std::string error_message;
            if (!account::start_email_verification(kAccountStorageRoot, d->account_name, time(0), &account_data, &error_message)) {
                SEND_TO_Q((error_message + "\n\r").c_str(), d);
            } else {
                if (account_data.email_verified) {
                    SEND_TO_Q("Your account is already verified.\n\r", d);
                    handle_account_authenticated(d, account_data);
                    return;
                }

                set_account_login_name(d, account_data.account_name);
                set_account_login_email(d, account_data.normalized_email);
                SEND_TO_Q("A new verification code has been emailed to you. It is valid for 15 minutes.\n\r", d);
            }

            show_account_verification_prompt(d);
            STATE(d) = CON_ACCTVERIFY;
            return;
        }

        {
            account::AccountData account_data;
            std::string error_message;
            if (!account::complete_email_verification(kAccountStorageRoot, d->account_name, arg, "email-code", time(0), &account_data, &error_message)) {
                if (++(d->bad_pws) >= 5) {
                    SEND_TO_Q("Too many invalid verification attempts... disconnecting.\n\r", d);
                    STATE(d) = CON_CLOSE;
                    return;
                }

                SEND_TO_Q((error_message + "\n\r").c_str(), d);
                show_account_verification_prompt(d);
                STATE(d) = CON_ACCTVERIFY;
                return;
            }

            d->bad_pws = 0;
            SEND_TO_Q("Email address verified.\n\r", d);
            handle_account_authenticated(d, account_data);
        }
        break;
    case CON_ACCTPWDFAIL: /* password attempts exhausted -- offer a reset */
        for (; isspace(*arg); arg++)
            continue;

        if (*arg == '0') {
            d->state_deadline = 0;
            SEND_TO_Q("Goodbye.\n\r", d);
            STATE(d) = CON_CLOSE;
            return;
        }

        if (*arg == '1') {
            long code_expires_at = 0;
            // Keep player-visible text, state, and deadline identical across sent, cooldown,
            // and no-account outcomes to avoid leaking account existence. The log records every
            // request and singles out only a failed send; no-account and cooldown deliberately
            // log the same.
            const bool reset_code_sent = account::start_password_reset(kAccountStorageRoot, d->account_email, time(0), &code_expires_at, nullptr);
            mudlog_account_event(d,
                reset_code_sent ? "Account password reset requested"
                                : "Account password reset send failed");

            d->bad_pws = 0;
            d->state_deadline = code_expires_at;
            SEND_TO_Q("\n\rIf an account exists for that address, a reset code has been sent to it.\n\r"
                      "The code is valid for 15 minutes.\n\r"
                      "\n\rReset code: ",
                d);
            STATE(d) = CON_ACCTFORGOTCODE;
            return;
        }

        show_account_reset_menu(d);
        return;
    case CON_ACCTFORGOTCODE: /* reset code from the email */
        echo_on(d->descriptor);

        for (; isspace(*arg); arg++)
            continue;

        if (!*arg) {
            d->state_deadline = 0;
            STATE(d) = CON_CLOSE;
            return;
        }

        {
            // Pre-check without consuming (complete_password_reset verifies again; a correct code
            // never charges an attempt). Ignore the account layer's specific error text and enforce
            // a uniform descriptor attempt cap so unknown emails cannot be distinguished from real
            // accounts. The descriptor cap is only what the player sees; the account layer's
            // persistent attempt cap is what durably kills the code across reconnects.
            if (!account::verify_password_reset_code(kAccountStorageRoot, d->account_email, arg, time(0), nullptr)) {
                *d->account_character_name = '\0';

                if (++(d->bad_pws) >= account::MAX_PASSWORD_RESET_ATTEMPTS) {
                    d->state_deadline = 0;
                    SEND_TO_Q("\n\rToo many invalid reset codes.\n\rPlease reconnect and try again.\n\r", d);
                    STATE(d) = CON_CLOSE;
                    return;
                }

                SEND_TO_Q("\n\rThat reset code is invalid.\n\rReset code: ", d);
                return;
            }
        }

        strncpy(d->account_character_name, arg, sizeof(d->account_character_name) - 1);
        d->account_character_name[sizeof(d->account_character_name) - 1] = '\0';

        SEND_TO_Q("\n\rNew account password: ", d);
        echo_off(d->descriptor);
        STATE(d) = CON_ACCTFORGOTNEW;
        return;
    case CON_ACCTFORGOTNEW: /* new password after a verified reset code */
        echo_on(d->descriptor);

        for (; isspace(*arg); arg++)
            continue;

        if (!*arg || strlen(arg) > MAX_ACCOUNT_PASSWORD_LENGTH) {
            SEND_TO_Q("\n\rIllegal password.\n\rNew account password: ", d);
            *d->account_password = '\0';
            echo_off(d->descriptor);
            return;
        }

        {
            std::string error_message;
            if (!account::is_valid_password(arg, &error_message)) {
                SEND_TO_Q(("\n\r" + error_message + "\n\rNew account password: ").c_str(), d);
                *d->account_password = '\0';
                echo_off(d->descriptor);
                return;
            }
        }

        strncpy(d->account_password, arg, MAX_ACCOUNT_PASSWORD_LENGTH);
        d->account_password[MAX_ACCOUNT_PASSWORD_LENGTH] = '\0';
        SEND_TO_Q("\n\rRetype the new password: ", d);
        echo_off(d->descriptor);
        STATE(d) = CON_ACCTFORGOTCNF;
        return;

    case CON_ACCTFORGOTCNF: /* confirm the new password and apply the reset */
        echo_on(d->descriptor);

        for (; isspace(*arg); arg++)
            continue;

        if (strcmp(arg, d->account_password)) {
            SEND_TO_Q("\n\rPasswords don't match... start over.\n\rNew account password: ", d);
            *d->account_password = '\0';
            echo_off(d->descriptor);
            STATE(d) = CON_ACCTFORGOTNEW;
            return;
        }

        {
            const std::string reset_code = d->account_character_name;
            const std::string new_password = d->account_password;
            *d->account_password = '\0';
            *d->account_character_name = '\0';
            d->state_deadline = 0;

            account::AccountData account_data;
            std::string error_message;
            if (!account::complete_password_reset(kAccountStorageRoot, d->account_email, reset_code,
                    new_password, time(0), &account_data, &error_message)) {
                mudlog_account_event(d, "Account password reset failed");
                SEND_TO_Q("\n\rThat reset code is not valid.\n\rPlease reconnect and try again.\n\r", d);
                STATE(d) = CON_CLOSE;
                return;
            }

            const bool had_active_session
                = !active_account_character_sessions(d, account_data).empty();
            mudlog_account_event(d,
                had_active_session ? "Account password reset completed (session active)"
                                   : "Account password reset completed",
                account_data.normalized_email.c_str());

            SEND_TO_Q("\n\rYour password has been updated.\n\r"
                      "Please log in again with your new password.\n\r",
                d);
            STATE(d) = CON_CLOSE;
            return;
        }
    case CON_ACCTSLCT: /* get linked character for authenticated account */
        for (; isspace(*arg); arg++)
            continue;

        if (!*arg) {
            account::AccountData account_data;
            if (account::read_account_file(kAccountStorageRoot, d->account_name, &account_data, nullptr))
                show_account_character_prompt(d, account_data);
            else {
                SEND_TO_Q("The account could not be reloaded. Returning to the account email prompt.\n\rAccount email: ", d);
                clear_account_login_state(d);
                STATE(d) = CON_NME;
            }
            return;
        } else {
            account::AccountData account_data;
            std::string error_message;
            if (!account::read_account_file(kAccountStorageRoot, d->account_name, &account_data, &error_message)) {
                SEND_TO_Q("The account could not be reloaded. Returning to the account email prompt.\n\rAccount email: ", d);
                clear_account_login_state(d);
                STATE(d) = CON_NME;
                return;
            }

            // Single-letter sort and filter keys. New names are a minimum of 3 characters (valid_name,
            // ban.cpp); the shortest linked legacy names in live data are 2, so no name collides. A
            // one-letter legacy character, were one ever linked, is still selectable by number.
            if (strlen(arg) == 1) {
                const char key = LOWER(*arg);
                account::RosterSort new_sort = static_cast<account::RosterSort>(d->roster_sort);
                account::RosterFilter new_filter = static_cast<account::RosterFilter>(d->roster_filter);
                bool handled = true;
                bool sort_changed = false;

                switch (key) {
                case 'a':
                    sort_changed = (new_sort != account::RosterSort::Name);
                    new_sort = account::RosterSort::Name;
                    break;
                case 'l':
                    sort_changed = (new_sort != account::RosterSort::Level);
                    new_sort = account::RosterSort::Level;
                    break;
                case 'c':
                    sort_changed = (new_sort != account::RosterSort::Race);
                    new_sort = account::RosterSort::Race;
                    break;
                case 's':
                    sort_changed = (new_sort != account::RosterSort::Side);
                    new_sort = account::RosterSort::Side;
                    break;
                case 'w':
                    new_filter = (new_filter == account::RosterFilter::Warrior) ? account::RosterFilter::None : account::RosterFilter::Warrior;
                    break;
                case 'r':
                    new_filter = (new_filter == account::RosterFilter::Ranger) ? account::RosterFilter::None : account::RosterFilter::Ranger;
                    break;
                case 't':
                    new_filter = (new_filter == account::RosterFilter::Mystic) ? account::RosterFilter::None : account::RosterFilter::Mystic;
                    break;
                case 'm':
                    new_filter = (new_filter == account::RosterFilter::Mage) ? account::RosterFilter::None : account::RosterFilter::Mage;
                    break;
                default:
                    handled = false;
                    break;
                }

                if (handled) {
                    d->roster_sort = static_cast<int>(new_sort);
                    d->roster_filter = static_cast<int>(new_filter);
                    if (sort_changed)
                        d->roster_sort_dirty = true;
                    show_account_character_prompt(d, account_data);
                    return;
                }
            }

            if (!strcmp(arg, "0")) {
                // Leaving the roster back to the account menu is one of the two places a changed
                // sort gets persisted (the other is a successful character selection, below).
                persist_roster_sort_if_dirty(d, account_data);
                show_account_menu(d, account_data);
                STATE(d) = CON_ACCTMENU;
                return;
            }

            std::string selected_character_name;
            if (!account::select_linked_character(kAccountStorageRoot, account_data, arg,
                    static_cast<account::RosterSort>(d->roster_sort), static_cast<account::RosterFilter>(d->roster_filter),
                    &selected_character_name, &error_message)) {
                SEND_TO_Q((error_message + "\n\r").c_str(), d);
                show_account_character_prompt(d, account_data);
                return;
            }

            const AccountCharacterSelection selection
                = select_account_character(*d, account_data, selected_character_name);
            if (!selection.selected) {
                SEND_TO_Q(selection.refusal.c_str(), d);
                show_account_character_prompt(d, account_data);
                return;
            }

            // Selecting a character is the other way a player leaves the roster (see the "0"
            // branch above) -- persist a changed sort here too, or it is silently lost every time
            // a player actually plays instead of backing out to the account menu first.
            persist_roster_sort_if_dirty(d, account_data);
            complete_existing_character_login(d, selection.failed_logins);
        }
        break;
    case CON_ACCTNEWCNF:
        for (; isspace(*arg); arg++)
            continue;

        if (is_abbrev(arg, "yes")) {
            SEND_TO_Q("Create account.\n\rPlease enter a password: ", d);
            echo_off(d->descriptor);
            STATE(d) = CON_ACCTNEWPWD;
        } else if (is_abbrev(arg, "no")) {
            clear_account_login_state(d);
            show_account_email_prompt(d);
            STATE(d) = CON_NME;
        } else
            SEND_TO_Q("Please type yes or no: ", d);
        break;
    case CON_ACCTNEWPWD:
        for (; isspace(*arg); arg++)
            continue;

        if (!*arg || strlen(arg) > MAX_ACCOUNT_PASSWORD_LENGTH) {
            SEND_TO_Q("\n\rIllegal password.\n\rPlease enter a password: ", d);
            *d->account_password = '\0';
            return;
        }

        {
            std::string error_message;
            if (!account::is_valid_password(arg, &error_message)) {
                SEND_TO_Q(("\n\r" + error_message + "\n\rPlease enter a password: ").c_str(), d);
                *d->account_password = '\0';
                return;
            }
        }

        strncpy(d->account_password, arg, MAX_ACCOUNT_PASSWORD_LENGTH);
        d->account_password[MAX_ACCOUNT_PASSWORD_LENGTH] = '\0';
        SEND_TO_Q("Please retype your password: ", d);
        STATE(d) = CON_ACCTNEWPWDCNF;
        break;
    case CON_ACCTNEWPWDCNF:
        for (; isspace(*arg); arg++)
            continue;

        if (strcmp(arg, d->account_password)) {
            SEND_TO_Q("\n\rPasswords don't match... start over.\n\rPlease enter a password: ", d);
            *d->account_password = '\0';
            STATE(d) = CON_ACCTNEWPWD;
            return;
        }

        echo_on(d->descriptor);
        {
            account::AccountData account_data;
            std::string error_message;
            const std::string account_password = d->account_password;
            *d->account_password = '\0';
            if (!account::create_account_for_email(kAccountStorageRoot, d->account_email,
                    account_password.c_str(), time(0), &account_data, &error_message)) {
                SEND_TO_Q((error_message + "\n\rAccount email: ").c_str(), d);
                clear_account_login_state(d);
                STATE(d) = CON_NME;
                return;
            }

            if (!account::start_email_verification(kAccountStorageRoot, account_data.account_name, time(0), &account_data, &error_message)) {
                SEND_TO_Q((error_message + "\n\rAccount email: ").c_str(), d);
                clear_account_login_state(d);
                STATE(d) = CON_NME;
                return;
            }

            if (account_data.email_verified) {
                SEND_TO_Q("Account created.\n\rYour account was verified while it was being created.\n\r", d);
                handle_account_authenticated(d, account_data);
                return;
            }

            set_account_login_name(d, account_data.account_name);
            set_account_login_email(d, account_data.normalized_email);
            SEND_TO_Q("Account created.\n\rA verification code has been emailed to you and is valid for 15 minutes.\n\r", d);
            show_account_verification_prompt(d);
            STATE(d) = CON_ACCTVERIFY;
        }
        break;
    case CON_ACCTMENU:
        for (; isspace(*arg); arg++)
            continue;

        {
            account::AccountData account_data;
            std::string error_message;
            if (!account::read_account_file(kAccountStorageRoot, d->account_name, &account_data, &error_message)) {
                SEND_TO_Q("The account could not be reloaded. Returning to the account email prompt.\n\rAccount email: ", d);
                clear_account_login_state(d);
                STATE(d) = CON_NME;
                return;
            }

            switch (*arg) {
            case '0':
                mudlog_account_event(d, "Account logout");
                clear_account_login_state(d);
                // Defer disconnect to the CON_CLOSE sweep in comm.cpp so the farewell flushes;
                // calling close_socket() here would drop the text and free `d` underneath us.
                SEND_TO_Q("Goodbye.\n\r", d);
                STATE(d) = CON_CLOSE;
                break;
            case '1':
                show_account_character_list(d, account_data);
                show_account_menu(d, account_data);
                break;
            case '2':
                if (account_data.characters.empty()) {
                    SEND_TO_Q("\n\rNo linked characters are available to play.\n\r", d);
                    show_account_menu(d, account_data);
                } else {
                    account::RosterSort stored_sort = account::RosterSort::Account;
                    account::roster_sort_from_string(account_data.roster_sort, &stored_sort);
                    d->roster_sort = static_cast<int>(stored_sort);
                    d->roster_filter = static_cast<int>(account::RosterFilter::None);
                    d->roster_sort_dirty = false;
                    show_account_character_prompt(d, account_data);
                    STATE(d) = CON_ACCTSLCT;
                }
                break;
            case '3':
                SEND_TO_Q("Legacy character name: ", d);
                STATE(d) = CON_ACCTLINKNAME;
                break;
            case '4': {
                const std::vector<ActiveAccountCharacterSession> active_sessions = active_account_character_sessions(d, account_data);
                if (first_restricting_active_account_session_for_account(account_data, active_sessions) != nullptr) {
                    SEND_TO_Q(active_account_session_restriction_message(account_data, active_sessions).c_str(), d);
                    show_account_menu(d, account_data);
                    break;
                }
            }
                SEND_TO_Q("New character name: ", d);
                STATE(d) = CON_ACCTNEWCHAR;
                break;
            case '5':
                SEND_TO_Q("Current account password: ", d);
                echo_off(d->descriptor);
                STATE(d) = CON_ACCTRESETOLD;
                break;
            default:
                show_account_menu(d, account_data);
                break;
            }
        }
        break;
    case CON_ACCTLINKNAME:
        for (; isspace(*arg); arg++)
            continue;

        if (!_parse_name(arg, tmp_name)) {
            if ((player_i = load_char(tmp_name, &tmp_store)) < 0) {
                SEND_TO_Q("That legacy character could not be found.\n\r", d);
                account::AccountData account_data;
                if (account::read_account_file(kAccountStorageRoot, d->account_name, &account_data, nullptr))
                    show_account_menu(d, account_data);
                STATE(d) = CON_ACCTMENU;
                return;
            }

            set_account_character_name(d, tmp_name);
            SEND_TO_Q("Legacy character password: ", d);
            echo_off(d->descriptor);
            STATE(d) = CON_ACCTLEGPWD;
        } else {
            SEND_TO_Q("Invalid character name.\n\rLegacy character name: ", d);
        }
        break;
    case CON_ACCTLEGPWD: /* add existing character via account menu */
        echo_on(d->descriptor);

        for (; isspace(*arg); arg++)
            continue;

        if (!*arg) {
            SEND_TO_Q("Character linking cancelled.\n\r", d);
            *d->account_character_name = '\0';
            account::AccountData account_data;
            if (account::read_account_file(kAccountStorageRoot, d->account_name, &account_data, nullptr))
                show_account_menu(d, account_data);
            STATE(d) = CON_ACCTMENU;
            return;
        } else {
            char legacy_name[MAX_INPUT_LENGTH];
            strncpy(legacy_name, d->account_character_name, sizeof(legacy_name) - 1);
            legacy_name[sizeof(legacy_name) - 1] = '\0';

            if ((player_i = load_char(legacy_name, &tmp_store)) < 0) {
                SEND_TO_Q("That legacy character could not be found.\n\r", d);
                *d->account_character_name = '\0';
                account::AccountData account_data;
                if (account::read_account_file(kAccountStorageRoot, d->account_name, &account_data, nullptr))
                    show_account_menu(d, account_data);
                STATE(d) = CON_ACCTMENU;
                return;
            }

            if (strncmp(CRYPT(arg, tmp_store.pwd), tmp_store.pwd, MAX_PWD_LENGTH)) {
                SEND_TO_Q("Incorrect legacy character password.\n\r", d);
                *d->account_character_name = '\0';
                account::AccountData account_data;
                if (account::read_account_file(kAccountStorageRoot, d->account_name, &account_data, nullptr))
                    show_account_menu(d, account_data);
                STATE(d) = CON_ACCTMENU;
                return;
            }

            account::AccountData account_data;
            account::CharacterMigrationData migration;
            std::string error_message;
            if (!account::admin_link_and_migrate_character(kAccountStorageRoot, d->account_name, legacy_name, time(0), &account_data, &migration, &error_message)) {
                // Record migration failures in account_errors so stuck legacy characters are
                // visible to admins, not only reported to the player.
                account_errors::record(account_errors::Source::Migration, d->account_name,
                    legacy_name, error_message);
                SEND_TO_Q("That character could not be linked right now. Please contact an immortal.\n\r", d);
                *d->account_character_name = '\0';
                if (account::read_account_file(kAccountStorageRoot, d->account_name, &account_data, nullptr))
                    show_account_menu(d, account_data);
                STATE(d) = CON_ACCTMENU;
                return;
            }

            vmudlog(BRF, "Migrated legacy character %s into account %s via account menu link",
                migration.character_name.c_str(), account_data.account_name.c_str());

            const std::string success_message = "Successfully added "
                + format_account_character_name_for_display(legacy_name)
                + " to your account.\n\r";
            SEND_TO_Q(success_message.c_str(), d);
            *d->account_character_name = '\0';
            show_account_menu(d, account_data);
            STATE(d) = CON_ACCTMENU;
        }
        break;
    case CON_ACCTRESETOLD:
        echo_on(d->descriptor);

        for (; isspace(*arg); arg++)
            continue;

        if (!*arg) {
            SEND_TO_Q("Password reset cancelled.\n\r", d);
            *d->account_password = '\0';
            account::AccountData account_data;
            if (account::read_account_file(kAccountStorageRoot, d->account_name, &account_data, nullptr))
                show_account_menu(d, account_data);
            STATE(d) = CON_ACCTMENU;
            return;
        } else {
            account::AccountData account_data;
            std::string error_message;
            if (!account::authenticate_account(kAccountStorageRoot, d->account_name, arg, &account_data, &error_message)) {
                mudlog_account_event(d, "Bad account password");
                SEND_TO_Q("Incorrect account password.\n\r", d);
                if (account::read_account_file(kAccountStorageRoot, d->account_name, &account_data, nullptr))
                    show_account_menu(d, account_data);
                else {
                    clear_account_login_state(d);
                    show_account_email_prompt(d);
                    STATE(d) = CON_NME;
                    return;
                }

                STATE(d) = CON_ACCTMENU;
                return;
            }

            SEND_TO_Q("New account password: ", d);
            echo_off(d->descriptor);
            STATE(d) = CON_ACCTRESETNEW;
        }
        break;
    case CON_ACCTRESETNEW:
        for (; isspace(*arg); arg++)
            continue;

        if (!*arg || strlen(arg) > MAX_ACCOUNT_PASSWORD_LENGTH) {
            SEND_TO_Q("\n\rIllegal password.\n\rNew account password: ", d);
            *d->account_password = '\0';
            return;
        }

        {
            std::string error_message;
            if (!account::is_valid_password(arg, &error_message)) {
                SEND_TO_Q(("\n\r" + error_message + "\n\rNew account password: ").c_str(), d);
                *d->account_password = '\0';
                return;
            }
        }

        strncpy(d->account_password, arg, MAX_ACCOUNT_PASSWORD_LENGTH);
        d->account_password[MAX_ACCOUNT_PASSWORD_LENGTH] = '\0';
        SEND_TO_Q("Please retype the new password: ", d);
        STATE(d) = CON_ACCTRESETCNF;
        break;
    case CON_ACCTRESETCNF:
        for (; isspace(*arg); arg++)
            continue;

        if (strcmp(arg, d->account_password)) {
            SEND_TO_Q("\n\rPasswords don't match... start over.\n\rNew account password: ", d);
            *d->account_password = '\0';
            STATE(d) = CON_ACCTRESETNEW;
            return;
        }

        echo_on(d->descriptor);
        {
            account::AccountData account_data;
            std::string error_message;
            const std::string account_password = d->account_password;
            *d->account_password = '\0';
            if (!account::admin_reset_password(kAccountStorageRoot, d->account_name,
                    account_password.c_str(), d->account_name, time(0), &account_data,
                    &error_message)) {
                SEND_TO_Q((error_message + "\n\r").c_str(), d);
                if (account::read_account_file(kAccountStorageRoot, d->account_name, &account_data, nullptr)) {
                    show_account_menu(d, account_data);
                    STATE(d) = CON_ACCTMENU;
                } else {
                    clear_account_login_state(d);
                    show_account_email_prompt(d);
                    STATE(d) = CON_NME;
                }
            } else {
                mudlog_account_event(d, "Account password reset", account_data.normalized_email.c_str());
                SEND_TO_Q("Account password updated.\n\r", d);
                show_account_menu(d, account_data);
                STATE(d) = CON_ACCTMENU;
            }
        }
        break;
    case CON_ACCTNEWCHAR:
        for (; isspace(*arg); arg++)
            continue;

        if (_parse_name(arg, tmp_name)) {
            SEND_TO_Q("Invalid character name.\n\rNew character name: ", d);
            return;
        }

        {
            std::string owner_account_name;
            std::string error_message;
            if (!account::find_linked_character_owner_account(kAccountStorageRoot, tmp_name, &owner_account_name, &error_message)) {
                SEND_TO_Q((error_message + "\n\rNew character name: ").c_str(), d);
                return;
            }

            if (!owner_account_name.empty()) {
                SEND_TO_Q("That character name is already linked to an account.\n\rNew character name: ", d);
                return;
            }
        }

        if ((player_i = load_char(tmp_name, &tmp_store)) > -1 && !IS_SET(tmp_store.specials2.act, PLR_DELETED)) {
            SEND_TO_Q("That character name is already in use.\n\rNew character name: ", d);
            return;
        }

        if (const std::optional<std::string> refusal = new_character_name_refusal(tmp_name)) {
            SEND_TO_Q((*refusal + "\n\rNew character name: ").c_str(), d);
            return;
        }

        if (d->character)
            free_char(d->character);
        CREATE(d->character, struct char_data, 1);
        clear_char(d->character, MOB_VOID);
        register_pc_char(d->character);
        d->character->desc = d;
        SET_BIT(PRF_FLAGS(d->character), PRF_LATIN1);
        d->pos = -1;
        CREATE(d->character->player.name, char, strlen(tmp_name) + 1);
        CAP(tmp_name);
        strcpy(d->character->player.name, tmp_name);
        sprintf(buf, "\n\rA new character will be created if you enter 'Y'.\n\r"
                     "Is %s a suitable name for roleplay in Middle-earth (Y/N)? ",
            tmp_name);
        SEND_TO_Q(buf, d);
        STATE(d) = CON_NMECNF;
        break;
    case CON_PWDGET: /* get pwd for new player */
        for (; isspace(*arg); arg++)
            continue;

        if (!*arg || strlen(arg) > MAX_PWD_LENGTH || strlen(arg) < 3 || !str_cmp(arg, GET_NAME(d->character))) {
            SEND_TO_Q("\n\rIllegal password.\n\r", d);
            SEND_TO_Q("Password: ", d);
            return;
        }

        strncpy(d->pwd, CRYPT(arg, d->character->player.name), MAX_PWD_LENGTH);
        *(d->pwd + MAX_PWD_LENGTH) = '\0';

        SEND_TO_Q("Please retype your password: ", d);
        STATE(d) = CON_PWDCNF;
        break;
    case CON_PWDCNF: /* get confirmation of new pwd */
        for (; isspace(*arg); arg++)
            continue;

        if (strncmp(CRYPT(arg, d->pwd), d->pwd, MAX_PWD_LENGTH)) {
            SEND_TO_Q("\n\rPasswords don't match... start over.\n\r", d);
            SEND_TO_Q("Password: ", d);
            STATE(d) = CON_PWDGET;
            return;
        }

        /* turn echo back on */
        echo_on(d->descriptor);

        SEND_TO_Q("What is your sex (M/F)? ", d);
        STATE(d) = CON_QSEX;
        break;
    case CON_QSEX: /* query sex of new user */
        for (; isspace(*arg); arg++)
            continue;

        if (is_abbrev(arg, "male"))
            d->character->player.sex = SEX_MALE;
        else if (is_abbrev(arg, "female"))
            d->character->player.sex = SEX_FEMALE;
        else {
            SEND_TO_Q("\r\nThat's not a sex.\n\r"
                      "What is your sex? ",
                d);
            return;
        }

        SEND_TO_Q("\r\n"
                  "Please choose a race:\r\n"
                  "\r\n"
                  "One of RotS' major features is the ongoing war between the\r\n"
                  "good and evil races of Middle-earth.  Players on opposing\r\n"
                  "sides of the war will not be able to see each other in the\r\n"
                  "'who' listings or communicate over global or private\r\n"
                  "channels: players of opposing races are sworn enemies and\r\n"
                  "will attempt to kill each other on sight.\r\n"
                  "\r\n"
                  "If you are a new player, it is highly recommended that you\r\n"
                  "begin as a member of the free peoples of Middle-earth.\r\n"
                  "\r\n"
                  "  Free peoples           Evil Races      \n\r"
                  "  ------------           ----------------\n\r"
                  "  [H]uman                * [U]ruk-hai Orc\n\r"
                  "  [D]warf                # [C]ommon Orc  \n\r"
                  "  [W]ood Elf             # Uruk-[L]huth  \n\r"
                  "  Ho[B]bit               # [O]log-Hai    \n\r"
                  "* Beor[N]ing             # Harad[R]im    \n\r"
                  "\n\r"
                  "Races marked with a * are hard to play.\n\r"
                  "Races marked with a # are very hard to play.\n\r"
                  "\r\n"
                  "Type '? <race>' for help.\r\n"
                  "\r\n"
                  "Race: ",
            d);
        STATE(d) = CON_QRACE;
        break;
    case CON_QRACE:
        for (; isspace(*arg); arg++)
            continue;

        *arg = LOWER(*arg);

        switch (*arg) {
        case 'h':
            GET_RACE(d->character) = RACE_HUMAN;
            break;
        case 'd':
            GET_RACE(d->character) = RACE_DWARF;
            break;
        case 'w':
            GET_RACE(d->character) = RACE_WOOD;
            break;
        case 'b':
            GET_RACE(d->character) = RACE_HOBBIT;
            break;
        case 'u':
            GET_RACE(d->character) = RACE_URUK;
            break;
        case 'c':
            GET_RACE(d->character) = RACE_ORC;
            break;
        case 'l':
            GET_RACE(d->character) = RACE_MAGUS;
            break;
        case 'n':
            GET_RACE(d->character) = RACE_BEORNING;
            break;
        case 'o':
            GET_RACE(d->character) = RACE_OLOGHAI;
            break;
        case 'r':
            GET_RACE(d->character) = RACE_HARADRIM;
            break;
        case '?':
            do_help(d->character, arg + 1, 0, 0, 0);
            SEND_TO_Q("\n\rRace: ", d);
            STATE(d) = CON_QRACE;
            return;
        default:
            SEND_TO_Q("\r\nThat's not a race.\r\n"
                      "Race: ",
                d);
            return;
        }

        /* end race */
        SEND_TO_Q("\n\r"
                  "Please choose a class:\n\r"
                  "\r\n"
                  "It is possible to create your own, custom class; however,\r\n"
                  "we do not recommend this for new players, and even seasoned\r\n"
                  "players should take caution when designing their own class.\r\n"
                  "\r\n"
                  "If you wish to create a custom class, enter 'o'. Otherwise,\r\n"
                  "we invite you to choose amongst the following standard\r\n"
                  "classes:\r\n"
                  "\r\n",
            d);
        {
            const std::string class_menu = standard_class_menu();
            SEND_TO_Q(class_menu.c_str(), d);
        }
        SEND_TO_Q("\r\n"
                  "Enter '? <class>' for help on a class\r\n"
                  "\r\n"
                  "Class: ",
            d);
        STATE(d) = CON_QPROF;
        break;
    case CON_QPROF:
        for (; isspace(*arg); arg++)
            continue;

        *arg = LOWER(*arg);

        {
            const StandardClass* const chosen_class = find_standard_class(*arg);
            if (!chosen_class && *arg != 'o' && *arg != '?') {
                SEND_TO_Q("\n\rThat's not a class\n\rClass: ", d);
                return;
            }

            if (*arg == '?') {
                do_help(d->character, arg + 1, 0, 0, 0);
                SEND_TO_Q("\n\rClass: ", d);
                STATE(d) = CON_QPROF;
                return;
            }

            /* chose custom class */
            if (*arg == 'o') {
                SEND_TO_Q("\n\r"
                          "You are given 150 points to work with, and you can split\r\n"
                          "them however you choose between the four classes.  But be\r\n"
                          "warned: the more points you spend on any class, the less\r\n"
                          "each following point will benefit you.\r\n"
                          "\r\n"
                          "Enter 'l' to list your choices or '=' to finalize your\r\n"
                          "class selection\r\n\r\n"
                          "Your choice: ",
                    d);
                STATE(d) = CON_CREATE;
                return;
            }

            chosen_class->points.apply_to(*d->character);
        }
        STATE(d) = begin_creation_appearance_prompts(d);
        break;
    case CON_COLOR:
        if (is_abbrev(arg, "yes")) {
            set_colors_default(d->character);
            SEND_TO_Q("Ok, you have enabled the default colour set.\r\n", d);
        } else if (!is_abbrev(arg, "no")) {
            SEND_TO_Q("\r\nThat's not an option.\r\n"
                      "Please type yes or no: ",
                d);
            break;
        }

        sprintf(buf, "\r\n"
                     "We allow players to use the latin-1 character set to better\r\n"
                     "represent the alphabet common in Tolkien's works.  You may\r\n"
                     "want to enable latin-1 encoding here if your terminal passes\r\n"
                     "the test below--but remember that you can change your latin-1\r\n"
                     "preferences at any time during normal game play via the\r\n"
                     "'set latin-1' command.\r\n"
                     "\r\nDo you see an 'a' with "
                     "a pair of dots above it: %c (Y/N)? ",
            228);
        SEND_TO_Q(buf, d);
        STATE(d) = CON_LATIN;
        break;
    case CON_LATIN:
        if (is_abbrev(arg, "no")) {
            REMOVE_BIT(PRF_FLAGS(d->character), PRF_LATIN1);
            SEND_TO_Q("Ok, you will not use the latin-1 character set.\r\n", d);
        } else if (!is_abbrev(arg, "yes")) {
            SEND_TO_Q("\r\nThat's not an option.\r\n"
                      "Please type yes or no: ",
                d);
            break;
        } else
            SEND_TO_Q("\r\nOk, you will use the latin-1 character set.\r\n", d);

        finish_new_character_creation(d);
        break;
    case CON_QOWN:
        break;
    case CON_QOWN2:
        break;
    case CON_RMOTD: /* read CR after printing motd	*/
        show_character_menu(d);
        STATE(d) = CON_SLCT;
        break;
    case CON_SLCT: /* get selection from main menu */
        for (; isspace(*arg); arg++)
            continue;

        switch (*arg) {
        case '0':
            if (*d->account_name) {
                account::AccountData account_data;
                std::string error_message;
                if (!account::read_account_file(kAccountStorageRoot, d->account_name, &account_data, &error_message)) {
                    SEND_TO_Q("The account could not be reloaded. Returning to the account email prompt.\n\rAccount email: ", d);
                    clear_account_login_state(d);
                    STATE(d) = CON_NME;
                    return;
                }

                show_account_menu(d, account_data);
                STATE(d) = CON_ACCTMENU;
            } else {
                close_socket(d);
            }
            break;
        case '1':
            if (*d->account_name && d->character != nullptr) {
                account::AccountData account_data;
                std::string error_message;
                if (!account::read_account_file(kAccountStorageRoot, d->account_name, &account_data, &error_message)) {
                    discard_descriptor_character_selection(d);
                    SEND_TO_Q("The account could not be reloaded. Returning to the account email prompt.\n\rAccount email: ", d);
                    clear_account_login_state(d);
                    STATE(d) = CON_NME;
                    return;
                }

                std::string refusal;
                if (!claim_account_session(*d, account_data, refusal)) {
                    SEND_TO_Q(refusal.c_str(), d);
                    discard_descriptor_character_selection(d);
                    show_account_menu(d, account_data);
                    STATE(d) = CON_ACCTMENU;
                    return;
                }
            }

            enter_game(*d);
            break;
        case '3':
            SEND_TO_Q(background, d);
            SEND_TO_Q("\n\r\n\r*** PRESS RETURN:", d);
            STATE(d) = CON_RMOTD;
            break;
        case '4':
            if (*d->account_name) {
                SEND_TO_Q("Current account password: ", d);
                echo_off(d->descriptor);
                STATE(d) = CON_ACCTRESETOLD;
            } else {
                SEND_TO_Q("Enter your old password: ", d);
                echo_off(d->descriptor);
                STATE(d) = CON_PWDNQO;
            }
            break;
        case '5':
            if (GET_LEVEL(d->character) >= LEVEL_GOD) {
                SEND_TO_Q("\n\rYou are immortal. Forget it.\n\r", d);
                break;
            } else if (GET_LEVEL(d->character) > 20) {
                SEND_TO_Q("\n\rPlease ask an Arata or higher to delete you.\n\r", d);
                break;
            } else if (*d->account_name) {
                SEND_TO_Q("\n\rEnter your account password for verification: ", d);
                echo_off(d->descriptor);
                STATE(d) = CON_ACCTDELCNF1;
                break;
            }
            SEND_TO_Q("\n\rEnter your password for verification: ", d);
            echo_off(d->descriptor);
            STATE(d) = CON_DELCNF1;
            break;
        case '6':
            draw_coofs(buf, d->character);
            SEND_TO_Q(buf, d);
            SEND_TO_Q("   PRESS RETURN:\n\r", d);
            STATE(d) = CON_RMOTD;
            break;
        default:
            SEND_TO_Q("\n\rThat's not a menu choice!\n\r", d);
            show_character_menu(d);
            break;
        }
        break;
    case CON_PWDNQO:
        for (; isspace(*arg); arg++)
            continue;

        if (strncmp(CRYPT(arg, d->pwd), d->pwd, MAX_PWD_LENGTH)) {
            SEND_TO_Q("\n\rIncorrect password.\n\r", d);
            show_character_menu(d);
            STATE(d) = CON_SLCT;
            echo_on(d->descriptor);
            return;
        } else {
            SEND_TO_Q("\n\rEnter a new password: ", d);
            STATE(d) = CON_PWDNEW;
            return;
        }
        break;
    case CON_PWDNEW:
        for (; isspace(*arg); arg++)
            continue;

        if (!*arg || strlen(arg) > MAX_PWD_LENGTH || strlen(arg) < 3 || !str_cmp(arg, GET_NAME(d->character))) {
            SEND_TO_Q("\n\rIllegal password.\n\r", d);
            SEND_TO_Q("Password: ", d);
            return;
        }

        strncpy(d->pwd, CRYPT(arg, d->character->player.name), MAX_PWD_LENGTH);
        *(d->pwd + MAX_PWD_LENGTH) = '\0';
        SEND_TO_Q("\n\rPlease retype password: ", d);
        STATE(d) = CON_PWDNCNF;
        break;
    case CON_PWDNCNF:
        for (; isspace(*arg); arg++)
            continue;

        if (strncmp(CRYPT(arg, d->pwd), d->pwd, MAX_PWD_LENGTH)) {
            SEND_TO_Q("\n\rPasswords don't match; start over.\n\r", d);
            SEND_TO_Q("Password: ", d);
            STATE(d) = CON_PWDNEW;
            return;
        }

        SEND_TO_Q("\n\rDone.\r\n"
                  "You must enter the game to make the change final.\n\r",
            d);
        show_character_menu(d);
        echo_on(d->descriptor);
        STATE(d) = CON_SLCT;
        break;
    case CON_DELCNF1:
        echo_on(d->descriptor);
        for (; isspace(*arg); arg++)
            continue;

        if (strncmp(CRYPT(arg, d->pwd), d->pwd, MAX_PWD_LENGTH)) {
            SEND_TO_Q("\n\rIncorrect password.\n\r", d);
            show_character_menu(d);
            STATE(d) = CON_SLCT;
        } else {
            SEND_TO_Q("\n\rYOU ARE ABOUT TO DELETE THIS CHARACTER PERMANENTLY.\n\r"
                      "ARE YOU ABSOLUTELY SURE?\n\r\n\r"
                      "Please type \"yes\" to confirm: ",
                d);
            STATE(d) = CON_DELCNF2;
        }
        break;
    case CON_ACCTDELCNF1:
        echo_on(d->descriptor);
        for (; isspace(*arg); arg++)
            continue;

        if (!*arg) {
            SEND_TO_Q("\n\rIncorrect account password.\n\r", d);
            show_character_menu(d);
            STATE(d) = CON_SLCT;
            return;
        }

        {
            account::AccountData account_data;
            std::string error_message;
            if (!account::authenticate_account(kAccountStorageRoot, d->account_name, arg, &account_data, &error_message)) {
                SEND_TO_Q("\n\rIncorrect account password.\n\r", d);
                show_character_menu(d);
                STATE(d) = CON_SLCT;
                return;
            }
        }

        SEND_TO_Q("\n\rYOU ARE ABOUT TO DELETE THIS CHARACTER PERMANENTLY.\n\r"
                  "ARE YOU ABSOLUTELY SURE?\n\r\n\r"
                  "Please type \"yes\" to confirm: ",
            d);
        STATE(d) = CON_DELCNF2;
        break;
    case CON_DELCNF2:
        if (!strcmp(arg, "yes") || !strcmp(arg, "YES")) {
            if (!may_delete_selected_character(*d)) {
                return;
            }

            if (PLR_FLAGGED(d->character, PLR_FROZEN)) {
                SEND_TO_Q("You try to kill yourself, but the ice stops you.\n\r", d);
                SEND_TO_Q("Character not deleted.\n\r\n\r", d);
                STATE(d) = CON_CLOSE;
                return;
            }

            SET_BIT(PLR_FLAGS(d->character), PLR_DELETED);

            account::AccountData account_data;
            if (*d->account_name) {
                std::string error_message;
                if (!account::admin_delete_linked_character(kAccountStorageRoot, d->account_name, GET_NAME(d->character), time(0), &account_data, &error_message)) {
                    REMOVE_BIT(PLR_FLAGS(d->character), PLR_DELETED);
                    SEND_TO_Q("Character not deleted.\n\r", d);
                    SEND_TO_Q((error_message + "\n\r").c_str(), d);
                    show_character_menu(d);
                    STATE(d) = CON_SLCT;
                    return;
                }

                // By position in the index, because another character can have the same player ID.
                pkill_unref_character_by_index(d->pos);
                if (d->pos >= 0 && d->pos <= top_of_p_table) {
                    player_table[d->pos].flags |= PLR_DELETED;
                    player_table[d->pos].ch_file[0] = '\0';
                }
            } else {
                pkill_unref_character_by_index(d->pos);
                save_char(d->character, NOWHERE, 0);
                Crash_delete_file(GET_NAME(d->character));
                delete_exploits_file(GET_NAME(d->character));
                delete_character_file(d->character);
            }
            char deleted_character_name[MAX_NAME_LENGTH + 1];
            std::snprintf(deleted_character_name, sizeof(deleted_character_name), "%s", GET_NAME(d->character));
            const int deleted_character_level = GET_LEVEL(d->character);

            sprintf(buf, "Character '%s' deleted!\n\r",
                deleted_character_name);
            SEND_TO_Q(buf, d);
            vmudlog(NRM, "%s (lev %d) has self-deleted.",
                deleted_character_name, deleted_character_level);
            if (*d->account_name) {
                d->character->desc = nullptr;
                free_char(d->character);
                d->character = nullptr;
                d->pos = -1;
                show_account_menu(d, account_data);
                STATE(d) = CON_ACCTMENU;
                return;
            }

            STATE(d) = CON_CLOSE;
            return;
        } else {
            SEND_TO_Q("Character not deleted.\n\r\n\r", d);
            show_character_menu(d);
            STATE(d) = CON_SLCT;
        }
        break;
    case CON_CREATE:
    case CON_CREATE2:
        STATE(d) = new_player_select(d, arg);
        break;
    case CON_CLOSE:
        close_socket(d);
        break;
    default:
        log("SYSERR: Nanny: illegal state of con'ness");
        abort();
        break;
    }
}

int new_player_select(struct descriptor_data* d, char* arg)
/*
 * returns the state to continue from: CON_CREATE or CON_CREATE2 while choosing a class, else
 * the state begin_creation_appearance_prompts gives
 */
{
    int tmp2, classpoints;

    if (STATE(d) == CON_CREATE) {
        tmp2 = 0;
        if ((*arg == 'l') && (*(arg + 1) == '\0')) {
            SEND_TO_Q("\r\n"
                      "To become more proficient in a class, enter the number of\r\n"
                      "points you wish to allocate to a class at the choice\r\n"
                      "prompt.  At the following prompt, enter a class letter.\r\n"
                      "Use a negative number of points to become less proficient\r\n"
                      "in a class.\r\n"
                      "\r\n"
                      "Type '*' to see your current selection; enter '=' when\n\r"
                      "you have finished building your class.  If you wish, you\r\n"
                      "can allocate the point selections of any standard class\r\n"
                      "by entering a class letter from the standard class\r\n"
                      "selection dialogue.\r\n"
                      "\r\n"
                      "Your choice: ",
                d);
            return CON_CREATE;
        }

        // Bug: when arg is empty (""), *(arg + 1) reads 1 byte past the NUL terminator.
        if (*(arg + 1) == '\0') {
            const StandardClass* const standard_class = find_standard_class(*arg);
            if (standard_class != nullptr) {
                standard_class->points.apply_to(*d->character);
                draw_coofs(buf, d->character);
                SEND_TO_Q("Ok, your abilities are now as follows:\n\r", d);
                SEND_TO_Q(buf, d);
                sprintf(buf, "Points remaining: %d\n\r",
                    CREATION_POINT_BUDGET - points_used(*d->character));
                SEND_TO_Q(buf, d);
                SEND_TO_Q("Your choice: ", d);
                return CON_CREATE;
            }
        }

        if (isdigit(*arg) || (*arg == '-' && isdigit(*(arg + 1)))) {
            d->character->classpoints = atoi(arg);
            SEND_TO_Q("Which class do you wish to add this number to (m/t/r/w)? ",
                d);
            return CON_CREATE2;
        }

        if (*arg == '=') {
            std::string finish_error;
            if (ProfessionPoints::from_character(*d->character, finish_error)) {
                return begin_creation_appearance_prompts(d);
            } else {
                SEND_TO_Q("You've allocated more than 150 creation points.\r\n"
                          "Please revise your decisions.\r\n"
                          "Your choice: ",
                    d);
                return CON_CREATE;
            }
        }

        if (*arg == '*') {
            SEND_TO_Q("Your current abilities are:\n\r", d);
            draw_coofs(buf, d->character);
            SEND_TO_Q(buf, d);
            sprintf(buf, "Points remaining: %d\n\r", CREATION_POINT_BUDGET - points_used(*d->character));
            SEND_TO_Q(buf, d);
            SEND_TO_Q("\n\rYour Choice: ", d);
            return CON_CREATE;
        }
        SEND_TO_Q("Unrecognized command\n\rYour choice: ", d);
    } else if (STATE(d) == CON_CREATE2) {
        *arg = LOWER(*arg);
        classpoints = d->character->classpoints;

        switch (*arg) {
        case 'm':
            GET_PROF_POINTS(PROF_MAGE, d->character) = MAX(0, MIN(classpoints + GET_PROF_POINTS(PROF_MAGE, d->character), CREATION_POINT_STEP_CAP));
            break;

        case 't':
            GET_PROF_POINTS(PROF_CLERIC, d->character) = MAX(0, MIN(classpoints + GET_PROF_POINTS(PROF_CLERIC, d->character), CREATION_POINT_STEP_CAP));
            break;

        case 'r':
            GET_PROF_POINTS(PROF_RANGER, d->character) = MAX(0, MIN(classpoints + GET_PROF_POINTS(PROF_RANGER, d->character), CREATION_POINT_STEP_CAP));
            break;

        case 'w':
            GET_PROF_POINTS(PROF_WARRIOR, d->character) = MAX(0, MIN(classpoints + GET_PROF_POINTS(PROF_WARRIOR, d->character), CREATION_POINT_STEP_CAP));
            break;

        default:
            sprintf(buf, "Invalid ability: %c\n\r", *arg);
            SEND_TO_Q(buf, d);
            break;
        }
        draw_coofs(buf, d->character);
        SEND_TO_Q(buf, d);
        sprintf(buf, "Points remaining: %d\n\r", CREATION_POINT_BUDGET - points_used(*d->character));
        SEND_TO_Q(buf, d);
        SEND_TO_Q("Ok.\n\rYour choice: ", d);
    } else {
        log("Illegal call to new_player_select.");
        return CON_SLCT;
    }
    return CON_CREATE;
}

// Finalizes and persists a newly created character: initializes stats, links account
// storage (rolling back on failure), applies account PPC before saving, and sends MOTD.
// Returns whether the character was created. If not, the player has been told why and STATE(d) is
// set; d->character is null unless that state is CON_CLOSE.
bool introduce_char(struct descriptor_data* d)
{
    FILE* fp;
    char_file_u stored_character {};
    const bool account_backed_character = *d->account_name != '\0';
    if (account_backed_character) {
        account::AccountData account_data;
        std::string error_message;
        if (!account::read_account_file(kAccountStorageRoot, d->account_name, &account_data, &error_message)) {
            discard_descriptor_character_selection(d);
            SEND_TO_Q("The account could not be reloaded. Returning to the account email prompt.\n\rAccount email: ", d);
            clear_account_login_state(d);
            STATE(d) = CON_NME;
            return false;
        }

        const char* new_character_name = d->character != nullptr ? GET_NAME(d->character) : nullptr;
        if (new_character_name != nullptr && *new_character_name) {
            std::string owner_account_name;
            if (!account::find_linked_character_owner_account(kAccountStorageRoot, new_character_name, &owner_account_name, &error_message)) {
                SEND_TO_Q((error_message + "\n\r").c_str(), d);
                SEND_TO_Q("New character creation cancelled.\n\r", d);
                discard_descriptor_character_selection(d);
                show_account_menu(d, account_data);
                STATE(d) = CON_ACCTMENU;
                return false;
            }

            if (!owner_account_name.empty()) {
                SEND_TO_Q("That character name is already linked to an account.\n\r", d);
                SEND_TO_Q("New character creation cancelled.\n\r", d);
                discard_descriptor_character_selection(d);
                show_account_menu(d, account_data);
                STATE(d) = CON_ACCTMENU;
                return false;
            }

            char existing_name[MAX_INPUT_LENGTH];
            strncpy(existing_name, new_character_name, sizeof(existing_name) - 1);
            existing_name[sizeof(existing_name) - 1] = '\0';
            char_file_u existing_character {};
            if (load_char(existing_name, &existing_character) > -1 && !IS_SET(existing_character.specials2.act, PLR_DELETED)) {
                SEND_TO_Q("That character already exists.\n\r", d);
                SEND_TO_Q("New character creation cancelled.\n\r", d);
                discard_descriptor_character_selection(d);
                show_account_menu(d, account_data);
                STATE(d) = CON_ACCTMENU;
                return false;
            }
        }

        const std::vector<ActiveAccountCharacterSession> active_sessions = active_account_character_sessions(d, account_data);
        if (new_character_name != nullptr
            && first_restricting_active_account_session_for_account(account_data, active_sessions) != nullptr) {
            SEND_TO_Q(active_account_session_restriction_message(account_data, active_sessions).c_str(), d);
            SEND_TO_Q("New character creation cancelled.\n\r", d);
            discard_descriptor_character_selection(d);
            show_account_menu(d, account_data);
            STATE(d) = CON_ACCTMENU;
            return false;
        }
    }

    init_char(d->character);

    if (d->pos < 0)
        d->pos = create_entry(GET_NAME(d->character));
    sprintf(buf, "Char created: %s, idnum = %ld", GET_NAME(d->character),
        GET_IDNUM(d->character));
    log(buf);
    record_player_id(GET_IDNUM(d->character));

    SET_SHOOTING(d->character, SHOOTING_NORMAL);
    utils::set_specialization(*d->character, game_types::PS_None);
    utils::set_casting(*d->character, CASTING_NORMAL);
    finalize_new_character_start_state(d->character);

    if (!account_backed_character) {
        if ((fp = Crash_get_file_by_name(GET_NAME(d->character), "wb")))
            fclose(fp);
    }

    if (account_backed_character) {
        account::AccountData account_data;
        std::string error_message;
        // A legacy plrobjs/<name>.obj or .exploits file can outlive its character, and the first
        // login reads the legacy object file before the account-native one (Crash_load). Selection
        // clears these for an existing character; a new one enters the game straight from here, so
        // clear them now. Nothing can still own them: the checks above refused a name that is linked
        // to an account or belongs to a character that still exists.
        if (!account::clear_account_character_runtime_support_files(kAccountStorageRoot, GET_NAME(d->character), &error_message)) {
            SET_BIT(PLR_FLAGS(d->character), PLR_DELETED);
            if (d->pos >= 0 && d->pos <= top_of_p_table) {
                player_table[d->pos].flags |= PLR_DELETED;
                player_table[d->pos].ch_file[0] = '\0';
            }
            SEND_TO_Q("Old files for that name could not be cleared, so the new character was rolled back. Please reconnect and try again.\n\r", d);
            vmudlog(NRM, "Rolled back new character %s for account %s: could not clear leftover legacy files: %s",
                GET_NAME(d->character), d->account_name, error_message.c_str());
            STATE(d) = CON_CLOSE;
            return false;
        }

        char_to_store(d->character, &stored_character);
        const int initial_load_room = d->character->specials2.load_room;
        stored_character.specials2.load_room = initial_load_room;
        const std::string account_character_path = account::account_character_player_path(kAccountStorageRoot, d->account_name, GET_NAME(d->character));

        if (!update_player_index_entry_from_store(&stored_character, account_character_path.c_str(), &error_message)) {
            SET_BIT(PLR_FLAGS(d->character), PLR_DELETED);
            if (d->pos >= 0 && d->pos <= top_of_p_table) {
                player_table[d->pos].flags |= PLR_DELETED;
                player_table[d->pos].ch_file[0] = '\0';
            }
            SEND_TO_Q("Account linking failed, so the new character was rolled back. Please reconnect and try again.\n\r", d);
            vmudlog(NRM, "Rolled back new character %s after account link failure for account %s: %s",
                GET_NAME(d->character), d->account_name, error_message.c_str());
            STATE(d) = CON_CLOSE;
            return false;
        }
        d->pos = stored_character.player_index;

        if (!account::write_account_character_file(kAccountStorageRoot, d->account_name, stored_character, &error_message)
            || !account::write_default_account_object_file(kAccountStorageRoot, d->account_name, GET_NAME(d->character), &error_message)
            || !account::write_default_account_exploit_file(kAccountStorageRoot, d->account_name, GET_NAME(d->character), &error_message)
            || !account::admin_link_character(kAccountStorageRoot, d->account_name, GET_NAME(d->character), time(0), &account_data, &error_message)) {
            account::remove_account_character_file(kAccountStorageRoot, d->account_name, GET_NAME(d->character), nullptr);
            account::remove_account_object_file(kAccountStorageRoot, d->account_name, GET_NAME(d->character), nullptr);
            account::remove_account_exploit_file(kAccountStorageRoot, d->account_name, GET_NAME(d->character), nullptr);
            SET_BIT(PLR_FLAGS(d->character), PLR_DELETED);
            if (d->pos >= 0 && d->pos <= top_of_p_table) {
                player_table[d->pos].flags |= PLR_DELETED;
                player_table[d->pos].ch_file[0] = '\0';
            }
            SEND_TO_Q("Account linking failed, so the new character was rolled back. Please reconnect and try again.\n\r", d);
            vmudlog(NRM, "Rolled back new character %s after account link failure for account %s: %s",
                GET_NAME(d->character), d->account_name, error_message.c_str());
            STATE(d) = CON_CLOSE;
            return false;
        }
        if (GET_LEVEL(d->character) == 1)
            add_exploit_record(EXPLOIT_BIRTH, d->character, 0, NULL);
        // Same apply-before-save rule as the enter-game path. On a brand-new account this is
        // what seeds the account from the colour/latin-1 answers just given; on an account that
        // already has a scheme it re-applies it, so the save below cannot write anything else.
        ppc_apply_account_to_character(d->account_name, d->character);
        save_char(d->character, initial_load_room, 0);
    } else
        save_char(d->character, NOWHERE, 0);

    SEND_TO_Q(motd, d);
    return true;
}
