/* ************************************************************************
 *   File: act.obj1.c                                    Part of CircleMUD *
 *  Usage: object handling routines -- get/drop and container handling     *
 *                                                                         *
 *  All rights reserved.  See license.doc for complete information.        *
 *                                                                         *
 *  Copyright (C) 1993 by the Trustees of the Johns Hopkins University     *
 *  CircleMUD is based on DikuMUD, Copyright (C) 1990, 1991.               *
 ************************************************************************ */

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <memory>
#include <utility>

#include "platdef.h"

#include "rots/text_formatting/ascii.h"
#include "big_brother.h"
#include "comm.h"
#include "db.h"
#include "freed_watch.h"
#include "handler.h"
#include "interpre.h"
#include "object_text.h"
#include "script.h"
#include "spells.h"
#include "structs.h"
#include "utils.h"

/* extern variables */
extern struct room_data world;
extern struct player_index_element* player_table;
extern int top_of_p_table;
extern struct char_data* mob_proto;
extern struct obj_data* object_list;
extern struct index_data* obj_index;

// Moves obj from ch's inventory into container (or onto a keyring) if it fits within
// container->obj_flags.value[0], sending feedback and logging non-food/drink items.
void perform_put(struct char_data* ch, struct obj_data* obj,
    struct obj_data* container)
{
    /* Keys go on a keyring, everything else in. */
    const bool on = container->is_keyring();
    if (GET_OBJ_WEIGHT(container) + GET_OBJ_WEIGHT(obj) > container->obj_flags.value[0])
        act(on ? "$p won't fit on $P." : "$p won't fit in $P.", FALSE, ch, obj, container, TO_CHAR);
    else {
        obj_from_char(obj);
        obj_to_obj(obj, container);
        act(on ? "You put $p on $P." : "You put $p in $P.", FALSE, ch, obj, container, TO_CHAR);
        act(on ? "$n puts $p on $P." : "$n puts $p in $P.", TRUE, ch, obj, container, TO_ROOM);

        if ((GET_ITEM_TYPE(obj) != ITEM_FOOD) && (GET_ITEM_TYPE(obj) != ITEM_DRINKCON)) {
            snprintf(buf, MAX_STRING_LENGTH, "OBJ: %s puts %s (%d) in %s (%d)", GET_NAME(ch),
                obj->short_description,
                (obj->item_number >= 0) ? obj_index[obj->item_number].virt : -1,
                container->short_description,
                (container->item_number >= 0) ? obj_index[container->item_number].virt : -1);
            log(buf);
        }
    }
}

/* What a container takes from "put". A bag takes anything. A quiver takes
 * arrows, and "put all" stops at the first thing that is not one. A keyring
 * takes keys, and "put all" passes over everything else. */
struct put_rule {
    int only_type; /* the item type that may go in, or -1 for anything */
    const char* refusal; /* "put <thing>" names nothing that may go in */
    const char* nothing; /* nothing to put in it */
    bool passes_over; /* "put" looks only at what may go in, and "put all"
                       * skips the rest instead of stopping */
};

// Returns the put_rule describing what item types container accepts and how put/put all behave.
static put_rule put_rule_for(obj_data* container)
{
    if (container->is_keyring())
        return { ITEM_KEY, "Only keys can go on a keyring.\n\r",
            "You don't seem to have any keys to put on it.\n\r", true };
    if (container->is_quiver())
        return { ITEM_MISSILE, "Only arrows can go into a quiver.\n\r",
            "You don't seem to have anything to put in it.\n\r", false };
    return { -1, nullptr, "You don't seem to have anything to put in it.\n\r", false };
}

// Returns true if obj's item type is permitted by rule.
static bool may_go_in(const put_rule& rule, obj_data* obj)
{
    return rule.only_type < 0 || GET_ITEM_TYPE(obj) == rule.only_type;
}

/* The following put modes are supported by the code below:

        1) put <object> <container>
        2) put all.<object> <container>
        3) put all <container>

        <container> must be in inventory, on ground, or a keyring on a belt.
        all objects to be put into container must be in inventory.
*/

ACMD(do_put)
{
    char arg1[MAX_INPUT_LENGTH];
    char arg2[MAX_INPUT_LENGTH];
    struct obj_data* obj;
    struct obj_data* next_obj;
    struct obj_data* container;
    struct char_data* tmp_char;
    int obj_dotmode, cont_dotmode;

    argument_interpreter(argument, arg1, arg2);
    obj_dotmode = find_all_dots(arg1);
    cont_dotmode = find_all_dots(arg2);

    if (cont_dotmode != FIND_INDIV)
        send_to_char("You can only put things into one container at a time.\n\r", ch);
    else if (!*arg1)
        send_to_char("Put what in what?\n\r", ch);
    else if (!*arg2) {
        sprintf(buf, "What do you want to put %s in?\n\r",
            ((obj_dotmode != FIND_INDIV) ? "them" : "it"));
        send_to_char(buf, ch);
    } else {
        find_container(ch, arg2, FIND_OBJ_INV | FIND_OBJ_ROOM, &tmp_char, &container);
        if (!container) {
            sprintf(buf, "You don't see a %s here.\n\r", arg2);
            send_to_char(buf, ch);
        } else if (!container->holds_items()) {
            act("$p is not a container.", FALSE, ch, container, 0, TO_CHAR);
        } else if (GET_ITEM_TYPE(container) == ITEM_CONTAINER
            && IS_SET(container->obj_flags.value[1], CONT_CLOSED)) {
            send_to_char("You'd better open it first!\n\r", ch);
        } else {
            const put_rule rule = put_rule_for(container);
            /* "put all" and "put all.x" walk only what may go in when the
             * container passes over the rest. */
            const int walk_type = rule.passes_over ? rule.only_type : -1;
            int put_count = 0;
            if (obj_dotmode == FIND_ALL) { /* "put all <container>" case */
                /* check and make sure the guy has something first */
                if (container == ch->carrying && !ch->carrying->next_content) {
                    send_to_char(rule.nothing, ch);
                } else {
                    for (obj = ch->carrying; obj; obj = next_obj) {
                        next_obj = obj->next_content;
                        if (walk_type >= 0 && GET_ITEM_TYPE(obj) != walk_type) {
                            continue;
                        } else if (!may_go_in(rule, obj)) {
                            send_to_char(rule.refusal, ch);
                            break;
                        } else if (obj != container) {
                            put_count++;
                            perform_put(ch, obj, container);
                        }
                    }
                    if (!put_count && rule.passes_over)
                        send_to_char(rule.nothing, ch);
                }
            } else if (obj_dotmode == FIND_ALLDOT) { /* "put all.x <cont>" case */
                if (!(obj = get_obj_in_list_vis(ch, arg1, ch->carrying, 9999, walk_type))) {
                    if (rule.passes_over) {
                        send_to_char(rule.nothing, ch);
                    } else {
                        sprintf(buf, "You don't seem to have any %ss.\n\r", arg1);
                        send_to_char(buf, ch);
                    }
                } else
                    while (obj) {
                        next_obj = get_obj_in_list_vis(ch, arg1, obj->next_content, 9999, walk_type);
                        if (!may_go_in(rule, obj)) {
                            send_to_char(rule.refusal, ch);
                            break;
                        } else if (obj != container) {
                            perform_put(ch, obj, container);
                        }
                        obj = next_obj;
                    }
            } else { /* "put <thing> <container>" case */
                /* A keyring looks among keys first; name something else and
                 * it refuses it. Bags and quivers take the newest match. */
                obj = get_obj_in_list_vis(ch, arg1, ch->carrying, 9999, walk_type);
                if (!obj && walk_type >= 0)
                    obj = get_obj_in_list_vis(ch, arg1, ch->carrying, 9999);
                if (!obj) {
                    sprintf(buf, "You aren't carrying %s %s.\n\r", AN(arg1), arg1);
                    send_to_char(buf, ch);
                } else if (obj == container) {
                    send_to_char("You attempt to fold it into itself, but fail.\n\r", ch);
                } else if (!may_go_in(rule, obj)) {
                    send_to_char(rule.refusal, ch);
                } else {
                    perform_put(ch, obj, container);
                }
            }
        }
    }
}

// Checks item count, carry weight, and ITEM_TAKE for character picking up item.
// Sends a reason and returns 0 if disallowed; returns 1 otherwise.
int can_take_obj(const char_data* character, const obj_data* item)
{
    if (IS_CARRYING_N(character) >= CAN_CARRY_N(character)) {
        sprintf(buf, "%s: You can't carry that many items.\n\r", OBJS(item, character));
        send_to_char(buf, character);
        return 0;
    } else if ((IS_CARRYING_W(character) + GET_OBJ_WEIGHT(item)) > CAN_CARRY_W(character)) {
        sprintf(buf, "%s: You can't carry that much weight.\n\r", OBJS(item, character));
        send_to_char(buf, character);
        return 0;
    } else if (!(CAN_WEAR(item, ITEM_TAKE))) {
        sprintf(buf, "%s: You can't take that!\n\r", OBJS(item, character));
        send_to_char(buf, character);
        return 0;
    }

    return 1;
}

// Converts a picked-up positive-value ITEM_MONEY object into GET_GOLD(ch) and extracts it.
void get_check_money(struct char_data* ch, struct obj_data* obj)
{
    if ((GET_ITEM_TYPE(obj) == ITEM_MONEY) && (obj->obj_flags.value[0] > 0)) {
        obj_from_char(obj);
        if (obj->obj_flags.value[0] > 1) {
            sprintf(buf, "There were %s.\n\r",
                money_message(obj->obj_flags.value[0], 1));
            send_to_char(buf, ch);
        }
        GET_GOLD(ch) += obj->obj_flags.value[0];
        extract_obj(obj);
    }
}

// Returns true if container is a non-null corpse container (ITEM_CONTAINER with value[3] == 1).
bool is_corpse(const obj_data* container)
{
    return container && container->obj_flags.type_flag == ITEM_CONTAINER && container->obj_flags.value[3] == 1;
}

/* Returns false when the character's hands are full, so a caller taking
 * several items stops after the one message. */
bool perform_get_from_container(char_data* character, obj_data* item, obj_data* container, int mode)
{
    if (mode == FIND_OBJ_INV || can_take_obj(character, item)) {
        // Enforce Big Brother loot protection if the container is a corpse.
        if (is_corpse(container)) {
            game_rules::big_brother& bb_instance = game_rules::big_brother::instance();
            if (!bb_instance.on_loot_item(character, container, item)) {
                send_to_char("That corpse has been looted enough.\r\n", character);
                return true;
            }
        }

        if (IS_CARRYING_N(character) >= CAN_CARRY_N(character)) {
            sprintf(buf, "%s: You can't hold any more items.\n\r", OBJS(item, character));
            send_to_char(buf, character);
            return false;
        } else {
            obj_from_obj(item);
            obj_to_char(item, character);
            act("You get $p from $P.", FALSE, character, item, container, TO_CHAR);
            act("$n gets $p from $P.", TRUE, character, item, container, TO_ROOM);

            if (item->touched == 1 && ((GET_ITEM_TYPE(item) != ITEM_FOOD) && (GET_ITEM_TYPE(item) != ITEM_DRINKCON))) {
                snprintf(buf, MAX_STRING_LENGTH, "OBJ: %s gets %s (%d) from %s (%d)", GET_NAME(character),
                    item->short_description,
                    (item->item_number >= 0) ? obj_index[item->item_number].virt : -1,
                    container->short_description,
                    (container->item_number >= 0) ? obj_index[container->item_number].virt : -1);
                log(buf);
            }

            if (!IS_NPC(character)) {
                item->touched = 1;
            }

            get_check_money(character, item);
        }
    }
    return true;
}

// Gets one item, all.<name>, or all items matching arg from cont into ch's inventory.
// mode is FIND_OBJ_INV (already carried weight) or FIND_OBJ_ROOM.
void get_from_container(struct char_data* ch, struct obj_data* cont, const char* arg, int mode)
{
    struct obj_data *obj, *next_obj;
    int obj_dotmode, found = 0;

    // find_all_dots is destructive on arg, so make a copy of arg and use that.
    char arg_copy[MAX_INPUT_LENGTH];
    strcpy(arg_copy, arg);
    obj_dotmode = find_all_dots(arg_copy);

    if (cont->obj_flags.type_flag == ITEM_CONTAINER && IS_SET(cont->obj_flags.value[1], CONT_CLOSED)) {
        act("The $p is closed.", FALSE, ch, cont, 0, TO_CHAR);
    }

    else if (obj_dotmode == FIND_ALL) {
        // History: history/act_obj1.md#get-from-container-corpse-looting
        for (obj = cont->contains; obj; obj = next_obj) {
            next_obj = obj->next_content;
            found = 1;
            if (!perform_get_from_container(ch, obj, cont, mode))
                break;
        }
        if (!found) {
            act("$p seems to be empty.", FALSE, ch, cont, 0, TO_CHAR);
        }
    } else if (obj_dotmode == FIND_ALLDOT) {
        if (!*arg_copy) {
            send_to_char("Get all of what?\n\r", ch);
            return;
        }

        obj = get_obj_in_list(arg_copy, cont->contains);
        while (obj) {
            next_obj = get_obj_in_list_vis(ch, arg_copy, obj->next_content, 9999);
            if (CAN_SEE_OBJ(ch, obj)) {
                found = 1;
                if (!perform_get_from_container(ch, obj, cont, mode))
                    break;
            }
            obj = next_obj;
        }

        if (!found) {
            sprintf(buf, "You can't find any %ss in $p.", arg_copy);
            act(buf, FALSE, ch, cont, 0, TO_CHAR);
        }
    } else {
        if (!(obj = get_obj_in_list(arg_copy, cont->contains))) {
            sprintf(buf, "There doesn't seem to be %s %s in $p.", AN(arg_copy), arg_copy);
            act(buf, FALSE, ch, cont, 0, TO_CHAR);
        } else {
            perform_get_from_container(ch, obj, cont, mode);
        }
    }
}

/* "get <x> all.<name>": the belt keyrings named name, after do_get has
 * searched the inventory and the room. Their weight is already carried.
 * Plain "get <x> all" leaves worn things alone, as it always has. Returns
 * whether any belt keyring was searched. */
static int get_from_belt_keyrings(char_data* ch, char* arg, const char* name)
{
    int found = 0;
    for (int slot = WEAR_BELT_1; slot <= WEAR_BELT_3; slot++) {
        obj_data* ring = belt_keyring(ch, slot, name);
        if (ring) {
            found = 1;
            get_from_container(ch, ring, arg, FIND_OBJ_INV);
        }
    }
    return found;
}

// Picks up item from character's room after corpse-protection and can_take_obj() checks,
// logging touched non-food/drink items and converting money. Returns 1 on success, 0 on failure.
int perform_get_from_room(char_data* character, obj_data* item)
{
    // Player corpses have negative values on their ID.
    if (is_corpse(item) && item->obj_flags.value[2] < 0) {
        // Corpses can be moved if the player died to a mob, but not if the player
        // died to another player.
        game_rules::big_brother& bb_instance = game_rules::big_brother::instance();
        if (bb_instance.is_corpse_protected(character, item)) {
            send_to_char("You should leave the dead where they lay...", character);
            return 0;
        }
    }

    if (can_take_obj(character, item)) {
        obj_from_room(item);
        obj_to_char(item, character);
        act("You get $p.", FALSE, character, item, 0, TO_CHAR);
        act("$n gets $p.", TRUE, character, item, 0, TO_ROOM);
        if (item->touched == 1 && ((GET_ITEM_TYPE(item) != ITEM_FOOD)) && (GET_ITEM_TYPE(item) != ITEM_DRINKCON)) {
            snprintf(buf, MAX_STRING_LENGTH, "OBJ: %s gets %s (%d) at %s (%d)", GET_NAME(character),
                item->short_description,
                (item->item_number >= 0) ? obj_index[item->item_number].virt : -1,
                world[character->in_room].name, world[character->in_room].number);
            log(buf);
        }
        if (!IS_NPC(character)) {
            item->touched = 1;
        }
        get_check_money(character, item);
        return 1;
    }

    return 0;
}

// Picks up one item, all.<name>, or all visible items matching arg from ch's room.
// Mutates arg in place via find_all_dots().
void get_from_room(struct char_data* ch, char* arg)
{
    struct obj_data *obj, *next_obj;
    int dotmode, found = 0;

    dotmode = find_all_dots(arg);

    if (dotmode == FIND_ALL) {
        for (obj = world[ch->in_room].contents; obj; obj = next_obj) {
            next_obj = obj->next_content;
            if (CAN_SEE_OBJ(ch, obj)) {
                found = 1;
                perform_get_from_room(ch, obj);
            }
        }
        if (!found)
            send_to_char("There doesn't seem to be anything here.\n\r", ch);
    } else if (dotmode == FIND_ALLDOT) {
        if (!*arg) {
            send_to_char("Get all of what?\n\r", ch);
            return;
        }
        if (!(obj = get_obj_in_list_vis(ch, arg, world[ch->in_room].contents, 9999))) {
            sprintf(buf, "You don't see any %ss here.\n\r", arg);
            send_to_char(buf, ch);
        } else
            while (obj) {
                next_obj = get_obj_in_list_vis(ch, arg, obj->next_content, 9999);
                perform_get_from_room(ch, obj);
                obj = next_obj;
            }
    } else {
        if (!(obj = get_obj_in_list_vis(ch, arg, world[ch->in_room].contents, 9999))) {
            sprintf(buf, "You don't see %s %s here.\n\r", AN(arg), arg);
            send_to_char(buf, ch);
        } else
            perform_get_from_room(ch, obj);
    }
}

ACMD(do_get)
{
    char arg1[MAX_INPUT_LENGTH];
    char arg2[MAX_INPUT_LENGTH];

    int cont_dotmode, found = 0, mode;
    struct obj_data *cont, *next_cont;
    struct char_data* tmp_char;

    if (IS_CARRYING_N(ch) >= CAN_CARRY_N(ch))
        send_to_char("Your hands are already full!\n\r", ch);
    else {
        argument_interpreter(argument, arg1, arg2);
        if (!*arg1)
            send_to_char("Get what?\n\r", ch);
        else {
            if (!*arg2)
                get_from_room(ch, arg1);
            else {
                cont_dotmode = find_all_dots(arg2);
                if (cont_dotmode == FIND_ALL) { /* use all in inv. and on ground */
                    for (cont = ch->carrying; cont; cont = cont->next_content)
                        if (cont->holds_items()) {
                            found = 1;
                            get_from_container(ch, cont, arg1, FIND_OBJ_INV);
                        }
                    for (cont = world[ch->in_room].contents; cont; cont = cont->next_content)
                        if (CAN_SEE_OBJ(ch, cont) && cont->holds_items()) {
                            found = 1;
                            get_from_container(ch, cont, arg1, FIND_OBJ_ROOM);
                        }
                    if (!found)
                        send_to_char("You can't seem to find any containers.\n\r", ch);
                } else if (cont_dotmode == FIND_ALLDOT) {
                    if (!*arg2) {
                        send_to_char("Get from all of what?\n\r", ch);
                        return;
                    }
                    //   cont = get_obj_in_list_vis(ch, arg2, ch->carrying,9999);
                    cont = get_obj_in_list(arg2, ch->carrying);
                    while (cont) {
                        found = 1;
                        next_cont = get_obj_in_list_vis(ch, arg2, cont->next_content, 9999);
                        if (!cont->holds_items())
                            act("$p is not a container.", FALSE, ch, cont, 0, TO_CHAR);
                        else
                            get_from_container(ch, cont, arg1, FIND_OBJ_INV);
                        cont = next_cont;
                    }
                    cont = get_obj_in_list_vis(ch, arg2, world[ch->in_room].contents, 9999);
                    while (cont) {
                        found = 1;
                        next_cont = get_obj_in_list_vis(ch, arg2, cont->next_content, 9999);
                        if (!cont->holds_items())
                            act("$p is not a container.", FALSE, ch, cont, 0, TO_CHAR);
                        else
                            get_from_container(ch, cont, arg1, FIND_OBJ_ROOM);
                        cont = next_cont;
                    }
                    if (get_from_belt_keyrings(ch, arg1, arg2))
                        found = 1;
                    if (!found) {
                        sprintf(buf, "You can't seem to find any %ss here.\n\r", arg2);
                        send_to_char(buf, ch);
                    }
                } else { /* get <items> <container> (no all or all.x) */
                    /* A belt keyring's weight is already carried. */
                    mode = find_container(ch, arg2, FIND_OBJ_INV | FIND_OBJ_ROOM, &tmp_char, &cont);
                    if (mode == FIND_OBJ_BELT_KEYRING)
                        mode = FIND_OBJ_INV;
                    if (!cont) {
                        sprintf(buf, "You don't have %s %s.\n\r", AN(arg2), arg2);
                        send_to_char(buf, ch);
                    } else if (!cont->holds_items())
                        act("$p is not a container.", FALSE, ch, cont, 0, TO_CHAR);
                    else
                        get_from_container(ch, cont, arg1, mode);
                }
            }
        }
    }
}

// Drops amount copper from ch as a money object in ch->in_room and logs it (RDR is unused).
void perform_drop_gold(struct char_data* ch, int amount, sh_int RDR)
{
    struct obj_data* obj;

    if (amount <= 0)
        send_to_char("Heh heh heh.. we are jolly funny today, eh?\n\r", ch);
    else if (GET_GOLD(ch) < amount)
        send_to_char("You don't have that many coins!\n\r", ch);
    else {
        obj = create_money(amount);
        send_to_char("You drop some money.\n\r", ch);
        act("$n drops some money.", FALSE, ch, 0, 0, TO_ROOM);
        obj_to_room(obj, ch->in_room);
        GET_GOLD(ch) -= amount;
        snprintf(buf, MAX_STRING_LENGTH, "OBJ: %s drops %d coins", GET_NAME(ch),
            amount);
        log(buf);
    }
}

// Drops obj from ch into ch->in_room unless ITEM_NODROP, logs non-food/drink items, and sets
// its decay timer to 60 (RDR is unused; always returns 0).
int perform_drop(struct char_data* ch, struct obj_data* obj, sh_int RDR)
{
    if (IS_SET(obj->obj_flags.extra_flags, ITEM_NODROP)) {
        sprintf(buf, "You can't drop %s, it must be cursed!\n\r", OBJS(obj, ch));
        send_to_char(buf, ch);
        return 0;
    }

    sprintf(buf, "You drop %s.\n\r", OBJS(obj, ch));
    send_to_char(buf, ch);
    sprintf(buf, "$n drops $p.");
    act(buf, TRUE, ch, obj, 0, TO_ROOM);

    obj_from_char(obj);

    if ((GET_ITEM_TYPE(obj) != ITEM_FOOD) && (GET_ITEM_TYPE(obj) != ITEM_DRINKCON)) {
        snprintf(buf, MAX_STRING_LENGTH, "OBJ: %s drops %s (%d) at %s (%d)", GET_NAME(ch),
            obj->short_description,
            (obj->item_number >= 0) ? obj_index[obj->item_number].virt : -1,
            world[ch->in_room].name, world[ch->in_room].number);
        log(buf);
    }

    obj_to_room(obj, ch->in_room);
    obj->obj_flags.timer = 60;

    return 0;
}

ACMD(do_drop)
{
    struct obj_data *obj, *next_obj;
    sh_int RDR = 0;
    int dotmode, amount = 0;

    argument = one_argument(argument, arg);
    while (*argument && *argument <= ' ')
        argument++;
    if (!*arg) {
        sprintf(buf, "What do you want to drop?\n\r");
        send_to_char(buf, ch);
        return;
    } else if (is_number(arg)) {
        amount = atoi(arg);
        if (!strcmp("gold", argument)) {
            perform_drop_gold(ch, amount * COPP_IN_GOLD, RDR);
            amount = -1;
        } else if (!strcmp("silver", argument)) {
            perform_drop_gold(ch, amount * COPP_IN_SILV, RDR);
            amount = -1;
        } else if (!strcmp("copper", argument)) {
            perform_drop_gold(ch, amount, RDR);
            amount = -1;
        }

    } else {
        dotmode = find_all_dots(arg);

        if (dotmode == FIND_ALL) {
            if (!ch->carrying)
                send_to_char("You don't seem to be carrying anything.\n\r", ch);
            else
                for (obj = ch->carrying; obj; obj = next_obj) {
                    next_obj = obj->next_content;
                    amount += perform_drop(ch, obj, RDR);
                }
        } else if (dotmode == FIND_ALLDOT) {
            if (!*arg) {
                sprintf(buf, "What do you want to drop all of?\n\r");
                send_to_char(buf, ch);
                return;
            }
            if (!(obj = get_obj_in_list(arg, ch->carrying))) {
                sprintf(buf, "You don't seem to have any %ss.\n\r", arg);
                send_to_char(buf, ch);
            }
            while (obj) {
                next_obj = get_obj_in_list(arg, obj->next_content);
                amount += perform_drop(ch, obj, RDR);
                obj = next_obj;
            }
        } else {
            if (!(obj = get_obj_in_list(arg, ch->carrying))) {
                sprintf(buf, "You don't seem to have %s %s.\n\r", AN(arg), arg);
                send_to_char(buf, ch);
            } else
                amount += perform_drop(ch, obj, RDR);
        }
    }
}

// Transfers obj from ch to vict after ownership, ITEM_NODROP, and carry-limit checks, logs
// non-food/drink items, and fires ON_RECEIVE on vict.
void perform_give(struct char_data* ch, struct char_data* vict,
    struct obj_data* obj)
{
    /* A script set off while giving everything can move the next item away (to the floor, or to
     * someone else): ch has nothing of it to give. */
    if (obj->carried_by != ch) {
        return;
    }

    if (IS_SET(obj->obj_flags.extra_flags, ITEM_NODROP)) {
        act("You can't let go of $p!!  Yeech!", FALSE, ch, obj, 0, TO_CHAR);
        return;
    }

    if (IS_CARRYING_N(vict) >= CAN_CARRY_N(vict)) {
        act("$N seems to have $S hands full.", FALSE, ch, 0, vict, TO_CHAR);
        return;
    }

    if (GET_OBJ_WEIGHT(obj) + IS_CARRYING_W(vict) > CAN_CARRY_W(vict)) {
        act("$E can't carry that much weight.", FALSE, ch, 0, vict, TO_CHAR);
        return;
    }

    obj_from_char(obj);
    obj_to_char(obj, vict);
    act("You give $p to $N.", FALSE, ch, obj, vict, TO_CHAR);
    act("$n gives you $p.", FALSE, ch, obj, vict, TO_VICT);
    act("$n gives $p to $N.", TRUE, ch, obj, vict, TO_NOTVICT);

    if ((GET_ITEM_TYPE(obj) != ITEM_FOOD) && (GET_ITEM_TYPE(obj) != ITEM_DRINKCON)) {
        snprintf(buf, MAX_STRING_LENGTH, "OBJ: %s gives %s (%d) to %s", GET_NAME(ch),
            obj->short_description,
            (obj->item_number >= 0) ? obj_index[obj->item_number].virt : -1,
            GET_NAME(vict));
        log(buf);
    }

    call_trigger(ON_RECEIVE, vict, ch, obj);
}

/* utility function for give */
struct char_data* give_find_vict(struct char_data* ch, char* arg1)
{
    struct char_data* vict;
    char arg2[MAX_INPUT_LENGTH];

    strcpy(buf, arg1);
    argument_interpreter(buf, arg1, arg2);
    if (!*arg1) {
        send_to_char("Give what to who?\n\r", ch);
        return 0;
    } else if (!*arg2) {
        send_to_char("To who?\n\r", ch);
        return 0;
    } else if (!(vict = get_char_room_vis(ch, arg2))) {
        send_to_char("No-one by that name here.\n\r", ch);
        return 0;
    } else if (vict == ch) {
        send_to_char("What's the point of that?\n\r", ch);
        return 0;
    } else
        return vict;
}

// Transfers amount copper from ch to vict, notifies room participants, and logs the transfer.
void perform_give_gold(struct char_data* ch, struct char_data* vict,
    int amount)
{
    if (amount <= 0) {
        send_to_char("Heh heh heh ... we are jolly funny today, eh?\n\r", ch);
        return;
    }

    if (GET_GOLD(ch) < amount) {
        send_to_char("You haven't got that many coins!\n\r", ch);
        return;
    }

    send_to_char("Ok.\n\r", ch);
    sprintf(buf, "%s gives you %s.\n\r", PERS(ch, vict, TRUE, FALSE),
        money_message(amount, 1));
    send_to_char(buf, vict);
    sprintf(buf, "You give %s to %s.\n\r", money_message(amount, 1),
        PERS(vict, ch, FALSE, FALSE));
    send_to_char(buf, ch);
    act("$n gives some money to $N.", TRUE, ch, 0, vict, TO_NOTVICT);

    GET_GOLD(ch) -= amount;
    GET_GOLD(vict) += amount;

    snprintf(buf, MAX_STRING_LENGTH, "OBJ: %s gives %d coins to %s", GET_NAME(ch),
        amount, GET_NAME(vict));
    log(buf);
}

ACMD(do_give)
{
    char arg1[MAX_INPUT_LENGTH];
    char arg2[MAX_INPUT_LENGTH];
    char* original_argument = 0;
    char* temp_arg = 0;
    int amount, dotmode, coinflag;
    struct char_data* vict;
    struct obj_data *obj, *next_obj;

    half_chop(argument, arg1, arg2);

    if (!*arg1)
        send_to_char("Give what to who?\n\r", ch);
    else if (is_number(arg1)) {
        amount = atoi(arg1);
        if (!(vict = give_find_vict(ch, arg2)))
            return;

        coinflag = 1;

        if (!strncmp("silver", arg2, strlen(arg2)))
            amount *= COPP_IN_SILV;
        else if (!strncmp("gold", arg2, strlen(arg2)))
            amount *= COPP_IN_GOLD;
        // Bug: uses `&&` on "copper" and "coins" to clear coinflag, so non-coin items (e.g.
        // `give 5 sword bob`) leave coinflag == 1 and give copper, while "c"/"co" clear coinflag.
        else if (!strncmp("copper", arg2, strlen(arg2)) && !strncmp("coins", arg2, strlen(arg2)))
            coinflag = 0;

        if (coinflag)
            perform_give_gold(ch, vict, amount);
        else {
            /* code to give multiple items.  anyone want to write it? -je */
            sprintf(arg2, "You don't seem to have a %s.\n\r", arg1);
            send_to_char(arg2, ch);
            return;
        }
    } else {
        /* Owns the copy, so every way out of give frees it. */
        std::unique_ptr<char, void (*)(void*)> original_argument_owner(strdup(argument), free);
        original_argument = original_argument_owner.get();
        if (!(vict = give_find_vict(ch, argument)))
            return;
        dotmode = find_all_dots(argument);
        if (dotmode == FIND_ALL) {
            if (!ch->carrying)
                send_to_char("You don't seem to be holding anything.\n\r", ch);
            else {
                freed_watch giver_watch(ch);
                freed_watch receiver_watch(vict);
                for (obj = ch->carrying; obj; obj = next_obj) {
                    next_obj = obj->next_content;
                    freed_watch next_item_watch(next_obj);
                    perform_give(ch, vict, obj);
                    /* The receiver's ON_RECEIVE script can remove either of them, or destroy
                     * the item to be given next or move it away from the giver; any of those
                     * ends the giving. */
                    if (giver_watch.freed() || receiver_watch.freed()) {
                        break;
                    }
                    if (next_item_watch.freed()) {
                        break;
                    }
                    if (next_obj && next_obj->carried_by != ch) {
                        break;
                    }
                }
            }
        } else if (dotmode == FIND_ALLDOT) {
            if (!*argument) {
                send_to_char("All of what?\n\r", ch);
                return;
            }
            if (!(obj = get_obj_in_list_vis(ch, argument, ch->carrying, 9999))) {
                sprintf(buf, "You don't seem to have any %ss.\n\r", argument);
                send_to_char(buf, ch);
            } else {
                freed_watch giver_watch(ch);
                while (obj && vict) {
                    next_obj = get_obj_in_list_vis(ch, argument, obj->next_content, 9999);
                    freed_watch next_item_watch(next_obj);
                    perform_give(ch, vict, obj);
                    /* As for give all; the receiver is looked up again below. */
                    if (giver_watch.freed()) {
                        break;
                    }
                    if (next_item_watch.freed() || (next_obj && next_obj->carried_by != ch)) {
                        next_obj = nullptr;
                    }
                    obj = next_obj;
                    /* This because of poor design - losing orignal arguments
                  in give_find_vict etc.  Needs to be rewritten.
               */
                    if (temp_arg)
                        RELEASE(temp_arg);
                    temp_arg = str_dup(original_argument);
                    vict = give_find_vict(ch, temp_arg); // What if the vict is destroyed by the 1st object?? This line added to check for this...
                }
            }
        } else {
            if (!(obj = get_obj_in_list_vis(ch, argument, ch->carrying, 9999))) {
                sprintf(buf, "You don't seem to have %s %s.\n\r", AN(argument), argument);
                send_to_char(buf, ch);
            } else
                perform_give(ch, vict, obj);
        }
        if (temp_arg)
            RELEASE(temp_arg);
    }
}

int weapon_hit_type(int);
struct obj_data* load_scalp(int);

/* Gives `object` a text of its own with `room_line` as its line in a room; the text it showed,
 * which its prototype and other copies may share, is left to them. */
static void set_room_line(obj_data& object, const char* room_line)
{
    object_text::fields text = object_text_fields_of(object);
    text.description = room_line;
    object.set_text(create_object_text(std::move(text)));
}

ACMD(do_butcher)
{
    int trophy_num, chance, no_tool, w_type = 0;
    struct obj_data *obj, *trophy, *tool;

    while (*argument && (*argument <= ' '))
        argument++;

    if (!*argument) {
        obj = get_obj_in_list_vis(ch, "corpse", world[ch->in_room].contents, 9999);
        if (!obj) {
            send_to_char("You see no corpse here.\n\r", ch);
            return;
        }
    } else {
        obj = get_obj_in_list_vis(ch, argument, world[ch->in_room].contents, 9999);
        if (!obj) {
            if (subcmd == SCMD_BUTCHER)
                send_to_char("What do you want to butcher?\n\r", ch);
            if (subcmd == SCMD_SCALP)
                send_to_char("What do you want to behead?\n\r", ch);
            return;
        }
    }
    if ((obj->obj_flags.type_flag != ITEM_CONTAINER) || (obj->obj_flags.value[3] != 1)) {
        if (subcmd == SCMD_BUTCHER)
            send_to_char("You can't butcher this.\n\r", ch);
        if (subcmd == SCMD_SCALP)
            send_to_char("You can't behead this.\n\r", ch);
        return;
    }

    if (subcmd == SCMD_BUTCHER) {
        if (obj->obj_flags.butcher_item == 0) {
            send_to_char("There is nothing of value on it.\n\r", ch);
            return;
        }
        if (obj->obj_flags.butcher_item == -1) {
            send_to_char("It has already been butchered.\n\r", ch);
            return;
        }

        tool = ch->equipment[WIELD];

        if (tool) {
            w_type = weapon_hit_type(tool->obj_flags.value[3]);
            if ((tool->obj_flags.type_flag != ITEM_WEAPON) || ((w_type != TYPE_SLASH) && (w_type != TYPE_PIERCE)))
                tool = 0;
        }
        if (!tool) {
            if (GET_RACE(ch) == RACE_BEORNING) {
                chance = 50 + (GET_PROF_LEVEL(PROF_RANGER, ch) + 2);
            } else {
                chance = 0;
                no_tool = 1;
            }
        } else {
            no_tool = 0;
            chance = 20 - tool->obj_flags.value[2] * 3 + (GET_PROF_LEVEL(PROF_RANGER, ch) + 2) * 20 / (obj->obj_flags.level + 1);

            if (w_type == TYPE_PIERCE) /* bonus for piercers */
                chance += 10;
            if (tool->obj_flags.value[2] == 0) /* bonus for 0 bulk */
                chance += 5;
        }

        trophy_num = real_object(obj->obj_flags.butcher_item);
        if ((trophy_num < 0) || !(trophy = read_object(trophy_num, REAL))) {
            send_to_char("You could not get anything of value from it.\n\r", ch);
            return;
        }

        /* it's easier to butcher food */
        if (!no_tool && trophy->obj_flags.type_flag == ITEM_FOOD)
            chance = 50 + chance / 2;

        if (number(1, 100) > chance) {
            act("You fumble and waste $P.", FALSE, ch, trophy, obj, TO_CHAR);
            act("$n tries to butcher $P but only spoils it.",
                TRUE, ch, trophy, obj, TO_ROOM);
            extract_obj(trophy);
        } else {
            act("You cut $p from $P.", FALSE, ch, trophy, obj, TO_CHAR);
            act("$n cuts $p from $P.", TRUE, ch, trophy, obj, TO_ROOM);
            obj_to_char(trophy, ch);
        }
        obj->obj_flags.butcher_item = -1;
    }

    if (subcmd == SCMD_SCALP) {
        tool = ch->equipment[WIELD];
        if (tool) {
            w_type = weapon_hit_type(tool->obj_flags.value[3]);
            if ((tool->obj_flags.type_flag != ITEM_WEAPON) || ((w_type != TYPE_SLASH) && (w_type != TYPE_BLUDGEON) && (w_type != TYPE_FLAIL) && (w_type != TYPE_CRUSH) && (w_type != TYPE_SMITE) && (w_type != TYPE_CLEAVE)))
                tool = 0;
        }

        if (!obj->obj_flags.value[4]) {
            send_to_char("It was beheaded already.\n\r", ch);
            return;
        }

        if (!tool) {
            send_to_char("You need a slashing or cleaving weapon to do that.\n\r",
                ch);
            return;
        }

        if ((w_type == TYPE_BLUDGEON) || (w_type == TYPE_FLAIL) || (w_type == TYPE_SMITE) || (w_type == TYPE_CRUSH)) {
            act("With a powerful swing of $p, $n destroys the head of "
                "$P completely.",
                TRUE, ch, tool, obj, TO_ROOM);
            act("With a powerful swing of $p, you destroy the head of "
                "$P completely.",
                TRUE, ch, tool, obj, TO_CHAR);
            trophy = 0;
            obj->obj_flags.value[4] = 0;
            /* The corpse's line, its full stop dropped. */
            const int kept_length = static_cast<int>(strlen(obj->description)) - 1;
            sprintf(buf2, "%.*s, its head a bloody mess.", kept_length, obj->description);
            set_room_line(*obj, buf2);
        } else {
            if (obj->obj_flags.value[4] == 0) {
                send_to_char("It was beheaded already.\n\r", ch);
                return;
            }
            trophy = load_scalp(obj->obj_flags.value[4]);
            obj->obj_flags.value[4] = 0;

            if (!trophy) {
                send_to_char("It has no head to get.\n\r", ch);
                return;
            }
            const int kept_length = static_cast<int>(strlen(obj->description)) - 1;
            sprintf(buf2, "%.*s, its head missing.", kept_length, obj->description);
            set_room_line(*obj, buf2);
        }

        if (trophy) {
            act("You behead $P.", FALSE, ch, trophy, obj, TO_CHAR);
            act("$n beheads $P.", TRUE, ch, trophy, obj, TO_ROOM);
            obj_to_char(trophy, ch);
        }
    }
}

/* scalping is changed to beheading, but all the names remain as is */

int generic_scalp = 1122;

// Allocates and registers a severed-head object for mob vnum (number > 0) or player id (-number
// when number < 0), falling back to an old skull if missing. Returns nullptr for 0 or bodytype 0.
obj_data* load_scalp(int number)
{
    int tmp, trophy_num, w_type = 0;
    obj_data* scalp;

    if (number == 0) {
        return 0;
    }
    trophy_num = -1;

    if (number > 0) {
        trophy_num = real_mobile(number);
        w_type = 0;
        // real_mobile is -1 when the mob has since been removed from the world; indexing with it
        // read mob_proto[-1]. Such a scalp falls through to the "old skull" below, as a deleted
        // player's head already does, instead of being lost at login.
        if (trophy_num >= 0 && mob_proto[trophy_num].player.bodytype == 0)
            return 0;
    }
    if (number < 0) {
        for (tmp = 0; tmp <= top_of_p_table; tmp++)
            if (player_table[tmp].idnum == -number)
                break;

        if (tmp > top_of_p_table)
            trophy_num = -1;
        else
            trophy_num = tmp;
        w_type = 1;
    }

    scalp = new obj_data();
    // printf("making corpse from %p\n",ch);
    // printf("corpse created, =%p\n",corpse);
    clear_object(scalp);

    scalp->item_number = real_object(generic_scalp);
    scalp->in_room = NOWHERE;

    scalp->obj_flags.type_flag = ITEM_TRASH;
    scalp->obj_flags.wear_flags = ITEM_TAKE | ITEM_WEAR_BELT;
    scalp->obj_flags.extra_flags = 0;

    scalp->obj_flags.weight = 50;
    scalp->obj_flags.cost_per_day = 1;
    scalp->obj_flags.butcher_item = 0;
    scalp->obj_flags.level = 1;
    scalp->obj_flags.timer = -1;
    scalp->obj_flags.value[4] = number;

    /* The scalp prototype's own text is never shown: each scalp has a text of its own. */
    object_text::fields text;
    if (trophy_num < 0) {
        text.description = "An old, bleached skull is lying here.";
        text.short_description = "An old skull";
        text.name = "head skull";
    } else {
        text.name = "head";
        sprintf(buf2, "A severed head of %s is lying here.",
            (w_type) ? player_table[trophy_num].name : mob_proto[trophy_num].player.short_descr);
        if (w_type)
            buf2[18] = ascii::to_upper(buf2[18]);
        text.description = buf2;

        sprintf(buf2, "A severed head of %s",
            (w_type) ? player_table[trophy_num].name : mob_proto[trophy_num].player.short_descr);
        if (w_type)
            buf2[18] = ascii::to_upper(buf2[18]);
        text.short_description = buf2;
    }
    scalp->set_text(create_object_text(std::move(text)));
    scalp->next = object_list;
    object_list = scalp;
    /* Counted as a copy of its prototype, as read_object counts one; extract_obj uncounts it. */
    if (scalp->item_number >= 0) {
        obj_index[scalp->item_number].number++;
    }

    return scalp;
}
