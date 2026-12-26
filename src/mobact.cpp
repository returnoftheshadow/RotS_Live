/* ************************************************************************
 *   File: mobact.c                                      Part of CircleMUD *
 *  Usage: Functions for generating intelligent (?) behavior in mobiles    *
 *                                                                         *
 *  All rights reserved.  See license.doc for complete information.        *
 *                                                                         *
 *  Copyright (C) 1993 by the Trustees of the Johns Hopkins University     *
 *  CircleMUD is based on DikuMUD, Copyright (C) 1990, 1991.               *
 ************************************************************************ */

#include "platdef.h"
#include <stdio.h>
#include <stdlib.h>

#include "big_brother.h"
#include "char_utils.h"
#include "comm.h"
#include "db.h"
#include "freed_watch.h"
#include "handler.h"
#include "interpre.h"
#include "mob_walker.h"
#include "perf_monitor.h"
#include "script.h"
#include "structs.h"
#include "utils.h"

/* external structs */
extern struct char_data* character_list;
extern struct index_data* mob_index;
extern struct room_data world;
extern int top_of_world;

ACMD(do_move);
ACMD(do_get);
ACMD(do_rescue);
ACMD(do_assist);
ACMD(do_stand);
ACMD(do_hit);
ACMD(do_say);
ACMD(do_flee);
ACMD(do_wear);

SPECIAL(intelligent);

void one_mobile_activity(struct char_data*);
void* virt_program_number(int number);
int find_first_step(int, int);

void enforce_position(struct char_data*, int);
extern int top_of_mobt;

/* Race aggression as the mob turn applies it: a mob with race preferences,
 * that is not a mount, toward a character it is aggressive to by race. */
bool mob_race_aggressive_to(const char_data* mob, const char_data* victim)
{
    return mob->specials2.pref && !IS_SET(mob->specials2.act, MOB_MOUNT) && IS_AGGR_TO(mob, victim);
}

/* The AGGRESSIVE flag: any player, unless AGGRESSIVE_EVIL, _GOOD or _NEUTRAL
 * limit it to those alignments. A mount is never aggressive. */
bool mob_flag_aggressive_to(const char_data* mob, const char_data* victim)
{
    const long act = mob->specials2.act;
    if (!IS_SET(act, MOB_AGGRESSIVE) || IS_SET(act, MOB_MOUNT) || IS_NPC(victim))
        return false;
    const bool evil = IS_SET(act, MOB_AGGRESSIVE_EVIL);
    const bool good = IS_SET(act, MOB_AGGRESSIVE_GOOD);
    const bool neutral = IS_SET(act, MOB_AGGRESSIVE_NEUTRAL);
    if (!evil && !good && !neutral)
        return true;
    return (evil && IS_EVIL(victim)) || (good && IS_GOOD(victim)) || (neutral && IS_NEUTRAL(victim));
}

/* A HELPER mob that is awake and not fighting joins the fight of one mob in
 * its room. An ally whose enemy it cannot see, or whose enemy the gods
 * protect, is passed over before anything is said. True once it has said its
 * line and assisted, whatever became of the blow (sanctuary, a peace room),
 * or if a script on its line removed it or its ally. */
bool mob_helper_assist(char_data* ch)
{
    if (!AWAKE(ch) || !IS_SET(ch->specials2.act, MOB_HELPER) || ch->specials.fighting)
        return false;

    struct waiting_type wtl;
    wtl.cmd = wtl.subcmd = wtl.priority = 0;
    const room_data& room = world[ch->in_room];
    for (char_data* ally = room.people; ally; ally = ally->next_in_room) {
        // Don't assist allies that you are aggressive to.
        if (IS_AGGR_TO(ch, ally))
            continue;

        // Never assist guardians or orc followers.
        if (MOB_FLAGGED(ally, MOB_GUARDIAN) || (MOB_FLAGGED(ally, MOB_ORC_FRIEND) && MOB_FLAGGED(ally, MOB_PET)))
            continue;

        char_data* enemy = ally->specials.fighting;
        if (enemy && IS_NPC(ally) && CAN_SEE(ch, ally) && CAN_SEE(ch, enemy)
            && game_rules::big_brother::instance().is_target_valid(ch, enemy)) {
            bool assist = false;
            if (IS_AGGR_TO(ch, enemy)) {
                // Always assist against targets that you are aggressive to.
                assist = true;
            } else {
                // Assist if the ally has the same alignment as the helper, and the ally
                // is not aggressive to its enemy.
                if (GET_ALIGNMENT(ch) * GET_ALIGNMENT(ally) > 0 && !IS_AGGR_TO(ally, enemy)) {
                    assist = true;
                }
            }

            if (assist) {
                /* The line can set off hear scripts that remove either of them. */
                const int ch_number = ch->abs_number;
                const int ally_number = ally->abs_number;
                if (GET_INT_BASE(ch) >= 7) {
                    do_say(ch, "I must protect my friend!", 0, 0, 0);
                    if (!char_exists(ch_number) || !char_exists(ally_number))
                        return true;
                }
                wtl.targ1.type = TARGET_CHAR;
                wtl.targ1.ptr.ch = ally;
                wtl.targ1.ch_num = ally_number;
                wtl.cmd = CMD_ASSIST;
                do_assist(ch, "", &wtl, 0, 0);
                return true;
            }
        }
    }
    return false;
}

// Runs the periodic mobile AI tick: gives each character in character_list a 1-in-4 chance to
// take an autonomous turn (one_mobile_activity for NPCs, stored specproc for PCs) and reaps
// finished mob walkers.
void mobile_activity(void)
{
    struct char_data *ch, *next_ch;
    SPECIAL(*tmpfunc);

    for (ch = character_list; ch; ch = next_ch) {
        /* A turn can remove the character taking it (its script, a death).
         * Its own next pointer is then gone, so the one saved before the
         * turn is used; while it lives, its current one is, as always. */
        next_ch = ch->next;
        int abs_number = ch->abs_number;
        // A turn that removed the saved one too leaves nobody known to go on from: the rest wait
        // for the next pass.
        freed_watch next_watch(next_ch);
        if (!number(0, 3)) {
            if (IS_NPC(ch))
                one_mobile_activity(ch);
            else {
                tmpfunc = (SPECIAL(*))
                    virt_program_number(ch->specials.store_prog_number);
                if (tmpfunc)
                    tmpfunc(ch, ch, 0, "", SPECIAL_SELF, 0);
            }
        }

        if (char_exists(abs_number)) {
            next_ch = ch->next;
        } else if (next_watch.freed()) {
            vmudlog(NRM,
                "SYSERR: %s: the next character was freed; the rest wait for the next pass.",
                __func__);
            break;
        }
    }
    walker_remove_finished();
}

// Executes one autonomous turn for NPC ch: interrupt decay, default position enforcement,
// specproc/mudlle dispatch, helper/bodyguard/assistant/guardian actions, target switching,
// scavenging, wandering, race/flag aggression, and memory-based chasing.
void one_mobile_activity(char_data* ch)
{
    int door, found, max, tmp, is_passive;
    struct char_data *tmp_ch, *tmpch, *vict;
    struct obj_data *obj, *best_obj, *inside, *next_obj;
    struct waiting_type wtl;
    struct memory_rec* names;
    struct follow_type* tmpfol;
    SPECIAL(*tmpfunc);

    extern int no_specials;

    wtl.cmd = wtl.subcmd = wtl.priority = 0;

    if (!ch)
        return;
    if (!IS_NPC(ch))
        return;

    if ((ch->in_room < 0) || (ch->in_room > top_of_world)) {
        sprintf(buf, "mobile_act called for %s in %d.",
            GET_NAME(ch), ch->in_room);
        mudlog(buf, NRM, LEVEL_IMPL, FALSE);
        return;
    }

    /* For the negative-room warning; the room was range-checked above. */
    running_mob_guard mob_context((ch->nr >= 0 && ch->nr <= top_of_mobt) ? mob_index[ch->nr].virt : -1,
        world[ch->in_room].number);

    is_passive = 0;
    if (MOB_FLAGGED(ch, MOB_PET) && !utils::is_guardian(*ch) && ch->master && char_exists(ch->master_number)) {
        if (ch->in_room == ch->master->in_room) {
            is_passive = 1;
        }
    }

    // handle interrupts
    if (ch->specials.fighting && ch->interrupt_count > 0 && ch->interrupt_time > 0) {
        ch->interrupt_time = ch->interrupt_time - 1;
        if (ch->interrupt_time == 0) {
            ch->interrupt_count = ch->interrupt_count - 1;
            if (ch->interrupt_count > 0) {
                ch->interrupt_time = 10;
            }
        }
    }

    if (IS_MOB(ch) && ch->delay.wait_value <= 1 && !is_passive) {
        // Its own procedure, and each fight, rescue, assist or flee below, can remove the mob (a
        // riposte, a script, a death room where it fled); its turn ends there.
        freed_watch mob_watch(ch);

        /* Tamed mobs can stay in non-default positions... */
        if (!IS_AFFECTED(ch, AFF_CHARM)) {
            enforce_position(ch, ch->specials.default_pos);
        }

        /* Examine call for special procedure */
        if (IS_SET(ch->specials2.act, MOB_SPEC) && !no_specials) {
            sprintf(buf, "%s - find prog: %d, func:%d", GET_NAME(ch), ch->specials2.act, mob_index[ch->nr].func);
            mudlog_aliased_mob(buf, ch, "progdebug");
            if (!mob_index[ch->nr].func && ch->specials.store_prog_number) {
                tmpfunc = (SPECIAL(*))virt_program_number(ch->specials.store_prog_number);
                if (tmpfunc) {
                    const PerfActionScope timed_program = PerfActionScope::for_mob(running_mob_vnum, ch->specials.store_prog_number);
                    if (tmpfunc(ch, ch, 0, "", SPECIAL_SELF, 0)) {
                        return;
                    }
                }
            } else {
                if (mob_index[ch->nr].func) {
                    const PerfActionScope timed_program = PerfActionScope::for_mob(running_mob_vnum, ch->specials.store_prog_number);
                    if ((*mob_index[ch->nr].func)(ch, ch, 0, "", SPECIAL_SELF, 0)) {
                        return;
                    }
                }
            }

        } else {
            if (ch->specials.union1.prog_number) {
                if (intelligent(ch, ch, 0, "", SPECIAL_SELF, 0)) {
                    return;
                }
            }
        }

        if (mob_watch.freed()) {
            return;
        }

        // STOP here if mob is now busy (I believe this occurs when methods above return FALSE when they should be TRUE )
        // BECAUSE: other things are checking subcmd and delay time BUT subcmd gets set to 0 ABOVE!??
        if (ch->delay.wait_value && ch->delay.cmd) {
            return;
        }

        if (!ch->specials.fighting) {
            ch->interrupt_count = 0;
            ch->interrupt_time = 0;
        }

        /* mob - helper */
        const int helper_number = ch->abs_number;
        mob_helper_assist(ch);
        if (!char_exists(helper_number))
            return; /* a script on its line removed it */

        /* bodyguard - follower */
        if (AWAKE(ch) && IS_SET(ch->specials2.act, MOB_BODYGUARD) && ch->master && (ch->master->in_room == ch->in_room)) {

            if (GET_POS(ch) < POSITION_FIGHTING)
                do_stand(ch, "", 0, 0, 0);

            tmp_ch = (ch->master)->specials.fighting;
            // The rescue can remove the master's foe (the rest of the master's paused script).
            freed_watch foe_watch(tmp_ch);

            if (tmp_ch && (tmp_ch->specials.fighting == ch->master)) {
                sscanf(ch->master->player.name, "%s", buf);
                //	     printf("trying to rescue %s.\n",buf);
                wtl.targ1.type = TARGET_CHAR;
                wtl.targ1.ptr.ch = ch->master;
                wtl.targ1.ch_num = ch->master->abs_number;
                wtl.cmd = CMD_RESCUE;
                do_rescue(ch, buf, &wtl, 0, 0);
                if (mob_watch.freed()) {
                    return;
                }
            }

            if (foe_watch.freed()) {
                tmp_ch = nullptr;
            }

            if (tmp_ch && !(ch->specials.fighting)) {
                sscanf(tmp_ch->player.name, "%s", buf);
                wtl.targ1.type = TARGET_CHAR;
                wtl.targ1.ptr.ch = tmp_ch;
                wtl.targ1.ch_num = tmp_ch->abs_number;
                wtl.cmd = CMD_HIT;
                do_hit(ch, buf, &wtl, 0, 0);
                if (mob_watch.freed()) {
                    return;
                }
            }
        }

        /* bodyguard - master */
        if (AWAKE(ch) && IS_SET(ch->specials2.act, MOB_BODYGUARD) && ch->followers) {
            if (GET_POS(ch) < POSITION_FIGHTING)
                do_stand(ch, "", 0, 0, 0);

            for (tmpfol = ch->followers; tmpfol; tmpfol = tmpfol->next) {
                tmp_ch = (tmpfol->follower)->specials.fighting;
                if (tmp_ch && (tmp_ch->specials.fighting == tmpfol->follower)) {
                    sscanf(tmpfol->follower->player.name, "%s", buf);
                    wtl.targ1.type = TARGET_CHAR;
                    wtl.targ1.ptr.ch = tmpfol->follower;
                    wtl.targ1.ch_num = tmpfol->follower->abs_number;
                    wtl.cmd = CMD_RESCUE;
                    char_data* rescued = tmpfol->follower;
                    freed_watch rescued_watch(rescued);
                    do_rescue(ch, buf, &wtl, 0, 0);
                    if (mob_watch.freed()) {
                        return;
                    }

                    // The rescue can end the rescued one's following, which takes its list entry
                    // with it.
                    if (rescued_watch.freed() || !is_follower_entry(ch, tmpfol, rescued)) {
                        break;
                    }
                }
            }
        }

        /* Assistant mob.  They always assist their master if their master is fighting
         * and they are not. */
        if (AWAKE(ch) && IS_SET(ch->specials2.act, MOB_ASSISTANT) && ch->master) {
            if (ch->master->in_room == ch->in_room && ch->master->specials.fighting && ch->specials.fighting == NULL) {
                if (CAN_SEE(ch, ch->master)) {
                    if (GET_POS(ch) < POSITION_FIGHTING) {
                        do_stand(ch, "", NULL, 0, 0);
                    }

                    wtl.targ1.type = TARGET_CHAR;
                    wtl.targ1.ptr.ch = ch->master;
                    wtl.targ1.ch_num = ch->master->abs_number;
                    wtl.cmd = CMD_ASSIST;
                    do_assist(ch, "", &wtl, 0, 0);
                    if (mob_watch.freed()) {
                        return;
                    }
                }
            }
        }

        /* Guardians, special case */
        if (utils::is_guardian(*ch) && ch->master && ch->specials.fighting) {
            if (ch->master->in_room != ch->in_room) {
                do_flee(ch, "", NULL, 0, 0);
                if (mob_watch.freed()) {
                    return;
                }
            }
        }

        if (ch->specials.fighting && (GET_POS(ch) > POSITION_SITTING) && (IS_SET(ch->specials2.act, MOB_SWITCHING) || IS_SET(ch->specials2.act, MOB_SHADOW))) {
            for (tmpch = world[ch->in_room].people; tmpch;
                 tmpch = tmpch->next_in_room)
                if ((tmpch->specials.fighting == ch) && !number(0, 3) && CAN_SEE(ch, tmpch) && (tmpch != ch->specials.fighting)) {
                    ch->specials.fighting = tmpch;
                    act("$n turns to fight $N!", TRUE, ch, 0, tmpch, TO_ROOM);
                    break;
                }
        }

        if (AWAKE(ch) && !(ch->specials.fighting)) {
            if (IS_SET(ch->specials2.act, MOB_SCAVENGER)) { /* if scavenger */
                if (world[ch->in_room].contents && !number(0, 5)) {
                    room_data& scavenged_room = world[ch->in_room];
                    for (max = 1, best_obj = 0, obj = scavenged_room.contents;
                         obj; obj = obj->next_content) {
                        if (CAN_GET_OBJ(ch, obj)) {
                            if (obj->obj_flags.cost > max) {
                                best_obj = obj;
                                max = obj->obj_flags.cost;
                            } else if (GET_ITEM_TYPE(obj) == ITEM_CONTAINER) {
                                // do_wear's ON_WEAR scripts can remove the mob or disturb the
                                // room's or bag's items.
                                freed_watch container_watch(obj);
                                bool scavenging_disturbed = false;
                                for (inside = obj->contains; inside; inside = next_obj) {
                                    next_obj = inside->next_content;
                                    if (inside->obj_flags.wear_flags > 1)
                                        if (IS_CARRYING_N(ch) < CAN_CARRY_N(ch)) {
                                            obj_from_obj(inside);
                                            obj_to_char(inside, ch);
                                            act("$n gets $p from $P.",
                                                TRUE, ch, inside, obj, TO_ROOM);
                                            freed_watch next_item_watch(next_obj);
                                            freed_watch best_item_watch(best_obj);
                                            do_wear(ch, "all", 0, 0, 0);
                                            if (mob_watch.freed()) {
                                                return;
                                            }

                                            if (best_item_watch.freed()) {
                                                best_obj = nullptr;
                                            }

                                            if (container_watch.freed()
                                                || next_item_watch.freed()) {
                                                scavenging_disturbed = true;
                                                break;
                                            }

                                            if (!is_on_content_list(scavenged_room.contents, obj)
                                                || (next_obj && next_obj->in_obj != obj)) {
                                                scavenging_disturbed = true;
                                                break;
                                            }
                                        }
                                }

                                if (scavenging_disturbed) {
                                    break;
                                }
                            }
                        }
                    } /* for */

                    // A script set off above can have taken the best item out of the room.
                    if (best_obj && !is_on_content_list(scavenged_room.contents, best_obj)) {
                        best_obj = nullptr;
                    }

                    if (best_obj) {
                        obj_from_room(best_obj);
                        obj_to_char(best_obj, ch);
                        act("$n gets $p.", FALSE, ch, best_obj, 0, TO_ROOM);
                    }
                }
            } /* Scavenger */

            /* A ridden mount has no master while ridden (do_ride), but its
             * rider steers it: it never walks off on its own. */
            if (!IS_SET(ch->specials2.act, MOB_SENTINEL) && (GET_POS(ch) == POSITION_STANDING) && (!ch->master) && !IS_RIDDEN(ch) && ((door = number(0, 45)) < NUM_OF_DIRS)) {
                bool usable = exit_is_usable(ch, door);
                walker_result walked = walker_wander(ch, door, usable);
                if (walked == WALKER_GONE)
                    return; /* its ON_PATH_END script or its step removed the mob */
                if (walked == WALKER_NOT_HANDLED && usable) {
                    if (ch->specials.last_direction == door)
                        ch->specials.last_direction = -1;
                    else {
                        /* checking for STAY flags */
                        if (stay_flags_allow(ch, door)) {
                            ch->specials.last_direction = door;
                            int abs_number = ch->abs_number;
                            do_move(ch, "", 0, ++door, 0);
                            /* The step can remove the mob (a script where it arrives, a death). */
                            if (!char_exists(abs_number))
                                return;
                        }
                    }
                }
            } /* if can go */

            /* Here go Race aggressions */
            if (ch->specials2.pref) {
                for (tmp_ch = world[ch->in_room].people; tmp_ch;
                     tmp_ch = tmp_ch->next_in_room)
                    if ((ch != tmp_ch) && mob_race_aggressive_to(ch, tmp_ch) && CAN_SEE(ch, tmp_ch)) {
                        sscanf(tmp_ch->player.name, "%s", buf);
                        wtl.targ1.type = TARGET_CHAR;
                        wtl.targ1.ptr.ch = tmp_ch;
                        wtl.targ1.ch_num = tmp_ch->abs_number;
                        wtl.cmd = CMD_HIT;
                        do_hit(ch, buf, &wtl, 0, 0);
                        break;
                    }
                if (tmp_ch)
                    return; // continue;
            }

            /* Standard aggressive mobs */
            if (IS_SET(ch->specials2.act, MOB_AGGRESSIVE) && (!IS_SET(ch->specials2.act, MOB_MOUNT))) {
                found = FALSE;
                vict = 0;
                for (tmp_ch = world[ch->in_room].people; tmp_ch && !found;
                     tmp_ch = tmp_ch->next_in_room) {
                    if (!IS_NPC(tmp_ch) && CAN_SEE(ch, tmp_ch) && !PRF_FLAGGED(tmp_ch, PRF_NOHASSLE)) {
                        if (!IS_SET(ch->specials2.act, MOB_WIMPY) || !AWAKE(tmp_ch)) {
                            if (mob_flag_aggressive_to(ch, tmp_ch)) {
                                if (MOB_FLAGGED(ch, MOB_SWITCHING)) {
                                    if (!vict)
                                        vict = tmp_ch;
                                    else if (number(0, 1))
                                        vict = tmp_ch;
                                } else {
                                    vict = tmp_ch;
                                    found = TRUE;
                                }
                            }
                        }
                    }
                }
                if (vict) {
                    wtl.targ1.type = TARGET_CHAR;
                    wtl.targ1.ptr.ch = vict;
                    wtl.targ1.ch_num = vict->abs_number;
                    wtl.cmd = CMD_HIT;
                    // buf is stale here; harmless, since do_hit takes the target from wtl.targ1.
                    do_hit(ch, buf, &wtl, 0, 0);
                    if (mob_watch.freed()) {
                        return;
                    }

                    vict = 0;
                }
            } /* if aggressive */

            if ((IS_SET(ch->specials2.act, MOB_MEMORY) || IS_SET(ch->specials2.act, MOB_CHASE) || (IS_AFFECTED(ch, AFF_HUNT))) && ch->specials.memory) {
                /* we assume pets do not chase by themselves */
                if (MOB_FLAGGED(ch, MOB_PET) && (GET_POS(ch) == POSITION_FIGHTING)) {
                    do_flee(ch, "", 0, 0, 0);
                    if (mob_watch.freed()) {
                        return;
                    }
                }

                /* checking memory */
                if (!IS_SET(ch->specials2.act, MOB_SENTINEL) && (GET_POS(ch) == POSITION_STANDING)) {
                    /* chasing the victim */
                }

                vict = 0;
                for (names = ch->specials.memory; names && !vict;
                     names = names->next_on_mob) {
                    if (names->enemy && char_exists(names->enemy_number) && (names->enemy->in_room == ch->in_room) && CAN_SEE(ch, names->enemy))
                        vict = names->enemy;
                }

                if (vict) {
                    if (ch->master == vict)
                        forget(ch, vict);
                    else {
                        if (GET_INT(ch) <= 6)
                            act("$n snarls and lunges at $N!", FALSE, ch, 0, vict, TO_ROOM);
                        else
                            act("$n grins evilly and attacks $N!", FALSE, ch, 0, vict, TO_ROOM);
                        sscanf(vict->player.name, "%s", buf);
                        wtl.targ1.type = TARGET_CHAR;
                        wtl.targ1.ptr.ch = vict;
                        wtl.targ1.ch_num = vict->abs_number;
                        wtl.cmd = CMD_HIT;
                        do_hit(ch, buf, &wtl, 0, 0);
                    }
                } else if ((IS_SET(ch->specials2.act, MOB_CHASE) || IS_AFFECTED(ch, AFF_HUNT)) && !IS_RIDDEN(ch)) {
                    int modifier = 0;

                    if (IS_AFFECTED(ch, AFF_CONFUSE))
                        modifier = get_confuse_modifier(ch);

                    for (names = ch->specials.memory; names && !vict;
                         names = names->next_on_mob) {
                        if (names->enemy && char_exists(names->enemy_number) && (names->enemy->in_room != NOWHERE) && (number(0, 100) > modifier)) // confuse modifier...
                            tmp = find_first_step(ch->in_room, names->enemy->in_room);
                        else
                            tmp = BFS_NO_PATH;
                        if (tmp >= 0) { // found the way, moving there
                            do_move(ch, "", 0, tmp + 1, 0);
                            break;
                        }
                    }
                }
            } /* mob memory */
        }
    } /* If IS_MOB(ch)  */
}

/* Mob Memory Routines */
int memory_rec_counter = 0;
struct memory_rec* memory_rec_pool = 0;
struct memory_rec* memory_rec_active = 0;

// Allocates (or reuses from memory_rec_pool) a memory_rec node and links it into
// memory_rec_active.
struct memory_rec*
get_from_memory_rec_pool()
{
    struct memory_rec* afnew;

    if (memory_rec_pool) {
        afnew = memory_rec_pool;
        memory_rec_pool = afnew->next;
    } else {
        CREATE(afnew, memory_rec, 1);
        memory_rec_counter++;
    }
    afnew->next = memory_rec_active;
    memory_rec_active = afnew;

    return afnew;
}

// Unlinks oldaf from memory_rec_active and returns it to memory_rec_pool.
// Bug: dereferences tmpaf->next in the loop condition without checking tmpaf != nullptr when
// memory_rec_active is null.
void put_to_memory_rec_pool(struct memory_rec* oldaf)
{
    struct memory_rec* tmpaf;

    if (oldaf == memory_rec_active)
        memory_rec_active = oldaf->next;
    else {
        for (tmpaf = memory_rec_active; tmpaf->next; tmpaf = tmpaf->next) {
            if (tmpaf->next == oldaf) {
                tmpaf->next = oldaf->next;
                break;
            }
        }
    }
    oldaf->next = memory_rec_pool;
    oldaf->next_on_mob = 0;
    memory_rec_pool = oldaf;
}

/* make ch remember victim */
void remember(struct char_data* ch, struct char_data* victim)
{
    struct memory_rec* tmp;
    unsigned char present = FALSE;

    if (!IS_NPC(ch) || IS_NPC(victim))
        return;

    for (tmp = ch->specials.memory; tmp && !present; tmp = tmp->next_on_mob)
        if (tmp->id == GET_IDNUM(victim)) {
            present = TRUE;
            tmp->enemy = victim;
            tmp->enemy_number = victim->abs_number;
        }

    if (!present) {
        tmp = get_from_memory_rec_pool();
        tmp->next_on_mob = ch->specials.memory;
        tmp->id = GET_IDNUM(victim);
        tmp->enemy = victim;
        tmp->enemy_number = victim->abs_number;
        ch->specials.memory = tmp;
    }
}

/* make ch forget victim */
void forget(struct char_data* ch, const struct char_data* victim)
{
    struct memory_rec *curr, *prev = NULL;

    if (!(curr = ch->specials.memory))
        return;

    while (curr && curr->id != GET_IDNUM(victim)) {
        prev = curr;
        curr = curr->next_on_mob;
    }

    if (!curr)
        return; /* person wasn't there at all. */

    if (curr == ch->specials.memory)
        ch->specials.memory = curr->next_on_mob;
    else
        prev->next_on_mob = curr->next_on_mob;

    put_to_memory_rec_pool(curr);
}

/* erase ch's memory */
void clear_memory(struct char_data* ch)
{
    struct memory_rec *curr, *next;

    curr = ch->specials.memory;

    while (curr) {
        next = curr->next_on_mob;
        put_to_memory_rec_pool(curr);
        curr = next;
    }

    ch->specials.memory = NULL;
}

// Rebinds active mob memory entries matching victim's idnum to the current character pointer and
// abs_number (called from enter_game when a player logs in). Returns the number of entries
// updated.
int update_memory_list(struct char_data* victim)
{
    struct memory_rec* tmprec;
    int count;

    count = 0;
    for (tmprec = memory_rec_active; tmprec; tmprec = tmprec->next) {
        if (tmprec->id == GET_IDNUM(victim)) {
            tmprec->enemy = victim;
            tmprec->enemy_number = victim->abs_number;
            count++;
        }
    }
    return count;
}

ACMD(do_sleep);
ACMD(do_rest);
ACMD(do_sit);
ACMD(do_stand);
ACMD(do_wake);

// Moves an idle, non-fighting, conscious NPC toward new_pos (waking it first if needed).
void enforce_position(struct char_data* ch, int new_pos)
{

    if (!IS_NPC(ch))
        return;

    if (GET_POS(ch) == new_pos)
        return;
    if (GET_POS(ch) == POSITION_FIGHTING)
        return;
    if (GET_POS(ch) <= POSITION_STUNNED)
        return;

    if ((GET_POS(ch) <= POSITION_SLEEPING) && (new_pos > POSITION_SLEEPING))
        do_wake(ch, "", 0, 0, 0);

    switch (new_pos) {
    case POSITION_SLEEPING:
        do_sleep(ch, "", 0, 0, 0);
        break;

    case POSITION_RESTING:
        do_rest(ch, "", 0, 0, 0);
        break;

    case POSITION_SITTING:
        do_sit(ch, "", 0, 0, 0);
        break;

    case POSITION_STANDING:
        do_stand(ch, "", 0, 0, 0);
        break;
    }
}
