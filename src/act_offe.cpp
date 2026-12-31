/* ************************************************************************
 *   File: act.offensive.c                               Part of CircleMUD *
 *  Usage: player-level commands of an offensive nature                    *
 *                                                                         *
 *  All rights reserved.  See license.doc for complete information.        *
 *                                                                         *
 *  Copyright (C) 1993 by the Trustees of the Johns Hopkins University     *
 *  CircleMUD is based on DikuMUD, Copyright (C) 1990, 1991.               *
 ************************************************************************ */

#include "rots/text_formatting/argument_split.h"
#include "platdef.h"
#include <stdio.h>
#include <string.h>
#include <string>

#include "act_offe.h"
#include "color.h"
#include "comm.h"
#include "db.h"
#include "freed_watch.h"
#include "handler.h"
#include "interpre.h"
#include "limits.h"
#include "spells.h"
#include "structs.h"
#include "utils.h"
#include "warrior_spec_handlers.h"

#include "big_brother.h"
#include "char_utils.h"
#include "skill_timer.h"

/* extern variables */
extern struct room_data world;
extern struct descriptor_data* descriptor_list;
extern struct char_data* waiting_list;
extern char* dirs[];
extern int rev_dir[];
extern struct skill_data skills[MAX_SKILLS];

ACMD(do_look);
ACMD(do_stand);
ACMD(do_move);
ACMD(do_mental);

/* extern functions */
extern void raw_kill(char_data* ch, const char_data* killer, int attacktype);
int check_simple_move(struct char_data* ch, int cmd, int* move_cost, int mode);
extern char_data* g_skip_next_before_enter_for;
int get_real_stealth(const struct char_data* ch);
int find_door(const struct char_data* ch, const char* type, char* dir);
void group_gain(struct char_data* ch, const struct char_data* victim);
int check_hallucinate(struct char_data* ch, struct char_data* victim);
void appear(struct char_data* ch);
bool is_frenzy_active(char_data& attacker);

ACMD(do_hit)
{
    struct char_data* victim;

    // is this a peace room?  - Seether
    if (IS_SET(world[ch->in_room].room_flags, PEACEROOM)) {
        send_to_char("A peaceful feeling overwhelms you, and you cannot bring "
                     "yourself to attack.\n\r",
            ch);
        return;
    }

    if (IS_MENTAL(ch) || (subcmd == SCMD_WILL)) { // You really meant 'will $n'
        do_mental(ch, argument, wtl, CMD_HIT, 0);
        return;
    }

    if (argument)
        one_argument(argument, arg);
    else
        *arg = 0;

    victim = 0;

    if (wtl && (wtl->targ1.type == TARGET_CHAR) && char_exists(wtl->targ1.ch_num))
        victim = wtl->targ1.ptr.ch;
    else if (*arg)
        victim = get_char_room_vis(ch, arg);

    if (victim && CAN_SEE(ch, victim) && (victim->in_room == ch->in_room)) {
        if (victim == ch) {
            send_to_char("You hit yourself...OUCH!.\n\r", ch);
            act("$n hits $mself, and says OUCH!", FALSE, ch, 0, victim, TO_ROOM);
            return;
        }
        if ((IS_AFFECTED(ch, AFF_CHARM) && ch->master == victim) || (IS_AFFECTED(victim, AFF_CHARM) && victim->master == ch)) {
            act("$N is just such a good friend, you simply can't hit $M.", FALSE, ch, 0, victim,
                TO_CHAR);
            return;
        }
        if (!IS_NPC(ch) && IS_NPC(victim) && (subcmd == SCMD_HIT) && (GET_LEVEL(ch) < 4) && (GET_LEVEL(victim) > GET_LEVEL(ch) * 3 + 2)) {
            act("Your arm refuses to attack such a powerful opponent.\n\r"
                "Try to consider your enemy first.\n\r",
                FALSE, ch, 0, victim, TO_CHAR);
            return;
        }
        if (!IS_NPC(ch) && GET_LEVEL(ch) < 10 && !IS_NPC(victim) && RACE_GOOD(ch) && RACE_GOOD(victim)) {
            act("The will of the Valar holds your attack in check.\n\r", FALSE, ch, 0, victim,
                TO_CHAR);
            return;
        }
        if (!IS_NPC(ch) && !IS_NPC(victim) && ((GET_LEVEL(ch) + GET_LEVEL(victim)) < 8) && !other_side(ch, victim)) {
            act("You can't do it now. Group with this person and get some levels "
                "instead.\n\r",
                FALSE, ch, 0, victim, TO_CHAR);
            return;
        }

        game_rules::big_brother& bb_instance = game_rules::big_brother::instance();
        if (!bb_instance.is_target_valid(ch, victim)) {
            send_to_char("You feel the Gods looking down upon you, and protecting your target.  "
                         "Your hand is stayed.\r\n",
                ch);
            return;
        }

        if (!check_sanctuary(ch, victim))
            return;

        if ((GET_POS(ch) == POSITION_STANDING) && (victim != ch->specials.fighting)) {
            act("$n attacks $N!", TRUE, ch, 0, victim, TO_NOTVICT);
            act("$CD$n attacks YOU!", FALSE, ch, NULL, victim, TO_VICT);
            act("$CHYou attack $N!", FALSE, ch, NULL, victim, TO_CHAR);

            freed_watch attacker_watch(ch);
            hit(ch, victim, TYPE_UNDEFINED);
            /* The blow can remove the attacker (a riposte that kills it, a script). */
            if (attacker_watch.freed()) {
                return;
            }

            (void)WAIT_STATE(ch, 2);
        } else {
            if (victim == ch->specials.fighting)
                send_to_char("You do the best you can!\n\r", ch);
            else if (victim->specials.fighting != ch)
                send_to_char("You already have a fight to worry about.\n\r", ch);
            else {
                ch->specials.fighting = victim;
                act("$n turns to fight you!", TRUE, ch, 0, victim, TO_VICT);
                act("$n turns to fight $N.", TRUE, ch, 0, victim, TO_NOTVICT);
                act("You turn to fight $N.", FALSE, ch, 0, victim, TO_CHAR);
            }
        }
    } else {
        if (*arg)
            send_to_char("They aren't here.\n\r", ch);
        else
            send_to_char("Hit who?\n\r", ch);
    }
}

// Returns true if ch has a master in the same room (excluding NPC assisting another NPC).
bool should_assist_master(const char_data* ch)
{
    auto master = ch->master;

    if (!master) {
        return false;
    }

    if (IS_NPC(ch) && IS_NPC(master)) {
        return false;
    }

    auto master_in_room = master->in_room;
    auto ch_in_room = ch->in_room;

    return master_in_room == ch_in_room;
}

ACMD(do_assist)
{
    struct char_data *helpee, *opponent;
    struct waiting_type tmpwtl;

    if (ch->specials.fighting) {
        send_to_char("You're already fighting!  How can you assist someone else?\n\r", ch);
        return;
    }

    one_argument(argument, arg);

    if (!wtl)
        helpee = get_char_room_vis(ch, arg);
    else if ((wtl->targ1.type == TARGET_CHAR) && char_exists(wtl->targ1.ch_num)) {
        helpee = wtl->targ1.ptr.ch;
        if (helpee && helpee->in_room != ch->in_room)
            helpee = 0;
    } else
        helpee = 0;

    if (!helpee) {
        send_to_char("Whom do you wish to assist?\n\r", ch);
        return;
    }

    if (should_assist_master(ch) && helpee == ch) {
        helpee = ch->master;
    }

    if (helpee == ch) {
        send_to_char("You can't help yourself any more than this!\n\r", ch);
        return;
    }

    opponent = helpee->specials.fighting;

    if (!opponent) {
        act("But nobody is fighting $M!", FALSE, ch, 0, helpee, TO_CHAR);
        return;
    }

    if (!CAN_SEE(ch, opponent)) {
        act("You can't see who is fighting $M!", FALSE, ch, 0, helpee, TO_CHAR);
        return;
    }

    game_rules::big_brother& bb_instance = game_rules::big_brother::instance();
    if (!bb_instance.is_target_valid(ch, opponent)) {
        send_to_char("You feel the Gods looking down upon you, and protecting your target.  Your "
                     "hand is stayed.\r\n",
            ch);
        return;
    }

    send_to_char("You join the fight!\n\r", ch);
    act("$N assists you!", 0, helpee, 0, ch, TO_CHAR);
    act("$n assists $N.", FALSE, ch, 0, helpee, TO_NOTVICT);
    tmpwtl.targ1.type = TARGET_CHAR;
    tmpwtl.targ1.ptr.ch = opponent;
    tmpwtl.targ1.ch_num = opponent->abs_number;
    tmpwtl.cmd = CMD_HIT;
    tmpwtl.subcmd = 0;
    do_hit(ch, argument, &tmpwtl, CMD_HIT, SCMD_MURDER);
}

ACMD(do_slay)
{
    struct char_data* victim;

    if ((GET_LEVEL(ch) < LEVEL_GOD) || IS_NPC(ch)) {
        do_hit(ch, argument, wtl, cmd, subcmd);
        return;
    }

    one_argument(argument, arg);

    if (!*arg) {
        send_to_char("Kill who?\n\r", ch);
    } else {
        if (!(victim = get_char_room_vis(ch, arg)))
            send_to_char("They aren't here.\n\r", ch);
        else if (ch == victim)
            send_to_char("Your mother would be so sad.. :(\n\r", ch);
        else if (GET_LEVEL(ch) <= GET_LEVEL(victim))
            send_to_char("You can only slay wimpier things\n\r", ch);
        else {
            act("You chop $M to pieces!  Ah!  The blood!", FALSE, ch, 0, victim, TO_CHAR);
            act("$N chops you to pieces!", FALSE, victim, 0, ch, TO_CHAR);
            act("$n bloodlessly slays $N!", FALSE, ch, 0, victim, TO_NOTVICT);
            raw_kill(victim, NULL, 0);
        }
    }
}

ACMD(do_order)
{
    char name[MAX_INPUT_LENGTH], message[MAX_INPUT_LENGTH];
    char found = FALSE;
    int org_room;
    struct char_data* victim;

    if (IS_SHADOW(ch)) {
        send_to_char("Who'd listen to a shadow?.\n\r", ch);
        return;
    }

    half_chop(argument, name, message);

    if (!*name || !*message)
        send_to_char("Order who to do what?\n\r", ch);
    else if (!(victim = get_char_room_vis(ch, name)) && !is_abbrev(name, "followers"))
        send_to_char("That person isn't here.\n\r", ch);
    else if (ch == victim)
        send_to_char("You obviously suffer from skitzofrenia.\n\r", ch);

    else {
        if (IS_AFFECTED(ch, AFF_CHARM)) {
            send_to_char("Your superior would not aprove of you giving orders.\n\r", ch);
            return;
        }

        if (victim) {
            if (utils::is_guardian(*victim)) {
                send_to_char("Your guardian appears unwilling to do your bidding.\n\r", ch);
                return;
            }

            const std::string order = std::string("$N orders you to '") + message + "'";
            act(order.c_str(), FALSE, victim, 0, ch, TO_CHAR);

            if (GET_SPEC(ch) != PLRSPEC_PETS)
                act("$n gives $N an order.", FALSE, ch, 0, victim, TO_ROOM);

            if ((victim->master != ch) || !IS_AFFECTED(victim, AFF_CHARM))
                act("$n has an indifferent look.", FALSE, victim, 0, 0, TO_ROOM);
            else {
                send_to_char("Ok.\n\r", ch);
                command_interpreter(victim, message);
            }
        } else { /* This is order "followers" */
            act("$n issues an order.", FALSE, ch, 0, victim, TO_ROOM);

            org_room = ch->in_room;

            // An order can remove its follower, its following or ch: go on from an entry still on
            // ch's list.
            freed_watch leader_watch(ch);
            follow_type* entry = ch->followers;
            while (entry) {
                char_data* follower = entry->follower;
                if (org_room != follower->in_room || !IS_AFFECTED(follower, AFF_CHARM)
                    || utils::is_guardian(*follower)) {
                    entry = entry->next;
                    continue;
                }

                follow_type* following_entry = entry->next;
                char_data* following_follower = nullptr;
                if (following_entry) {
                    following_follower = following_entry->follower;
                }

                found = TRUE;
                command_interpreter(follower, message);
                if (leader_watch.freed()) {
                    return;
                }

                if (is_follower_entry(ch, entry, follower)) {
                    entry = entry->next;
                } else if (is_follower_entry(ch, following_entry, following_follower)) {
                    entry = following_entry;
                } else {
                    entry = nullptr;
                }
            }
            if (found)
                send_to_char("Ok.\n\r", ch);
            else
                send_to_char("Nobody here is willing to carry out your orders!\n\r", ch);
        }
    }
}

/* XXX: Fix double message on flee */
ACMD(do_flee)
{
    int i, attempt, loose, die, res, move_cost;
    struct char_data* tmpch;
    void gain_exp(struct char_data*, int);

    if (GET_TACTICS(ch) == TACTICS_BERSERK) {
        send_to_char("You are too enraged to flee!\n\r", ch);
        return;
    }

    if (GET_POS(ch) < POSITION_SLEEPING)
        return;

    if (GET_POS(ch) < POSITION_FIGHTING)
        do_stand(ch, "", 0, 0, 0);

    for (i = 0; i < 6; i++) {
        attempt = number(0, NUM_OF_DIRS - 1);
        res = CAN_GO(ch, attempt) && !IS_SET(EXIT(ch, attempt)->exit_info, EX_NOFLEE) && !IS_SET(EXIT(ch, attempt)->exit_info, EX_NOWALK);

        if (res) {
            res = !IS_SET(world[EXIT(ch, attempt)->to_room].room_flags, DEATH);
            if (IS_NPC(ch)) {
                res = res && ((!IS_SET(ch->specials2.act, MOB_STAY_ZONE) || (world[EXIT(ch, attempt)->to_room].zone == world[ch->in_room].zone)) && (!IS_SET(ch->specials2.act, MOB_STAY_TYPE) || (world[EXIT(ch, attempt)->to_room].sector_type == world[ch->in_room].sector_type)));
            }
        }

        if (res) {
            act("$n panics, and attempts to flee!", TRUE, ch, 0, 0, TO_ROOM);

            freed_watch fleer_watch(ch);
            die = check_simple_move(ch, attempt, &move_cost, SCMD_FLEE);
            /* An ON_BEFORE_ENTER script where it fled to removed the one fleeing. */
            if (fleer_watch.freed()) {
                return;
            }

            const int taken_by_special = special(ch, cmd + 1, "", SPECIAL_COMMAND, 0);
            // A procedure here removed the one fleeing.
            if (fleer_watch.freed()) {
                return;
            }

            // Bug: number(0, 1) randomly suppresses stop_riding(ch) and exhaustion text on failure.
            if (!taken_by_special && number(0, 1) && die) {
                /* The escape has not succeded */
                switch (die) {
                case 1:
                case 2:
                case 5:
                case 7:
                    break;
                case 3:
                    act("$n tries to flee, but is too exhausted!", TRUE, ch, 0, 0, TO_ROOM);
                    send_to_char("You are too exhausted to flee!\n\r", ch);
                    break;
                case 6:
                case 4:
                    stop_riding(ch);
                    break;
                };
            }

            /* If die = 0, implies success */
            if (!die) {
                if (ch->specials.fighting) {
                    loose = GET_LEVEL(ch) + GET_LEVEL(ch->specials.fighting);
                    if (!IS_NPC(ch))
                        gain_exp(ch, -loose);

                    /* disengaging now moved into char_from_room  **********/
                    //	  if (ch->specials.fighting->specials.fighting == ch)
                    for (tmpch = world[ch->in_room].people; tmpch; tmpch = tmpch->next_in_room)
                        if (tmpch->specials.fighting == ch)
                            stop_fighting(tmpch);
                    stop_fighting(ch);
                }

                if (IS_AFFECTED(ch, AFF_HUNT))
                    REMOVE_BIT(ch->specials.affected_by, AFF_HUNT);

                send_to_char("You flee head over heels.\n\r", ch);
                act("$n flees head over heels!", FALSE, ch, 0, 0, TO_ROOM);
                g_skip_next_before_enter_for = ch;
                do_move(ch, dirs[attempt], 0, attempt + 1, SCMD_FLEE);
                return;
            }
            // A failed attempt ends the flee (one attempt per command); falling through to the
            // PANIC block repeats "$n panics, and attempts to flee!" (the double message above).
            break;
        }
    }

    /* All flees were failed */
    send_to_char("PANIC!  You couldn't escape!\n\r", ch);
    act("$n panics, and attempts to flee!", TRUE, ch, 0, 0, TO_ROOM);

    return;
}

ACMD(do_bash)
{
    struct char_data* victim;
    int prob, door, next_mode, other_room, tmp;
    struct room_direction_data* back;
    char type[MAX_INPUT_LENGTH], dir[MAX_INPUT_LENGTH];

    if (IS_SHADOW(ch)) {
        send_to_char("You are too airy for that.\n\r", ch);
        subcmd = -1;
    }

    game_rules::big_brother& bb_instance = game_rules::big_brother::instance();
    one_argument(argument, arg);

    switch (subcmd) {
    case 0:
        if (GET_POS(ch) < POSITION_FIGHTING) {
            send_to_char("You need to stand up first.\n\r", ch);
            return;
        }

        door = -1;
        if (!(victim = get_char_room_vis(ch, arg))) {
            if (ch->specials.fighting)
                victim = ch->specials.fighting;
            else {
                argument_interpreter(argument, type, dir);
                door = find_door(ch, type, dir);
            }
        }

        if (victim) {
            if (IS_SET(world[ch->in_room].room_flags, PEACEROOM)) {
                send_to_char("A peaceful feeling overwhelms you, and you "
                             "cannot bring yourself to attack.\n\r",
                    ch);
                return;
            }
            if (victim == ch) {
                send_to_char("Aren't we funny today...\n\r", ch);
                return;
            }

            if (!bb_instance.is_target_valid(ch, victim, SKILL_BASH)) {
                send_to_char("You feel the Gods looking down upon you, and protecting your target. "
                             " You freeze momentarily, and reconsider your action.\r\n",
                    ch);
                return;
            }

            if (!check_hallucinate(ch, victim))
                return;
            if (IS_SHADOW(victim)) {
                send_to_char("Your bash encounters nothing but thin air.\n\r", ch);
                return;
            }
            if (!GET_SKILL(ch, SKILL_BASH)) {
                send_to_char("Learn how to bash properly first!\n\r", ch);
                return;
            }

            if (IS_SET(victim->specials.affected_by, AFF_BASH)) {
                send_to_char("Your victim is already bashed!\n\r", ch);
                return;
            }
            next_mode = 1;
        } else if (door >= 0) {
            if (IS_RIDING(ch)) {
                send_to_char("You cannot do it while riding.\n\r", ch);
                return;
            }
            if (!IS_SET(EXIT(ch, door)->exit_info, EX_ISDOOR)) {
                send_to_char("That's impossible, I'm afraid.\n\r", ch);
                return;
            } else if (!IS_SET(EXIT(ch, door)->exit_info, EX_CLOSED)) {
                send_to_char("It's already open!\n\r", ch);
                return;
            }
            next_mode = 3;
            if (GET_MOVE(ch) < 10) {
                send_to_char("You are too tired for that.\n\r", ch);
                return;
            }
        } else {
            send_to_char("Bash who?\n\r", ch);
            return;
        }

        (void)WAIT_STATE_FULL(ch, skills[SKILL_BASH].beats, CMD_BASH, next_mode, 50, 0,
            (next_mode == 1) ? GET_ABS_NUM(victim) : door, victim,
            AFF_WAITING | AFF_WAITWHEEL, (next_mode == 1) ? TARGET_CHAR : TARGET_OTHER);
        return;

    case 1:
        if (GET_POS(ch) < POSITION_FIGHTING) {
            send_to_char("You need to stand up first.\n\r", ch);
            return;
        }
        if ((wtl->targ1.type != TARGET_CHAR) || !char_exists(wtl->targ1.ch_num)) {
            send_to_char("Your victim is no longer among us.\n\r", ch);
            return;
        }
        victim = (struct char_data*)wtl->targ1.ptr.ch;
        if (!CAN_SEE(ch, victim)) {
            send_to_char("Bash who?\n\r", ch);
            return;
        }
        if (ch->in_room != victim->in_room) {
            send_to_char("You target is not here any longer\n\r", ch);
            return;
        }
        if (IS_NPC(victim) && MOB_FLAGGED(victim, MOB_NOBASH)) {
            act("You try to bash $N, but only bruise yourself.", FALSE, ch, 0, victim, TO_CHAR);
            act("$n tries to bash $N, but only bruises $mself.", FALSE, ch, 0, victim, TO_ROOM);
            return;
        }
        if (IS_SET(victim->specials.affected_by, AFF_BASH)) {
            send_to_char("Your victim is already bashed!\n\r", ch);
            return;
        }

        if (!bb_instance.is_target_valid(ch, victim, SKILL_BASH)) {
            send_to_char("You feel the Gods looking down upon you, and protecting your target.  "
                         "You freeze momentarily, and reconsider your action.\r\n",
                ch);
            return;
        }

        /*
         * bash prob. is like a hit, except victim parry is halved,
         * and OB = OB*3/2 -= (1d60-30)
         */
        prob = GET_SKILL(ch, SKILL_BASH);
        prob += get_real_OB(ch) * 3 / 2;
        prob -= get_real_dodge(victim);
        prob -= get_real_parry(victim) / 2;
        prob -= GET_LEVELA(victim) * 3;
        prob += GET_PROF_LEVEL(PROF_WARRIOR, ch);
        prob += number(0, MAX(1, 35 + get_real_OB(ch) / 4));
        prob += number(-40, 40);
        prob -= 160;
        if (is_frenzy_active(*ch)) {
            prob = 1;
        }
        if (prob < 0)
            damage(ch, victim, 0, SKILL_BASH, 0);
        else {
            player_spec::battle_mage_handler bash_victim_battle_mage(victim);
            bool victim_resists_cast_interruption = IS_AFFECTED(victim, AFF_WAITWHEEL)
                && GET_WAIT_PRIORITY(victim) <= 40
                && !bash_victim_battle_mage.does_spell_get_interrupted();

            /* Bash's priority-80 force-complete would otherwise always beat a
               casting battle mage's spell (priority 30) regardless of tactics/
               levels, since WAIT_STATE_FULL clears AFF_WAITWHEEL before damage()
               ever reaches the does_spell_get_interrupted() roll that ordinary
               weapon hits already respect (fight.cpp). Skip the clobber here the
               same way, so a resisted roll leaves the cast running uninterrupted. */
            if (!victim_resists_cast_interruption) {
                const int knocked_down_pulses
                    = PULSE_VIOLENCE * 3 / 2 + number(0, PULSE_VIOLENCE / 2);
                // Ending the victim's own delay runs the rest of a paused script, which can remove
                // the victim or the basher.
                freed_watch basher_watch(ch);
                if (!WAIT_STATE_FULL(victim, knocked_down_pulses, CMD_BASH, 2, 80, 0, 0, 0,
                        AFF_WAITING | AFF_BASH, TARGET_IGNORE)) {
                    return;
                }

                if (basher_watch.freed()) {
                    return;
                }
            }
            damage(ch, victim, 1, SKILL_BASH, 0);
        }
        return;

    case 2:
        abort_delay(ch);
        REMOVE_BIT(ch->specials.affected_by, AFF_BASH);
        if (GET_POS(ch) > POSITION_INCAP) {
            act("$n has recovered from a bash!", TRUE, ch, 0, 0, TO_ROOM);
            act("You have regained your balance!", TRUE, ch, 0, 0, TO_CHAR);
            if (GET_POS(ch) < POSITION_FIGHTING)
                do_stand(ch, "", 0, 0, 0);
        }
        break;

    case 3:
        if (wtl->targ1.type != TARGET_OTHER) {
            send_to_char("Something went wrong in your bashing.\n\r", ch);
            return;
        }
        door = wtl->targ1.ch_num;
        if (!EXIT(ch, door)) {
            //       abort_delay(ch);
            return;
        }
        if (!IS_SET(EXIT(ch, door)->exit_info, EX_ISDOOR)) {
            send_to_char("That's impossible, I'm afraid.\n\r", ch);
            return;
        } else if (!IS_SET(EXIT(ch, door)->exit_info, EX_CLOSED)) {
            send_to_char("It's already open!\n\r", ch);
            return;
        }

        prob = (GET_SKILL(ch, SKILL_BASH) / 10 + GET_STR(ch) - 20) * 5;

        tmp = GET_RACE(ch);
        if ((tmp == RACE_WOOD) || (tmp == RACE_HIGH) || (tmp == RACE_HOBBIT)) {
            sprintf(buf, "You throw your light body on the %s.\n\r", EXIT(ch, door)->keyword);
            send_to_char(buf, ch);
            sprintf(buf, "$n throws $mself on the %s.\n\r", EXIT(ch, door)->keyword);
            act(buf, TRUE, ch, 0, 0, TO_ROOM);
            prob = -1;
        } else {
            sprintf(buf, "You throw yourself on the %s.\n\r", EXIT(ch, door)->keyword);
            send_to_char(buf, ch);
            sprintf(buf, "$n throws $mself on the %s.\n\r", EXIT(ch, door)->keyword);
            act(buf, TRUE, ch, 0, 0, TO_ROOM);
        }
        if ((tmp == RACE_URUK) || (tmp == RACE_DWARF))
            prob += 10;

        if ((tmp == RACE_BEORNING) || (tmp == RACE_OLOGHAI))
            prob += 20;

        if (IS_SET(EXIT(ch, door)->exit_info, EX_DOORISHEAVY))
            prob = -1;
        if (IS_SET(EXIT(ch, door)->exit_info, EX_NOBREAK))
            prob = -1;

        if (prob < 0) {
            sprintf(buf, "The %s would not budge.\n\r", EXIT(ch, door)->keyword);
            send_to_char(buf, ch);
            return;
        }
        if (number(0, 99) > prob) { // failure
            send_to_char("You only injure yourself.\n\r", ch);
            GET_HIT(ch) -= number(1, 20);
            GET_MOVE(ch) -= 10;
            update_pos(ch);
            if (GET_POS(ch) == POSITION_STANDING)
                GET_POS(ch) = POSITION_RESTING;
            return;
        }
        SET_BIT(EXIT(ch, door)->exit_info, EX_ISBROKEN);
        REMOVE_BIT(EXIT(ch, door)->exit_info, EX_CLOSED | EX_LOCKED);
        sprintf(buf, "The %s crashes open! You fall through it.\n\r", EXIT(ch, door)->keyword);
        send_to_char(buf, ch);
        sprintf(buf, "The %s crashes open! $n falls through it.\n\r", EXIT(ch, door)->keyword);
        act(buf, TRUE, ch, 0, 0, TO_ROOM);
        if ((other_room = EXIT(ch, door)->to_room) != NOWHERE) {
            if ((back = world[other_room].dir_option[rev_dir[door]]))
                if (back->to_room == ch->in_room) {
                    SET_BIT(back->exit_info, EX_ISBROKEN);
                    REMOVE_BIT(back->exit_info, EX_CLOSED | EX_LOCKED);
                    if (back->keyword) {
                        sprintf(buf, "The %s suddenly crashes open.\n\r", fname(back->keyword));
                        send_to_room(buf, EXIT(ch, door)->to_room);
                    } else
                        send_to_room("The door is opened from the other side.\n\r",
                            EXIT(ch, door)->to_room);
                }
            stop_riding(ch);
            char_from_room(ch);
            char_to_room(ch, other_room);
            do_look(ch, "\0", 0, 0, 0);
            act("$n falls in.", TRUE, ch, 0, 0, TO_ROOM);
        }
        GET_POS(ch) = POSITION_SITTING;
        (void)WAIT_STATE_FULL(ch, PULSE_VIOLENCE * 3, CMD_BASH, 2, 80, 0, 0, 0,
            AFF_WAITING | AFF_BASH, TARGET_NONE);

        break;
    case -1: // emergency exit.
    default:
        REMOVE_BIT(ch->specials.affected_by, AFF_BASH);
        abort_delay(ch);
        return;
    }
}

char* rescue_message[MAX_RACES][2] = {
    { "Fearless, you leap into harms way!\r\n", "$n rescues $N.\r\n" },
    { "Shouting 'Elendil!', you leap to the rescue!\r\n",
        "Shouting 'Elendil', $n fearlessly rescues $N.\r\n" },
    { "A harsh guttural warcry escapes your lips as you leap to the rescue!\r\n",
        "Shouting 'Khazad Ai-Menu' $n fearlessly rescues $N.\r\n" },
    { "Shouting 'A Elbereth Githloriel!', you leap to the rescue.\r\n",
        "Shouting 'A Elbereth Githloriel', $n fearlessly rescues $N.\r\n" },
    { "Shouting 'For the Shire!', you leap to the rescue.\r\n",
        "Shouting 'For the Shire', $n the brave little halfling rescues $N.\r\n" },
    { "Fearless, you leap into harms way!\r\n", "$n rescues $N.\r\n" },
    { "With a bellowing roar, you leap to the rescue!\r\n",
        "Roaring, $n fearlessly rescues $N.\r\n" }
};

char_data* find_rescue_attacker(char_data* rescuer, char_data* victim)
{
    byte shadow_flag = IS_SHADOW(rescuer);
    char_data* tmp_ch;

    for (tmp_ch = world[rescuer->in_room].people;
         tmp_ch && ((tmp_ch->specials.fighting != victim) || (shadow_flag && !IS_SHADOW(tmp_ch)) || (!shadow_flag && IS_NPC(tmp_ch) && IS_SHADOW(tmp_ch)));
         tmp_ch = tmp_ch->next_in_room)
        ;

    return tmp_ch;
}

char_data* find_most_hurt_rescuable_follower(char_data* leader, bool* saw_follower, bool* follower_here)
{
    char_data* worst = nullptr;
    long long worst_health = 0;

    if (saw_follower)
        *saw_follower = false;
    if (follower_here)
        *follower_here = false;

    for (follow_type* k = leader->followers; k; k = k->next) {
        char_data* pet = k->follower;

        if (pet->in_room != leader->in_room)
            continue;
        if (!IS_AFFECTED(pet, AFF_CHARM))
            continue;
        if (follower_here)
            *follower_here = true;
        if (!CAN_SEE(leader, pet))
            continue;
        if (saw_follower)
            *saw_follower = true;
        if (GET_MAX_HIT(pet) <= 0)
            continue;
        if (!find_rescue_attacker(leader, pet))
            continue;

        long long health = (1000LL * GET_HIT(pet)) / GET_MAX_HIT(pet);
        if (!worst || health < worst_health) {
            worst = pet;
            worst_health = health;
        }
    }

    return worst;
}

ACMD(do_rescue)
{

    int room_message = 1;

    struct char_data *victim, *tmp_ch;
    byte percent, prob, shadow_flag;

    if (IS_SHADOW(ch)) {
        send_to_char("You are too insubstantial to do that.\n\r", ch);
        return;
    }

    if (IS_NPC(ch) && MOB_FLAGGED(ch, MOB_ORC_FRIEND) && MOB_FLAGGED(ch, MOB_PET)) {
        act("$n shrugs at you.", FALSE, ch, 0, ch->master, TO_VICT);
        act("$n shrugs at $N.", FALSE, ch, 0, ch->master, TO_NOTVICT);
        return;
    }

    /* A bare 'rescue' names nobody, whatever target the interpreter filled in. */
    const char* rest = argument;
    while (*rest == ' ')
        rest++;
    if (!*rest) {
        send_to_char("Who do you want to rescue?\n\r", ch);
        return;
    }

    /* one_argument() drops a word that opens with a quote (it never copies its
     * first letter), while the target parser strips the quotes, so read a
     * quoted word here the same way -- 'leader' must mean leader. */
    if (*rest == '\'') {
        int length = 0;
        for (const char* letter = rest + 1; *letter && *letter != '\'' && length < MAX_INPUT_LENGTH - 1; letter++)
            arg[length++] = LOWER(*letter);
        arg[length] = '\0';
    } else {
        one_argument(argument, arg);
    }
    const bool wants_leader = is_abbrev(arg, "leader") || is_abbrev(arg, "master");
    const bool wants_followers = !wants_leader && is_abbrev(arg, "followers");

    // Keyword precedence for typed/ordered rescues (cmd == CMD_RESCUE; mob bodyguards pass cmd 0):
    // - When the leader (or a charmed follower) is in the room, seen or not, 'leader'/'master'
    //   (or 'followers') beats matching enemy names (e.g. "orc leader"); otherwise the word falls
    //   back to a name lookup.
    // - If the leader or a charmed follower is in the room but unseen, report "not here" rather
    //   than falling back to a room character name.
    victim = nullptr;
    if (cmd == CMD_RESCUE) {
        if (wants_leader) {
            if (ch->master && ch->master->in_room == ch->in_room) {
                if (!CAN_SEE(ch, ch->master)) {
                    send_to_char("Your leader isn't here.\n\r", ch);
                    return;
                }
                victim = ch->master;
            }
        } else if (wants_followers) {
            bool saw_follower = false;
            bool follower_here = false;
            victim = find_most_hurt_rescuable_follower(ch, &saw_follower, &follower_here);
            if (!victim && saw_follower) {
                send_to_char("None of your followers need rescuing.\n\r", ch);
                return;
            }
            if (!victim && follower_here) {
                send_to_char("None of your followers are here.\n\r", ch);
                return;
            }
        }
    }

    if (victim) {
        /* A keyword applied. */
    } else if (wtl && wtl->targ1.type == TARGET_CHAR) {
        if (!char_exists(wtl->targ1.ch_num) || wtl->targ1.ptr.ch->in_room != ch->in_room) {
            send_to_char("Alas! You lost your victim.\n\r", ch);
            return;
        }
        victim = wtl->targ1.ptr.ch;
    } else if (!(victim = get_char_room_vis(ch, arg))) {
        /* The word named nobody here, and no keyword applied. */
        if (wants_leader)
            send_to_char("Your leader isn't here.\n\r", ch);
        else if (wants_followers)
            send_to_char("None of your followers are here.\n\r", ch);
        else
            send_to_char("Who do you want to rescue?\n\r", ch);
        return;
    }
    if (victim == ch) {
        send_to_char("What about fleeing instead?\n\r", ch);
        return;
    }

    if (ch->specials.fighting == victim) {
        send_to_char("How can you rescue someone you are trying to kill?\n\r", ch);
        return;
    }

    shadow_flag = IS_SHADOW(ch);

    tmp_ch = find_rescue_attacker(ch, victim);

    if (!tmp_ch) {
        if (!shadow_flag)
            act("But no mortal is fighting $M!", FALSE, ch, 0, victim, TO_CHAR);
        else
            act("But no wraith is fighting $M!", FALSE, ch, 0, victim, TO_CHAR);
        return;
    }

    percent = number(1, 101); /* 101% is a complete failure */
    prob = GET_SKILL(ch, SKILL_RESCUE);

    if (percent > prob) {
        send_to_char("You fail the rescue!\n\r", ch);
        return;
    }

    if (GET_RACE(ch) >= 7) {
        send_to_char("You shouldn't have rescue, stop using it!\r\n", ch);
        return;
    }

    send_to_char(rescue_message[GET_RACE(ch)][0], ch);
    act("To your relief $N has rescued you.", FALSE, victim, 0, ch, TO_CHAR);
    act(rescue_message[GET_RACE(ch)][room_message], FALSE, ch, 0, victim, TO_NOTVICT);

    if (victim->specials.fighting == tmp_ch)
        stop_fighting(victim);
    if (tmp_ch->specials.fighting)
        stop_fighting(tmp_ch);
    if (victim->specials.fighting)
        stop_fighting(victim);

    set_fighting(ch, tmp_ch);
    set_fighting(tmp_ch, ch); // Was commented out.  Uncommented by Fingolfin 1/1/02
    tmp_ch->specials.fighting = ch;

    // Defender specialized characters don't have a delay from rescue.
    game_types::player_specs spec = utils::get_specialization(*ch);
    if (spec != game_types::PS_Defender) {
        // Ending the rescued one's delay runs the rest of a paused script, which can remove the
        // rescuer.
        freed_watch rescuer_watch(ch);
        (void)WAIT_STATE(victim, PULSE_VIOLENCE / 3);
        if (rescuer_watch.freed()) {
            return;
        }

        (void)WAIT_STATE(ch, PULSE_VIOLENCE / 2);
    }
}

//============================================================================
// Probability used for kick and beorning skills.
//============================================================================
int get_prob_skill(char_data* attacker, char_data* victim, int skill)
{
    int prob = GET_SKILL(attacker, skill);
    prob -= get_real_dodge(victim) / 2;
    prob -= get_real_parry(victim) / 2;
    prob += get_real_OB(attacker) / 2;
    prob += number(1, 100);
    prob -= 120;
    return prob;
}

/*
 * Also handles wild swing.
 */
ACMD(do_kick)
{
    struct char_data* victim;
    struct char_data* t;
    sh_int prob, num, dam;
    int attacktype;

    if (IS_SHADOW(ch)) {
        send_to_char("You are too insubstantial to do that.\n\r", ch);
        return;
    }

    if (subcmd == SCMD_KICK)
        attacktype = SKILL_KICK;
    else if (subcmd == SCMD_SWING)
        attacktype = SKILL_SWING;
    else
        return;

    if (IS_SET(world[ch->in_room].room_flags, PEACEROOM)) {
        send_to_char("A peaceful feeling overwhelms you, "
                     "and you cannot bring yourself to attack.\n\r",
            ch);
        return;
    }

    victim = NULL;
    if (wtl && wtl->targ1.type == TARGET_CHAR && char_exists(wtl->targ1.ch_num)) {
        victim = wtl->targ1.ptr.ch;
    } else if (wtl && (wtl->targ1.type == TARGET_TEXT)) {
        victim = get_char_room_vis(ch, wtl->targ1.ptr.text->text);
    } else {
        one_argument(argument, arg);
        victim = get_char_room_vis(ch, arg);
    }

    if (!victim) {
        if (ch->specials.fighting) {
            victim = ch->specials.fighting;
        } else {
            if (attacktype == SKILL_KICK)
                send_to_char("Kick who?\n\r", ch);
            else
                send_to_char("Swing at who?\n\r", ch);

            return;
        }
    }

    game_rules::big_brother& bb_instance = game_rules::big_brother::instance();
    if (!bb_instance.is_target_valid(ch, victim, attacktype)) {
        send_to_char("You feel the Gods looking down upon you, and protecting your target.  You "
                     "freeze momentarily, and reconsider your action.\r\n",
            ch);
        return;
    }

    if (victim->in_room != ch->in_room) {
        if (attacktype == SKILL_KICK)
            send_to_char("Kick who?\n\r", ch);
        else
            send_to_char("Swing at who?\n\r", ch);

        return;
    }

    if (victim == ch) {
        send_to_char("Aren't we funny today...\n\r", ch);
        return;
    }

    if (IS_SHADOW(victim)) {
        if (attacktype == SKILL_KICK)
            send_to_char("Your kick encounters nothing but thin air.\n\r", ch);
        else
            send_to_char("Your swing encounters nothing but thin air.\n\r", ch);

        return;
    }

    if (IS_NPC(victim) && MOB_FLAGGED(victim, MOB_NOBASH)) {
        if (attacktype == SKILL_KICK) {
            act("You kick $N, but only bruise yourself.", FALSE, ch, 0, victim, TO_CHAR);
            act("$n kicks $N, but only bruises $mself.", FALSE, ch, 0, victim, TO_ROOM);
        } else {
            act("You swing at $N, but only bruise yourself.", FALSE, ch, 0, victim, TO_CHAR);
            act("$n swings at $N, but only bruises $mself.", FALSE, ch, 0, victim, TO_ROOM);
        }

        return;
    }

    if (!GET_SKILL(ch, attacktype)) {
        send_to_char("Learn how to do it first!\n\r", ch);
        return;
    }

    prob = get_prob_skill(ch, victim, attacktype);
    dam = (2 + GET_PROF_LEVEL(PROF_WARRIOR, ch)) * (100 + prob) / 250;

    if (attacktype == SKILL_SWING) {
        dam *= 1.5f;

        // potential bonus damage from wild fighting
        player_spec::wild_fighting_handler wild_fighting(ch);
        dam *= wild_fighting.get_wild_swing_damage_multiplier();
    }

    {
        // The blow's scripts can remove the kicker; then it has no recovery to wait out.
        freed_watch kicker_watch(ch);
        if (prob < 0) {
            damage(ch, victim, 0, attacktype, 0);
        } else {
            // Heavy fighters kick 20% harder.
            if (utils::get_specialization(*ch) == (int)game_types::PS_HeavyFighting) {
                dam += dam / 5;
            }
            damage(ch, victim, dam, attacktype, 0);
        }

        if (kicker_watch.freed()) {
            return;
        }
    }

delay:
    const int recovery_pulses = PULSE_VIOLENCE * 4 / 3 + number(0, PULSE_VIOLENCE);
    (void)WAIT_STATE_FULL(ch, recovery_pulses, 0, 0, 59, 0, 0, 0, AFF_WAITING, TARGET_NONE);
}

ACMD(do_disengage)
{

    if (!ch->specials.fighting) {
        send_to_char("You are not fighting anybody.\n\r", ch);
        return;
    }

    if (ch->specials.fighting->specials.fighting == ch) {
        act("$E won't let you off that easy!", FALSE, ch, 0, ch->specials.fighting, TO_CHAR);
        return;
    }

    if (!WAIT_STATE_FULL(ch, PULSE_VIOLENCE * 2, 0, 2, 80, 0, 0, 0, AFF_WAITING, TARGET_NONE)) {
        return;
    }

    // The paused script the delay ran can remove the one ch fought, which ends that fight: there
    // is nobody to name.
    if (!ch->specials.fighting) {
        return;
    }

    act("$n stops fighting $N.", TRUE, ch, 0, ch->specials.fighting, TO_NOTVICT);
    act("$n stops fighting you.", TRUE, ch, 0, ch->specials.fighting, TO_VICT);
    act("You stop fighting $N.", TRUE, ch, 0, ch->specials.fighting, TO_CHAR);
    stop_fighting(ch);
}

ACMD(do_defend)
{
    if (ch->specials.fighting == nullptr) {
        send_to_char("You are not fighting anybody.\n\r", ch);
        return;
    }

    if (utils::get_specialization(*ch) != game_types::PS_Defender) {
        send_to_char("You are not the right specialization for this.\n\r", ch);
        return;
    }

    int defend_knowledge = utils::get_knowledge(*ch, SKILL_DEFEND);
    if (defend_knowledge == 0) {
        send_to_char("You don't know how to do that.\n\r", ch);
        return;
    }

    bool is_player_beorning = utils::get_race(*ch) == RACE_BEORNING;

    if (!is_player_beorning && ch->equipment[WEAR_SHIELD] == nullptr) {
        send_to_char("You need to be using a shield for this.\n\r", ch);
        return;
    }

    game_timer::skill_timer& timer = game_timer::skill_timer::instance();

    if (!timer.is_skill_allowed(*ch, SKILL_DEFEND)) {
        send_to_char("You can't use this skill yet.\r\n", ch);
        return;
    }

    if (is_player_beorning) {
        act("You hunker down bracing for impact.", FALSE, ch, nullptr, nullptr, TO_CHAR);
        act("$n hunkers down, ready for incoming blows.", FALSE, ch, nullptr, nullptr, TO_ROOM,
            FALSE);
    } else {
        act("You hunker down behind your shield.", FALSE, ch, nullptr, nullptr, TO_CHAR);
        act("$n hunkers down behind $s shield, ready for incoming blows.", FALSE, ch, nullptr,
            nullptr, TO_ROOM, FALSE);
    }

    // create affect
    affected_type af{};
    af.type = SKILL_DEFEND;
    af.duration = 2; // 2 fast update ticks -- ~6s
    af.modifier = defend_knowledge;
    af.location = APPLY_NONE;
    af.bitvector = 0;

    // apply affect
    affect_to_char(ch, &af);

    static const int DEFEND_TIMER = 12;
    timer.add_skill_timer(*ch, SKILL_DEFEND, DEFEND_TIMER);
}

// Validates Beorning race, non-shadow form, non-peace room, and learned skill for bear abilities.
// Notifies ch and returns false if any requirement fails.
bool can_bear_skill(const char_data* ch, int skill)
{
    using namespace utils;
    if (GET_RACE(ch) != RACE_BEORNING) {
        send_to_char("Unrecognized command.\r\n", ch);
        return false;
    }

    if (is_shadow(*ch)) {
        send_to_char("Hmm, perhaps you've spent to much time in the mortal lands.\r\n", ch);
        return false;
    }

    const room_data& room = world[ch->in_room];
    if (is_set(room.room_flags, (long)PEACEROOM)) {
        send_to_char(
            "A peaceful feeling overwhelms you, and you cannot bring yourself to attack.\r\n", ch);
        return false;
    }
    if (utils::get_skill(*ch, skill) == 0) {
        switch (skill) {
        case SKILL_BITE:
            send_to_char("Learn how to bite first.\r\n", ch);
            break;
        case SKILL_REND:
            send_to_char("Learn how to rend first.\r\n", ch);
            break;
        case SKILL_MAUL:
            send_to_char("Learn how to maul first.\r\n", ch);
            break;
        default:
            send_to_char("Learn how the skill first.\r\n", ch);
            break;
        }
        return false;
    }
    return true;
}

// Resolves and validates a bashed target in render's room from target (or current opponent).
// Notifies render and returns NULL if invalid.
// Bug: dereferences target->targ1 without checking target for null.
char_data* is_rend_targ_valid(char_data* render, const waiting_type* target)
{
    char_data* victim = NULL;

    if (target->targ1.type == TARGET_TEXT) {
        victim = get_char_room_vis(render, target->targ1.ptr.text->text);
    } else if (target->targ1.type == TARGET_CHAR) {
        if (char_exists(target->targ1.ch_num)) {
            victim = target->targ1.ptr.ch;
        }
    }

    if (victim == NULL) {
        if (render->specials.fighting) {
            victim = render->specials.fighting;
        } else {
            send_to_char("Rend who?\r\n", render);
            return NULL;
        }
    }

    if (render->in_room != victim->in_room) {
        send_to_char("Your victim is no longer here.\r\n", render);
        return NULL;
    }

    if (render == victim) {
        send_to_char("But your fur is so nice...\r\n", render);
        return NULL;
    }

    if (!CAN_SEE(render, victim)) {
        send_to_char("Rend who?\r\n", render);
        return NULL;
    }

    if (!IS_SET(victim->specials.affected_by, AFF_BASH)) {
        send_to_char("You can only rend victims that are bashed.\r\n", render);
        return NULL;
    }
    return victim;
}

//============================================================================
ACMD(do_rend)
{
    one_argument(argument, arg);

    if (!can_bear_skill(ch, SKILL_REND))
        return;

    char_data* victim = is_rend_targ_valid(ch, wtl);

    // Bug (latent): the victim == NULL return comes after is_target_valid() (true for null) and
    // the sanctuary block below. Today that block never runs (see the AFF_SANCTUARY note below);
    // if the sanctuary check matched, sanctuary would be stripped even on "Rend who?".
    game_rules::big_brother& bb_instance = game_rules::big_brother::instance();
    if (!bb_instance.is_target_valid(ch, victim)) {
        send_to_char("You feel the Gods looking down upon you, and protecting your target.\r\n",
            ch);
        return;
    }

    // Bug: passes bitvector AFF_SANCTUARY (128) as a spell ID to is_affected_by_spell() (128 is
    // SKILL_WINDBLAST, which never sets an affect, so this never matches and sanctuary stays).
    if (utils::is_affected_by_spell(*ch, AFF_SANCTUARY)) {
        appear(ch);
        send_to_char("You cast off your santuary!\r\n", ch);
        act("$n renouces $s sanctuary!", FALSE, ch, 0, 0, TO_ROOM);
    }

    if (victim == NULL) {
        return;
    }

    int prob = get_prob_skill(ch, victim, SKILL_REND);

    // The blow's scripts can remove the attacker; then it has no recovery to wait out.
    freed_watch attacker_watch(ch);
    if (prob < 0) {
        damage(ch, victim, 0, SKILL_REND, 0);
    } else {
        int dam = ((2 + GET_PROF_LEVEL(PROF_WARRIOR, ch)) * (100 + prob) / 250) + ((GET_WEIGHT(ch) / 3500) + ch->tmpabilities.str);
        if (utils::get_specialization(*ch) != game_types::PS_HeavyFighting) {
            if (utils::get_specialization(*ch) == game_types::PS_WildFighting) {
                dam = (int)((double)dam * 0.75);
            } else {
                dam = (int)((double)dam * 0.50);
            }
        }
        damage(ch, victim, dam, SKILL_REND, 0);
    }

    if (attacker_watch.freed()) {
        return;
    }

    const int recovery_pulses = PULSE_VIOLENCE * 4 / 3 + number(0, PULSE_VIOLENCE);
    (void)WAIT_STATE_FULL(ch, recovery_pulses, 0, 0, 59, 0, 0, 0, AFF_WAITING, TARGET_NONE);
}

// Resolves and validates a visible target in biter's room from target (or current opponent).
// Notifies biter and returns NULL if invalid.
// Bug: dereferences target->targ1 without checking target for null.
char_data* is_bite_targ_valid(char_data* biter, const waiting_type* target)
{
    char_data* victim = NULL;

    if (target->targ1.type == TARGET_TEXT) {
        victim = get_char_room_vis(biter, target->targ1.ptr.text->text);
    } else if (target->targ1.type == TARGET_CHAR) {
        if (char_exists(target->targ1.ch_num)) {
            victim = target->targ1.ptr.ch;
        }
    }

    if (victim == NULL) {
        if (biter->specials.fighting) {
            victim = biter->specials.fighting;
        } else {
            send_to_char("Bite who?\r\n", biter);
            return NULL;
        }
    }

    if (biter->in_room != victim->in_room) {
        send_to_char("Your victim is no longer here.\r\n", biter);
        return NULL;
    }

    if (biter == victim) {
        send_to_char("You bite yourself! Ouch that hurts!\r\n", biter);
        return NULL;
    }

    if (!CAN_SEE(biter, victim)) {
        send_to_char("Bite who?\r\n", biter);
        return NULL;
    }

    return victim;
}

//============================================================================
ACMD(do_bite)
{
    one_argument(argument, arg);

    if (!can_bear_skill(ch, SKILL_BITE))
        return;

    char_data* victim = is_bite_targ_valid(ch, wtl);

    // Bug (latent): the victim == NULL return comes after is_target_valid() (true for null) and
    // the sanctuary block below. Today that block never runs (see the AFF_SANCTUARY note below);
    // if the sanctuary check matched, sanctuary would be stripped even on "Bite who?".
    game_rules::big_brother& bb_instance = game_rules::big_brother::instance();
    if (!bb_instance.is_target_valid(ch, victim)) {
        send_to_char("You feel the Gods looking down upon you, and protecting your target.\r\n",
            ch);
        return;
    }

    // Bug: passes bitvector AFF_SANCTUARY (128) as a spell ID to is_affected_by_spell() (128 is
    // SKILL_WINDBLAST, which never sets an affect, so this never matches and sanctuary stays).
    if (utils::is_affected_by_spell(*ch, AFF_SANCTUARY)) {
        appear(ch);
        send_to_char("You cast off your santuary!\r\n", ch);
        act("$n renouces $s sanctuary!", FALSE, ch, 0, 0, TO_ROOM);
    }

    if (victim == NULL) {
        return;
    }

    int prob = get_prob_skill(ch, victim, SKILL_BITE);

    // The blow's scripts can remove the attacker; then it has no recovery to wait out.
    freed_watch attacker_watch(ch);
    if (prob < 0) {
        damage(ch, victim, 0, SKILL_BITE, 0);
    } else {
        int dam = ((2 + GET_PROF_LEVEL(PROF_WARRIOR, ch)) * (100 + prob) / 250) + (ch->tmpabilities.str);
        if (utils::get_specialization(*ch) != game_types::PS_HeavyFighting) {
            if (utils::get_specialization(*ch) == game_types::PS_WildFighting) {
                dam = (int)((double)dam * 0.75);
            } else {
                dam = (int)((double)dam * 0.50);
            }
        }
        damage(ch, victim, dam, SKILL_BITE, 0);
    }

    if (attacker_watch.freed()) {
        return;
    }

    const int recovery_pulses = PULSE_VIOLENCE * 4 / 3 + number(0, PULSE_VIOLENCE);
    (void)WAIT_STATE_FULL(ch, recovery_pulses, 0, 0, 59, 0, 0, 0, AFF_WAITING, TARGET_NONE);
}

// Resolves and validates a visible target in mauler's room from target (or current opponent).
// Notifies mauler and returns NULL if invalid.
// Bug: dereferences target->targ1 without checking target for null.
char_data* is_maul_targ_valid(char_data* mauler, const waiting_type* target)
{
    char_data* victim = NULL;

    if (target->targ1.type == TARGET_TEXT) {
        victim = get_char_room_vis(mauler, target->targ1.ptr.text->text);
    } else if (target->targ1.type == TARGET_CHAR) {
        if (char_exists(target->targ1.ch_num)) {
            victim = target->targ1.ptr.ch;
        }
    }

    if (victim == NULL) {
        if (mauler->specials.fighting) {
            victim = mauler->specials.fighting;
        } else {
            send_to_char("Maul who?\r\n", mauler);
            return NULL;
        }
    }

    if (mauler->in_room != victim->in_room) {
        send_to_char("Your victim is no longer here.\r\n", mauler);
        return NULL;
    }

    if (mauler == victim) {
        send_to_char("You maul yourself!  That's kind of nice...\r\n", mauler);
        return NULL;
    }

    if (CAN_SEE(mauler, victim) == false) {
        send_to_char("Maul who?\r\n", mauler);
        return NULL;
    }

    return victim;
}

// Computes the base SKILL_MAUL duration in fast-update ticks from mauler's warrior level.
int maul_calculate_duration(const char_data* mauler)
{
    int maul_duration = utils::get_prof_level(PROF_WARRIOR, *mauler) - 10;
    maul_duration = maul_duration / 2 * (SECS_PER_MUD_HOUR * 4) / PULSE_FAST_UPDATE;
    return maul_duration;
}

// Applies a -5 dodge SKILL_MAUL debuff to victim lasting maul_calculate_duration(ch) / 5 ticks.
void apply_maul_victim(char_data* victim, const char_data* ch)
{
    affected_type af{};
    af.type = SKILL_MAUL;
    af.duration = maul_calculate_duration(ch) / 5;
    af.location = APPLY_DODGE;
    af.modifier = -5;
    af.bitvector = 0;

    affect_join(victim, &af, FALSE, FALSE);
}

// Applies or stacks ch's APPLY_MAUL buff (+maul_calculate_duration/10 ticks, capped at 200).
void apply_maul_char(char_data* ch)
{
    affected_type* current_maul = affected_by_spell(ch, SKILL_MAUL);
    affected_type af{};
    af.type = SKILL_MAUL;
    af.duration = maul_calculate_duration(ch) / 10;
    af.location = APPLY_MAUL;
    af.modifier = 0;
    af.bitvector = 0;
    af.counter = 1;

    if (current_maul && current_maul->location == APPLY_MAUL) {
        if (current_maul->duration >= 200 && ((af.duration + current_maul->duration) > 200)) {
            send_to_char("Your maul buff can't stack anymore.\r\n", ch);
            return;
        }

        af.duration += current_maul->duration;
        af.duration = std::min((int)af.duration, 200);
        af.modifier = 0;
        af.counter += current_maul->counter;
    }
    affect_join(ch, &af, FALSE, FALSE);
}

ACMD(do_maul)
{
    one_argument(argument, arg);
    const int maul_cost = utils::get_specialization(*ch) == game_types::PS_Defender ? 5 : 10;

    if (can_bear_skill(ch, SKILL_MAUL) == false) {
        return;
    }

    char_data* victim = is_maul_targ_valid(ch, wtl);
    if (victim == NULL) {
        return;
    }

    game_rules::big_brother& bb_instance = game_rules::big_brother::instance();
    if (!bb_instance.is_target_valid(ch, victim)) {
        send_to_char("You feel the Gods looking down upon you, and protecting your target.\r\n",
            ch);
        return;
    }

    if (GET_MOVE(ch) < maul_cost) {
        send_to_char("You are too tired for this right now.\r\n", ch);
        return;
    }

    // Bug: passes bitvector AFF_SANCTUARY (128) as a spell ID to is_affected_by_spell() (128 is
    // SKILL_WINDBLAST, which never sets an affect, so this never matches and sanctuary stays).
    if (utils::is_affected_by_spell(*ch, AFF_SANCTUARY)) {
        appear(ch);
        send_to_char("You cast off your santuary!\r\n", ch);
        act("$n renouces $s sanctuary!", FALSE, ch, 0, 0, TO_ROOM);
    }

    int prob = get_prob_skill(ch, victim, SKILL_MAUL);

    // The blow's scripts can remove the mauler; then there is nobody to tire.
    freed_watch mauler_watch(ch);
    if (prob < 0) {
        damage(ch, victim, 0, SKILL_MAUL, 0);
    } else {
        apply_maul_victim(victim, ch);
        apply_maul_char(ch);
        damage(ch, victim, number(1, 4), SKILL_MAUL, 0);
    }

    if (mauler_watch.freed()) {
        return;
    }

    GET_MOVE(ch) -= maul_cost;
}
