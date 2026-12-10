/* ************************************************************************
 *   File: boards.c                                      Part of CircleMUD *
 *  Usage: handling of multiple bulletin boards                            *
 *                                                                         *
 *  All rights reserved.  See license.doc for complete information.        *
 *                                                                         *
 *  Copyright (C) 1993 by the Trustees of the Johns Hopkins University     *
 *  CircleMUD is based on DikuMUD, Copyright (C) 1990, 1991.               *
 ************************************************************************ */

// Multi-board bulletin system (originally by Jeremy "Ras" Elson, extended with board_info_type
// and mail_info_type).
// History: history/boards.md#features-and-installation-instructions
//
// To add a board:
// - Create the board object in the world object files and assign it gen_board in spec_ass.cpp.
// - Increment NUM_OF_BOARDS in boards.h.
// - Construct the new board_info_type entry in init_boards() below.
// - lnum must stay below MAX_MAXBOARD (structs.h), which sizes ch->specials.board_point[] and the
//   crash-save record; it is already exceeded by boards 22-23 (and mail_board at lnum 25).

#include "platdef.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "boards.h"
#include "comm.h"
#include "db.h"
#include "handler.h"
#include "interpre.h"
#include "structs.h"
#include "utils.h"

extern struct room_data world;
extern struct obj_data* obj_proto;
extern struct descriptor_data* descriptor_list;
extern struct player_index_element* player_table;
int find_name(const char* name);
int has_mail(const char* recipient);
int _parse_name(const char* arg, char* name);

// Registered boards and shared message body pool; keep NUM_OF_BOARDS in boards.h in sync.

byte board_info_type::num_of_boards = 0;
struct board_info_type* board_info[NUM_OF_BOARDS];
struct mail_info_type* mail_board;
int news_board_number = 1104;
struct board_info_type* news_board;

char* msg_storage[INDEX_SIZE];
int msg_storage_taken[INDEX_SIZE];

// Reserves and returns the first free index in msg_storage[], or -1 if the pool is full.
int find_slot(void)
{
    int i;

    for (i = 0; i < INDEX_SIZE; i++)
        if (!msg_storage_taken[i]) {
            msg_storage_taken[i] = 1;
            return i;
        }

    return -1;
}

// Returns the board_info_type for the first board object in ch's room, or nullptr if none.
board_info_type* find_board(const struct char_data* ch)
{
    struct obj_data* obj;
    int i;
    for (obj = world[ch->in_room].contents; obj; obj = obj->next_content)
        for (i = 0; i < NUM_OF_BOARDS; i++) {
            //       printf("boards are, real:%d, virt:%d\n",G_RNUM(board_info[i]),
            //	      G_VNUM(board_info[i]));
            if (G_RNUM(board_info[i]) == obj->item_number)
                return board_info[i];
        }

    return 0;
}

// Clears the shared message pool, constructs all boards and mail_board, and resolves news_board.
// Bug: indexes board_info[news_board_number] even if news_board_number remains -1.
void init_boards(void)
{
    int i, fatal_error = 0, tmp_news;

    for (i = 0; i < INDEX_SIZE; i++) {
        msg_storage[i] = 0;
        msg_storage_taken[i] = 0;
    }
    board_info[0] = new board_info_type(1112, 0, 0, LEVEL_GOD + 1, MAX_BOARD_MESSAGES, "boa12",
        "Mobile board");
    board_info[1] = new board_info_type(1111, 0, 0, LEVEL_GOD + 1, MAX_BOARD_MESSAGES, "boa11",
        "Object board");
    board_info[2] = new board_info_type(1110, 0, 0, LEVEL_GRGOD + 1, MAX_BOARD_MESSAGES, "objects",
        "Zone assignment Board");
    board_info[3] = new board_info_type(1109, 0, 0, LEVEL_GRGOD, MAX_BOARD_MESSAGES, "zones",
        "Whitie mortal Board");
    board_info[4] = new board_info_type(1108, 0, 0, LEVEL_GOD + 1, MAX_BOARD_MESSAGES, "mob",
        "Zone planning Board");
    board_info[5] = new board_info_type(1107, 0, 0, LEVEL_GOD + 1, MAX_BOARD_MESSAGES, "shaping",
        "Creepy Bug Board");
    board_info[6] = new board_info_type(1106, 0, 0, LEVEL_GOD + 1, MAX_BIG_BOARD_MESSAGES, "immort",
        "Immortal Board");
    board_info[7] = new board_info_type(1105, 0, 0, LEVEL_GRGOD, MAX_BOARD_MESSAGES, "dim",
        "Dim's Board");
    board_info[8] = new board_info_type(1104, 0, LEVEL_GOD + 1, LEVEL_GRGOD + 1, MAX_BIG_BOARD_MESSAGES, "general",
        "News Board");
    board_info[9] = new board_info_type(1119, 0, 0, LEVEL_GOD + 1, MAX_BOARD_MESSAGES, "boa13",
        "Uruk Board");
    board_info[10] = new board_info_type(1118, LEVEL_GRGOD, LEVEL_GRGOD, LEVEL_GRGOD + 1, MAX_BOARD_MESSAGES, "boa14",
        "Flame Board");
    board_info[11] = new board_info_type(1117, 0, 0, LEVEL_GOD + 1, MAX_BOARD_MESSAGES, "boa15",
        "New World board");
    board_info[12] = new board_info_type(1116, 0, 0, LEVEL_GOD + 1, MAX_BOARD_MESSAGES, "boa16",
        "East board");
    board_info[13] = new board_info_type(1114, 0, 0, LEVEL_GOD + 1, MAX_BOARD_MESSAGES, "boa17",
        "Bright ideas Board");
    board_info[14] = new board_info_type(1113, 0, 0, LEVEL_GRGOD, MAX_BOARD_MESSAGES, "boa18",
        "Prami Help Board");
    board_info[15] = new board_info_type(1127, 0, 0, LEVEL_GOD + 1, MAX_BOARD_MESSAGES, "lightic",
        "Light Races IC Board");
    board_info[16] = new board_info_type(1128, 0, 0, LEVEL_GOD + 1, MAX_BOARD_MESSAGES, "darkic",
        "Evil Races IC Board");
    board_info[17] = new board_info_type(1129, 0, 0, LEVEL_GRGOD, MAX_BOARD_MESSAGES, "seether",
        "Seether's Board");
    board_info[18] = new board_info_type(1130, 0, 0, LEVEL_GOD + 1, MAX_BOARD_MESSAGES, "orcboard",
        "Orcish bulletin board");
    board_info[19] = new board_info_type(1131, LEVEL_AREAGOD, LEVEL_AREAGOD, LEVEL_GRGOD + 1, MAX_BOARD_MESSAGES, "cheaters",
        "Cheater board");
    board_info[20] = new board_info_type(1132, 0, 0, LEVEL_GOD + 1, MAX_BOARD_MESSAGES, "magiboard",
        "Magus bulletin board");
    board_info[21] = new board_info_type(1133, 0, 0, LEVEL_GOD + 1, MAX_BOARD_MESSAGES, "magiic",
        "Magus IC bulletin board");
    board_info[22] = new board_info_type(1134, LEVEL_GOD, LEVEL_GOD, LEVEL_GRGOD, MAX_BOARD_MESSAGES, "coders",
        "Loman/Fingolfin Code Board");
    board_info[23] = new board_info_type(1135, LEVEL_GOD, LEVEL_GOD, LEVEL_GRGOD, MAX_BOARD_MESSAGES, "Alkar",
        "Alkar's board");
    mail_board = new mail_info_type(0, 0, 0, 0, MAX_MAIL_MESSAGES, "mail", "Mail Board");
    //   board_info[8] = mail_board;
    //   printf("passed mail_board creation\n");
    tmp_news = news_board_number;
    news_board_number = -1;
    for (i = 0; i < NUM_OF_BOARDS; i++) {
        if (G_VNUM(board_info[i]) == tmp_news)
            news_board_number = i;
    }
    news_board = board_info[news_board_number];
    for (i = 0; i < NUM_OF_BOARDS; i++)
        board_info[i]->is_changed = 0;
    mail_board->is_changed = 0;
    if (fatal_error)
        exit(0);
    // printf("end of ini_boards\n");
}

// Special procedure dispatching look, examine, read, next, write, remove, news, and mail
// commands to the target board or mail_board.
SPECIAL(gen_board)
{
    board_info_type* board;
    //  static int	loaded = 0;
    int tmp;
    char argb[MAX_INPUT_LENGTH];
    char* arg1;

    if (!ch->desc)
        return 0;

    if (!wtl || (callflag != SPECIAL_COMMAND))
        return 0;

    if ((wtl->cmd != CMD_WRITE) && (wtl->cmd != CMD_LOOK) && (wtl->cmd != CMD_READ) && (wtl->cmd != CMD_EXAMINE) && (wtl->cmd != CMD_REMOVE) && (wtl->cmd != CMD_NEXT) && (wtl->cmd != CMD_SEND) && (wtl->subcmd != SCMD_NEWS) && (wtl->subcmd != SCMD_MAIL))
        return 0;

    cmd = wtl->cmd;
    if (wtl->targ1.type == TARGET_TEXT)
        arg1 = wtl->targ1.ptr.text->text;
    else
        arg1 = arg;

    //  if (!loaded) {
    //    init_boards();
    //    loaded = 1;
    //  }
    while (*arg && (*arg <= ' '))
        arg++;

    for (tmp = 0; tmp < 29 && arg[tmp] > ' '; tmp++)
        argb[tmp] = arg[tmp];
    argb[tmp] = 0;
    arg1 = arg + tmp;

    if (wtl->subcmd == SCMD_MAIL) {
        board = mail_board;
        if (!*arg) {
            cmd = CMD_LOOK;
            if (strlen(arg) > 20)
                arg[20] = 0;
            sprintf(argb, "board %s\n", arg);
            arg1 = argb;
        } else if (isdigit(*arg)) {
            cmd = CMD_READ;
            arg1 = arg;
        } else if (!strncmp("all", argb, strlen(argb))) {
            cmd = CMD_LOOK;
            if (strlen(arg) > 20)
                arg[20] = 0;
            sprintf(argb, "board %s\n", arg);
            arg1 = argb;
        } else if (!strncmp("read", argb, strlen(argb))) {
            cmd = CMD_READ;
        } else if (!strncmp("write", argb, strlen(argb))) {
            cmd = CMD_WRITE;
        } else if (!strncmp("remove", argb, strlen(argb))) {
            cmd = CMD_REMOVE;
        }
    } else if ((wtl->subcmd == SCMD_NEWS) && (news_board_number >= 0)) {
        arg1 = arg;
        board = board_info[news_board_number];
        //    printf("news call, argb=%s.\n",argb);
        if (*argb && !strcmp(argb, "all")) {
            cmd = CMD_EXAMINE;
            sprintf(argb, "board");
            arg1 = argb;
        } else if (*argb)
            cmd = CMD_READ;
        else {
            cmd = CMD_LOOK;
            //      printf("news: argument is:%s.\n",arg);
            if (strlen(argb) > 20)
                argb[20] = 0;
            sprintf(argb, "board %s\n", arg);
            arg1 = argb;
        }
    } else if (cmd == CMD_SEND) {
        board = mail_board;
        cmd = CMD_WRITE;
        arg1 = arg;
    } else {
        arg1 = arg;
        //    cmd = CMD_LOOK;
        if ((board = find_board(ch)) == 0) {
            log("SYSERR:  degenerate board!  (what the hell..)");
            return 0;
        }
    }
    // printf("arg:%s, news_number:%d\n",arg, news_board_number);
    switch (cmd) {
    case CMD_WRITE:
        board->is_changed = 1;
        board->write_message(ch, arg1);
        return 1;
        break;
    case CMD_LOOK:
        if (board->is_changed) {
            board->flush_board();
            board->save_board();
            //      board->is_changed = 0;
        }
        return (board->show_board(ch, arg1, 0));
        break;
    case CMD_EXAMINE:
        if (board->is_changed)
            board->save_board();
        //    board->is_changed = 0;
        return (board->show_board(ch, arg1, 1));
        break;
    case CMD_NEXT:
        return (board->display_msg(ch, arg1, 1));
        break;
    case CMD_READ:
        return (board->display_msg(ch, arg1, 0));
        break;
    case CMD_REMOVE:
        tmp = board->remove_msg(ch, arg1);
        board->save_board();
        //    board->is_changed = 0;
        return tmp;
        break;
    default:
        send_to_char("Unrecognized option.\n\r", ch);
        return 0;
        break;
    }
}

// Allocates a message slot, formats the heading (lowercasing mortal "IMM" prefixes), and enters
// interactive string editing for the post body.
// Bug: the slot reserved by find_slot() is not released when the headline is empty or the
// heading allocation fails, so each such call leaks one msg_storage slot until reboot.
void board_info_type::write_message(struct char_data* ch, char* arg, int num)
{
    char* tmstr;
    int len;
    long ct;
    char buf[MAX_INPUT_LENGTH], buf2[MAX_INPUT_LENGTH];

    if (GET_LEVEL(ch) < WRITE_LVL) {
        send_to_char("You are not holy enough to write on this board.\n\r", ch);
        return;
    }
    if (num_of_msgs >= max_of_msgs) {
        send_to_char("The board is full.\n\r", ch);
        return;
    }

    if ((NEW_MSG_INDEX.slot_num = find_slot()) == -1) {
        send_to_char("The board is malfunctioning - sorry.\n\r", ch);
        log("SYSERR: Board: failed to find empty slot on write.");
        return;
    }

    /* skip blanks */
    for (; isspace(*arg); arg++)
        ;

    if (!*arg) {
        send_to_char("We must have a headline!\n\r", ch);
        return;
    }

    if ((strlen(arg) >= 3) && (!strncmp(arg, "IMM", 3)) && (GET_LEVEL(ch) < LEVEL_IMMORT)) {
        arg[1] = 'm';
        arg[2] = 'm';
    }
    ct = time(0);
    tmstr = (char*)asctime(localtime(&ct));
    *(tmstr + strlen(tmstr) - 1) = '\0';

    sprintf(buf2, "(%s)", GET_NAME(ch));
    sprintf(buf, "%6.10s %-12s :: %s", tmstr, buf2, arg);
    len = strlen(buf) + 1;
    CREATE((NEW_MSG_INDEX.heading), char, len);
    if (!(NEW_MSG_INDEX.heading)) {
        send_to_char("The board is malfunctioning - sorry.\n\r", ch);
        return;
    }
    strcpy(NEW_MSG_INDEX.heading, buf);
    NEW_MSG_INDEX.heading[len - 1] = '\0';
    NEW_MSG_INDEX.level = GET_LEVEL(ch);

    act("$n starts to write a message.", TRUE, ch, 0, 0, TO_ROOM);
    msg_storage[NEW_MSG_INDEX.slot_num] = 0;
    string_add_init(ch->desc, &(msg_storage[NEW_MSG_INDEX.slot_num]));

    if (num > 0)
        NEW_MSG_INDEX.msg_num = num;
    else {
        if (last_message) {
            last_message++;
            NEW_MSG_INDEX.msg_num = last_message;
        } else
            NEW_MSG_INDEX.msg_num = last_message = 1;
    }
    NEW_MSG_INDEX.post_time = time(0);
    num_of_msgs++;
}

// Filters posts for ch by read cursor (unless tmp_allflag is set) and mortal "IMM" visibility.
int board_info_type::approve_msg(char_data* ch, board_msginfo* msg, int cur_num, int* num)
{
    int len;
    *num = msg->msg_num;
    len = strlen(msg->heading);
    if (tmp_allflag || (!tmp_allflag && (*num > cur_num))) {
        if ((len < 30) || (strncmp(msg->heading + 27, "IMM", 3)) || (GET_LEVEL(ch) >= LEVEL_IMMORT))
            return 1;
        else
            return 0;
    } else
        return 0;
}
// Counts posts approved for ch past cur_num.
int board_info_type::count_msg(char_data* ch, int cur_num)
{
    int tmp, tmp2, count;

    tmp2 = 0;
    for (tmp = 0, count = 0; tmp < num_of_msgs; tmp++) {
        if (approve_msg(ch, msg_index + tmp, cur_num, &tmp2))
            count++;
    }

    return count;
}

// Pages the board listing to ch and updates is_changed if any descriptor is still editing a post.
int board_info_type::show_board(struct char_data* ch,
    char* arg, int allflag)
{
    int i, cur, show_num, count, chng_mark;
    char tmp[MAX_STRING_LENGTH], buf[MAX_STRING_LENGTH];
    char* arg1;
    descriptor_data* d;

    // printf("going to show board\n");
    if (!ch->desc)
        return 0;
    arg1 = one_argument(arg, tmp);
    while (*arg1 && (*arg1 <= ' '))
        arg1++;

    if (!*tmp || !isname(tmp, "board bulletin"))
        return 0;
    if (*arg1 && !strcmp("all", arg1))
        allflag = 1;
    if (GET_LEVEL(ch) < READ_LVL) {
        send_to_char("You try but fail to understand the holy words.\n\r", ch);
        return 1;
    }
    tmp_allflag = allflag;
    if (allflag)
        cur = -1;
    else
        cur = MSG_CURMSG(ch);
    show_num = 0;
    count = count_msg(ch, cur);
    //   act("$n studies the board.", TRUE, ch, 0, 0, TO_ROOM);
    if ((RNUM > 0) && (obj_proto[RNUM].action_description))
        strcpy(buf, obj_proto[RNUM].action_description);
    else
        strcpy(buf, "");
    if (!num_of_msgs)
        strcat(buf, "The board is empty.\n\r");
    else if (!count)
        strcat(buf, "There is no unread messages.\n\r");
    else {
        sprintf(buf + strlen(buf), "There are %d %smessages.\n\r",
            count, (allflag) ? ("") : ("unread "));
        chng_mark = 0;
        for (i = 0; i < num_of_msgs; i++) {
            for (d = descriptor_list; d; d = d->next)
                chng_mark |= (!d->connected && d->str == &(msg_storage[MSG_SLOTNUM(i)]));

            if (approve_msg(ch, msg_index + i, cur, &show_num))
                if (MSG_HEADING(i))
                    sprintf(buf + strlen(buf), "%4d : %s\n\r", show_num, MSG_HEADING(i));
                else {
                    log("SYSERR: The board is fubar'd.");
                    send_to_char("Sorry, the board isn't working.\n\r", ch);
                    return 1;
                }
        }
        is_changed = chng_mark;
    }
    page_string(ch->desc, buf, 1);
    return 1;
}

// Finds post msg in msg_index (exact when softflag == 0, >= otherwise); returns 1-based index
// or -1.
int board_info_type::select_msg(int msg, int softflag)
{
    int tmp;
    if (msg <= 0)
        msg = msg_msgnum(0);
    for (tmp = 0; tmp < num_of_msgs; tmp++) {
        if (!softflag) {
            if (msg_msgnum(tmp) == msg)
                break;
        } else if (msg_msgnum(tmp) >= msg)
            break;
    }
    if (tmp != num_of_msgs)
        msg = tmp + 1;
    else
        return (-1);
    return msg;
}
// Pages a single post to ch by display number, "next", or "last".
int board_info_type::display_msg(struct char_data* ch,
    char* arg, int nextflag)
{
    char number[MAX_STRING_LENGTH], buffer[MAX_STRING_LENGTH];
    int msg, ind, tmp, show_num, looseflag;

    while (*arg && (*arg <= ' '))
        arg++;
    for (tmp = 0; *(arg + tmp) > ' '; tmp++)
        ;

    if (*arg && !strncmp("next", arg, tmp)) {
        nextflag = 1;
        while (*arg && (*arg > ' '))
            arg++;
    } else if (*arg && !strncmp("last", arg, tmp)) {
        nextflag = 2;
        while (*arg && (*arg > ' '))
            arg++;
    } else if ((!*arg && !nextflag) || (*arg && !isdigit(*arg))) {
        send_to_char("Read what?\n\r", ch);
        return 1;
    }
    //   printf("read board, arg is:%s.\n",arg);
    //   if(!strncmp("next",arg,strlen(arg))){
    //   nextflag = 1;
    if (nextflag) {
        if (!*arg) {
            msg = MSG_CURMSG(ch);
            if (nextflag == 2)
                msg--; //"read last", to get the same message again.
            looseflag = 1;
        } else {
            msg = atoi(arg);
            looseflag = 0;
        }
    } else {
        looseflag = 0;
        one_argument(arg, number);
        if (!*number || !isdigit(*number))
            return 0;
        if ((msg = atoi(number)) < 0)
            return 0;
    }
    if (GET_LEVEL(ch) < READ_LVL) {
        send_to_char("You try but fail to understand the holy words.\n\r", ch);
        return 1;
    }

    if (!num_of_msgs) {
        send_to_char("The board is empty!\n\r", ch);
        return (1);
    }

    //   msg = select_msg(msg,(nextflag)?1:0);
    for (tmp = 0, show_num = 0; tmp < num_of_msgs; tmp++)
        if (approve_msg(ch, msg_index + tmp, 0, &show_num))
            if ((!looseflag && show_num == msg) || (looseflag && show_num > msg))
                break;
    if (tmp == num_of_msgs)
        msg = -1;
    else
        msg = tmp;

    /*   if(nextflag){
   for(tmp++ ; tmp <num_of_msgs; tmp++)
     if(approve_msg(ch, msg_index + tmp, 0, &show_num)) break;
   if(tmp == num_of_msgs) msg = -1;
   else msg = tmp;
   }
   */
    if (msg < 0) {
        send_to_char("No such message.\n\r",
            ch);
        return (-1);
    }
    if (nextflag) {
        if (msg >= num_of_msgs) {
            send_to_char("No next message.\n\r", ch);
            return 1;
        } else {
            //       msg = msg + 1;
            //       if(msg >1)
            //	 MSG_CURMSG(ch, board_type) = MSG_MSGNUM(board_type, msg - 1);
        }
    }
    if (msg < 0 || msg >= num_of_msgs) {
        send_to_char("weird message number. Aborted.\n\r", ch);
        return 1;
    }
    //   if(!nextflag) MSG_CURMSG(ch, board_type) = msg;
    if (msg >= 0 && nextflag)
        MSG_CURMSG(ch) = show_num;
    ind = msg; // - 1;
    if (MSG_SLOTNUM(ind) < 0 || MSG_SLOTNUM(ind) >= INDEX_SIZE) {
        send_to_char("Sorry, the board is not working.\n\r", ch);
        log("SYSERR: Board is screwed up.");
        return 1;
    }

    if (!(MSG_HEADING(ind))) {
        send_to_char("That message appears to be screwed up.\n\r", ch);
        return 1;
    }

    if (!(msg_storage[MSG_SLOTNUM(ind)])) {
        send_to_char("That message seems to be empty.\n\r", ch);
        return 1;
    }

    sprintf(buffer, "Message %4d : %s\n\r", show_num,
        MSG_HEADING(ind));
    send_to_char(buffer, ch);
    page_string(ch->desc, msg_storage[MSG_SLOTNUM(ind)], 1);
    send_to_char("\n\r", ch);

    return 1;
}

// Removes a post by display number if ch is the poster or >= LEVEL_AREAGOD and nobody is editing
// its slot.
// Bug: the compaction loop shifts heading, slot_num, msg_num, and level without shifting
// post_time; when the board is full (num_of_msgs == max_of_msgs) and the final entry matches
// slot_num, msg_index[ind + tmp] reads past msg_index (post_time is never read; the extra read
// stays inside CREATE's padding and returns zeros).
int board_info_type::remove_msg(struct char_data* ch, char* arg)
{
    int ind, msg, slot_num, tmp, show_num, remflag;
    char number[MAX_INPUT_LENGTH], buf[MAX_INPUT_LENGTH];
    char* tmpptr;
    struct descriptor_data* d;

    one_argument(arg, number);

    if (!*number || !isdigit(*number))
        return 0;
    if (!(msg = atoi(number)))
        return (0);

    if (!num_of_msgs) {
        send_to_char("The board is empty!\n\r", ch);
        return 1;
    }
    for (tmp = 0, show_num = 0; tmp < num_of_msgs; tmp++)
        if (approve_msg(ch, msg_index + tmp, 0, &show_num))
            if (show_num == msg)
                break;
    if (tmp == num_of_msgs)
        msg = -1;
    else
        msg = tmp;
    // printf("remove_msg, msg=%d\n",msg);
    if (msg < 0 || msg >= num_of_msgs) {
        send_to_char("That message exists only in your imagination..\n\r", ch);
        return 1;
    }
    ind = msg;
    if (!MSG_HEADING(ind)) {
        send_to_char("That message appears to be screwed up.\n\r", ch);
        return 1;
    }

    //   sprintf(buf, "(%s)", GET_NAME(ch));

    slot_num = MSG_SLOTNUM(ind);
    if (slot_num < 0 || slot_num >= INDEX_SIZE) {
        log("SYSERR: The board is seriously screwed up.");
        send_to_char("That message is majorly screwed up.\n\r", ch);
        return 1;
    }

    sprintf(buf, "(%s)", GET_NAME(ch));
    if (GET_LEVEL(ch) < LEVEL_AREAGOD && !(strstr(MSG_HEADING(ind), buf))) {
        send_to_char("You cannot remove that message.\n\r", ch);
        return 1;
    }

    for (d = descriptor_list; d; d = d->next)
        if (!d->connected && d->str == &(msg_storage[slot_num])) {
            send_to_char("At least wait until the author is finished before removING(it!\n\r", ch);
            return 1;
        }
    tmpptr = msg_storage[slot_num];
    RELEASE(msg_storage[slot_num]);
    msg_storage[MSG_SLOTNUM(ind)] = 0;
    msg_storage_taken[MSG_SLOTNUM(ind)] = 0;

    tmp = 0;
    for (ind = 0; ind < num_of_msgs; ind++) {
        remflag = 0;
        if (MSG_SLOTNUM(ind) == slot_num) {
            //     printf("removing msg, ind=%d, tmp=%d\n",ind,tmp);
            remflag = 1;
            RELEASE(MSG_HEADING(ind));
            tmp++;
            num_of_msgs--;
        }
        MSG_HEADING(ind) = MSG_HEADING(ind + tmp);
        MSG_SLOTNUM(ind) = MSG_SLOTNUM(ind + tmp);
        msg_msgnum(ind, msg_msgnum(ind + tmp));
        MSG_LEVEL(ind) = MSG_LEVEL(ind + tmp);

        if (remflag)
            ind--;
    }
    send_to_char("Message removed.\n\r", ch);
    //   sprintf(buf, "$n just removed some message.");
    //   act(buf, TRUE, ch, 0, 0, TO_ROOM);
    //   save_board();

    return 1;
}

// Purges posts with no message body using a synthetic immortal character.
void board_info_type::flush_board()
{
    char_data dummy;
    char str[100];
    int i, shn;

    dummy.desc = 0;
    dummy.player.name = "Auto";
    dummy.specials.invis_level = LEVEL_IMPL;
    dummy.specials2.idnum = -1;
    GET_LEVEL(&dummy) = LEVEL_IMPL;

    for (i = 0, shn = 0; i < num_of_msgs; i++) {
        approve_msg(&dummy, msg_index + i, 0, &shn);
        if (!(msg_storage[MSG_SLOTNUM(i)])) {
            sprintf(str, "%d", shn);
            //      printf("going to remove msg %s\n",str);
            remove_msg(&dummy, str);
        }
    }
}

/* Expand the message straight into the file: '\n' -> "<br>", '\r' dropped.
 * Written a character at a time (stdio buffers it) so an arbitrarily long
 * post cannot overflow a fixed staging buffer -- a post with enough line
 * breaks used to crash the server here. */
void write_board_message_html(FILE* ht_fl, const char* text, int len)
{
    for (int j = 0; j < len; j++) {
        if (text[j] == '\r' || text[j] == '\0')
            continue;
        if (text[j] == '\n')
            fputs("<br>", ht_fl);
        else
            putc(text[j], ht_fl);
    }
}

// Writes the binary board file and companion HTML index/body files (or unlinks when empty).
// Bug: if ind_fl failed to open (NULL) and ht_fl also fails to open, calls fclose(ind_fl) on NULL.
void board_info_type::save_board()
{
    FILE* fl;
    FILE *ht_fl, *ind_fl;
    int i, no_html;
    char *tmp1 = 0, *tmp2 = 0;
    char ht_name[100];

    if (!num_of_msgs) {
        unlink(FILENAME);
        return;
    }

    if (!(fl = fopen(FILENAME, "wb"))) {
        perror("Error writing board");
        return;
    }
    no_html = 0;

    //   strcpy(ht_name, FILENAME);
    sprintf(ht_name, "%s/%s.index", BOARD_HTML_DIR, short_name);
    //   strcat(ht_name, ".index");

    if (!(ind_fl = fopen(ht_name, "w+")))
        no_html = 1;

    //   strcpy(ht_name, FILENAME);
    //   strcat(ht_name, ".html");
    sprintf(ht_name, "%s/%s.html", BOARD_HTML_DIR, short_name);
    if (!(ht_fl = fopen(ht_name, "w+"))) {
        no_html = 1;
        fclose(ind_fl);
    }

    fwrite(&(num_of_msgs), sizeof(int), 1, fl);
    fwrite(&(last_message), sizeof(int), 1, fl);

    if (!no_html) {
        fprintf(ind_fl, "<HTML>\n\r<BODY>\n\r<head>\n\r<title>%s</title></head><br>\n\r",
            title);
        fprintf(ht_fl, "<HTML>\n\r<BODY>\n\r<head>\n\r<title>%s</title></head><br>\n\r<dt>%s</dt><br><hr><br>",
            title, title);
    }
    for (i = 0; i < num_of_msgs; i++) {
        if ((tmp1 = MSG_HEADING(i)))
            msg_index[i].heading_len = strlen(tmp1) + 1;
        else
            msg_index[i].heading_len = 0;

        if (MSG_SLOTNUM(i) < 0 || MSG_SLOTNUM(i) >= INDEX_SIZE || (!(tmp2 = msg_storage[MSG_SLOTNUM(i)])))
            msg_index[i].message_len = 0;
        else
            msg_index[i].message_len = strlen(tmp2) + 1;

        fwrite(&(msg_index[i]), sizeof(struct board_msginfo), 1, fl);

        if (!no_html) {

            fprintf(ind_fl, "<A HREF=\"%s.html#Message%d\">Message %3d, %s</a><br>\n\r",
                short_name, msg_index[i].msg_num, msg_index[i].msg_num,
                (tmp1) ? tmp1 : "No title");
            fprintf(ht_fl, "<b><u><A NAME=\"Message%d\">Message %3d, %s</A></u></b><BR>", msg_index[i].msg_num, msg_index[i].msg_num,
                (tmp1) ? tmp1 : "No title");

            if (tmp2)
                write_board_message_html(ht_fl, tmp2, msg_index[i].message_len);
            fprintf(ht_fl, "<br><br>");
        }

        if (tmp1)
            fwrite(tmp1, sizeof(char), msg_index[i].heading_len, fl);
        if (tmp2)
            fwrite(tmp2, sizeof(char), msg_index[i].message_len, fl);
    }

    fclose(fl);

    if (!no_html) {
        fclose(ind_fl);
        fclose(ht_fl);
    }
}

// Reads persisted posts from filename into msg_index and msg_storage, resetting on corruption.
// Bug: error returns that call reset_board() exit without closing fl.
void board_info_type::load_board()
{
    FILE* fl;
    int i, len1 = 0, len2 = 0;
    char *tmp1 = 0, *tmp2 = 0;

    if (!(fl = fopen(FILENAME, "rb"))) {
        perror("Error reading board");
        return;
    }
    fread(&(num_of_msgs), sizeof(int), 1, fl);
    fread(&(last_message), sizeof(int), 1, fl);
    if (num_of_msgs < 1 || num_of_msgs > max_of_msgs) {
        log("SYSERR: Board file corrupt (load).  Resetting.");
        reset_board();
        return;
    }

    for (i = 0; i < num_of_msgs; i++) {
        fread(&(msg_index[i]), sizeof(struct board_msginfo), 1, fl);
        if (!(len1 = msg_index[i].heading_len)) {
            log("SYSERR: Board file corrupt!(load)  Resetting.");
            reset_board();
            return;
        }
        CREATE(tmp1, char, len1);
        if (!tmp1) {
            log("SYSERR: Error - malloc failed for board header");
            exit(1);
        }

        fread(tmp1, sizeof(char), len1, fl);
        MSG_HEADING(i) = tmp1;

        // Bug: an entry saved with no body (message_len 0) keeps its on-disk slot_num without
        // reserving it, so find_slot() can give that slot to another post; reading or removing
        // this entry then shows or frees that post's text.
        if ((len2 = msg_index[i].message_len)) {
            if ((MSG_SLOTNUM(i) = find_slot()) == -1) {
                log("SYSERR: Out of slots booting board!  Resetting..");
                reset_board();
                return;
            }
            CREATE(tmp2, char, len2);
            if (!tmp2) {
                log("SYSERR: malloc failed for board text");
                exit(1);
            }
            fread(tmp2, sizeof(char), len2, fl);
            msg_storage[MSG_SLOTNUM(i)] = tmp2;
        }
    }

    fclose(fl);
}

// Frees all message headers and body slots for this board and deletes its backing file.
// Bug: indexes msg_storage[] and msg_storage_taken[] with every entry's slot_num, unchecked.
// Never-used entries are zero-filled (slot 0), so a reset during load frees and unreserves slot
// 0, which belongs to another board's first post; a corrupt entry's on-disk slot_num may be
// negative or out of range.
void board_info_type::reset_board()
{
    int i;
    // printf("Entering board reset.\n");
    for (i = 0; i < max_of_msgs; i++) {
        if (MSG_HEADING(i)) {
            printf("Trying to remove message #%d.\n", i);
            RELEASE(MSG_HEADING(i));
        }
        if (msg_storage[MSG_SLOTNUM(i)])
            RELEASE(msg_storage[MSG_SLOTNUM(i)]);
        msg_storage_taken[MSG_SLOTNUM(i)] = 0;
        memset(&(msg_index[i]), '\0', sizeof(struct board_msginfo));
        msg_index[i].slot_num = -1;
    }
    num_of_msgs = 0;
    unlink(FILENAME);
}
// Initializes board metadata, allocates msg_index, and loads any saved posts from disk.
board_info_type::board_info_type(int objnum, int l_read, int l_write, int l_rem,
    int max_msg, const char* file, const char* titlename)
{
    // Duplicated in mail_info_type::mail_info_type; keep both constructors in sync.

    vnum = objnum;
    if (vnum > 0) {
        rnum = real_object(vnum);
        if (rnum < 0) {
            log("Board does not exist.");
            rnum = -1;
        }
    } else
        rnum = -1;

    lnum = num_of_boards;
    num_of_boards++;
    read_lvl = l_read;
    write_lvl = l_write;
    remove_lvl = l_rem;
    num_of_msgs = 0;
    max_of_msgs = max_msg;
    last_message = 0;
    //  msg_index = (struct board_msginfo *)
    //    calloc(max_msg,sizeof(struct board_msginfo));
    CREATE(msg_index, board_msginfo, max_msg);
    strcpy(short_name, file);
    sprintf(filename, "%s/%s.boa", BOARD_DIR, file);
    strcpy(title, titlename);
    load_board();
}
// Default constructor, used only implicitly as mail_info_type's base; that constructor leaks
// this 1-slot msg_index and increments num_of_boards a second time.
// Bug: leaves last_message, tmp_allflag, is_changed, short_name, and title uninitialized.
board_info_type::board_info_type()
{
    vnum = 1;
    rnum = 0;
    lnum = num_of_boards++;
    read_lvl = write_lvl = remove_lvl = 0;
    max_of_msgs = 1;
    num_of_msgs = 0;
    //  msg_index = (struct board_msginfo *)
    //    calloc(1,sizeof(struct board_msginfo));
    CREATE1(msg_index, board_msginfo);
    filename[0] = 0;
}
// Constructs a mail_info_type board and loads saved mail entries from disk.
mail_info_type::mail_info_type(int objnum, int l_read, int l_write, int l_rem,
    int max_msg, const char* file, const char* titlename) /*:
  /  board_info_type::board_info_type/(objnum, l_read, l_write, l_rem, max_msg, file)*/
{
    vnum = objnum;
    if (vnum > 0) {
        rnum = real_object(vnum);
        if (rnum < 0) {
            log("Board does not exist.");
            rnum = -1;
        }
    } else
        rnum = -1;

    lnum = num_of_boards;
    num_of_boards++;
    read_lvl = l_read;
    write_lvl = l_write;
    remove_lvl = l_rem;
    num_of_msgs = 0;
    max_of_msgs = max_msg;
    last_message = 0;
    //  msg_index = (struct board_msginfo *)
    //    calloc(max_msg,sizeof(struct board_msginfo));
    CREATE(msg_index, board_msginfo, max_msg);

    strcpy(short_name, file);
    sprintf(filename, "%s/%s.boa", BOARD_DIR, file);
    strcpy(title, titlename);

    load_board();
    //  printf("mail_info_type created\n");
}

// Composes a mail post for one or more recipients (separated by whitespace before ':') sharing a
// single msg_storage slot.
// Bug: the capacity check runs after the entry is written, so a full mail board first writes
// msg_index[max_of_msgs]; returning on an unknown recipient or on overflow leaks the headings
// already allocated and leaves msg_storage_taken[slotnum] set.
void mail_info_type::write_message(struct char_data* ch, char* arg, int num)
{
    char name[100];
    int i, numb, len, slotnum, oldmsgnum;
    time_t ct;
    char* tmstr;

    while (*arg && isspace(*arg))
        arg++;

    if (!*arg) {
        send_to_char("Send the letter to whom?\n\r", ch);
        return;
    }
    if ((slotnum = find_slot()) == -1) {
        send_to_char("The mailboard is malfunctioning - sorry.\n\r", ch);
        log("SYSERR: Mail: failed to find empty slot on write.");
        return;
    }

    oldmsgnum = num_of_msgs;

    ct = time(0);
    tmstr = (char*)asctime(localtime(&ct));
    *(tmstr + strlen(tmstr) - 1) = '\0';

    for (i = 0; i < 99 && arg[i] > 0 && arg[i] != ':'; i++)
        sprintf(buf2, "(%s)", GET_NAME(ch));
    sprintf(buf, "%6.10s %-12s :%s", tmstr, buf2, arg + i);
    len = strlen(buf) + 1;

    do {
        for (i = 0; i < 99 && arg[i] > ' ' && arg[i] != ':'; i++)
            name[i] = arg[i];
        name[i] = 0;
        arg += i;

        numb = find_name(name);

        if (numb < 0) {
            send_to_char("No such person.\n\r", ch);
            break;
        }

        /* skip blanks */
        for (; *arg && isspace(*arg); arg++)
            ;
        /*    if (!*arg) {
          send_to_char("We must have a headline!\n\r", ch);
          return;
          }
          */
        CREATE(NEW_MSG_INDEX.heading, char, len);
        if (!NEW_MSG_INDEX.heading) {
            send_to_char("The board is malfunctioning - sorry.\n\r", ch);
            return;
        }
        strcpy(NEW_MSG_INDEX.heading, buf);
        NEW_MSG_INDEX.heading[len - 1] = '\0';
        NEW_MSG_INDEX.level = GET_LEVEL(ch);
        NEW_MSG_INDEX.slot_num = slotnum;
        NEW_MSG_INDEX.msg_num = player_table[numb].idnum; // here was numb + 1;
        num_of_msgs++;
        if (num_of_msgs > max_of_msgs) {
            send_to_char("The mail system is full.\n\r", ch);
            log("ALERT: Mail system overflowed.");
            numb = -1;
            break;
        }
    } while (*arg && *arg != ':');

    if (numb < 0) {
        num_of_msgs = oldmsgnum;
        return;
    }
    arg++;

    act("$n starts to write a message.", TRUE, ch, 0, 0, TO_ROOM);
    string_add_init(ch->desc, &(msg_storage[slotnum]));
}

// Approves mail entries matching ch's idnum (or all entries when ch->specials2.idnum < 0).
int mail_info_type::approve_msg(char_data* ch, board_msginfo* msg, int cur_num, int* num)
{
    if ((msg->msg_num == ch->specials2.idnum) || (ch->specials2.idnum < 0)) {
        *num = *num + 1;
        return 1;
    }
    return 0;
}

// Notifies ch how many unread posts are waiting on news_board.
void report_news(struct char_data* ch)
{
    int count;
    char message[100];

    news_board->tmp_allflag = 0;
    count = news_board->count_msg(ch, ch->specials.board_point[news_board->lnum]);

    switch (count) {
    case 0:
        send_to_char("There is no unread news.\n\r", ch);
        break;
    case 1:
        send_to_char("There is 1 unread news.\n\r", ch);
        break;
    default:
        sprintf(message, "There are %d unread news.\n\r", count);
        send_to_char(message, ch);
        break;
    }
}

// Notifies ch whether new mail is waiting via has_mail() (replacing the old mail_board check).
void report_mail(const struct char_data* ch)
{
    char recipient[100];

    _parse_name(GET_NAME(ch), recipient);

    if (has_mail(recipient))
        send_to_char("You have new mail waiting.\n\r", ch);
    else
        send_to_char("There is no mail for you.\n\r", ch);

    /* old stuff . . . .
  int count;
  char message[100];

  count=mail_board->count_msg(ch, 0);

  switch(count){
  case 0:
    send_to_char("There is no mail for you.\n\r",ch);
    break;
  case 1:
    send_to_char("There is 1 letter for you.\n\r",ch);
    break;
  default:
    sprintf(message,"There are %d letters for you.\n\r",count);
    send_to_char(message,ch);
    break;
  }
*/
}

// Command entry point forwarding board/news/mail commands to gen_board().
ACMD(do_board)
{
    gen_board(0, ch, cmd, argument, SPECIAL_COMMAND, wtl);
}
