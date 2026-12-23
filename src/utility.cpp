/* ************************************************************************
 *   File: utility.c                                     Part of CircleMUD *
 *  Usage: various internal functions of a utility nature                  *
 *                                                                         *
 *  All rights reserved.  See license.doc for complete information.        *
 *                                                                         *
 *  Copyright (C) 1993 by the Trustees of the Johns Hopkins University     *
 *  CircleMUD is based on DikuMUD, Copyright (C) 1990, 1991.               *
 ************************************************************************ */

// universal_list nodes hold pointers to char_data, room_data, or obj_data.
// pool_to_list() allocates or pops a node and prepends it to a list; from_list_to_pool() unlinks
// and frees a node (note: currently frees directly rather than returning nodes to the pool).
// History: history/utility.md#universal-list-documentation

#include "platdef.h"

#if defined PREDEF_PLATFORM_POSIX
#include <arpa/telnet.h>
#endif

#include <assert.h>
#include <cstring>
#include <ctype.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "ascii.h"
#include "color.h"
#include "comm.h"
#include "db.h"
#include "freed_watch.h"
#include "handler.h"
#include "interpre.h"
#include "rots_net.h"
#include "spells.h"
#include "structs.h"
#include "utils.h"
#include "warrior_spec_handlers.h"

#include "char_utils.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <limits>
#include <string>

extern struct time_data time_info;
extern struct room_data world;
extern int top_of_p_table;
extern struct player_index_element* player_table;
extern struct char_data* character_list;
extern struct char_data* mob_proto;
extern int max_race_str[];
extern struct char_data* waiting_list;
int get_power_of_arda(const char_data* ch);

// Marks ch PLR_RETIRED, stamps specials2.retiredon, and logs a retirement exploit record.
// History: history/utility.md#retire-character-notes
void retire(struct char_data* ch)
{
    SET_BIT(PLR_FLAGS(ch), PLR_RETIRED);
    ch->specials2.retiredon = time(0);
    add_exploit_record(EXPLOIT_RETIRED, ch, 0, "");
}

/*
 * Unset `ch's retired flag, add an exploit record showing
 * that `ch' was unretired, and reset `ch's retiredon time
 * to zero.
 */
void unretire(struct char_data* ch)
{
    REMOVE_BIT(PLR_FLAGS(ch), PLR_RETIRED);
    add_exploit_record(EXPLOIT_ACHIEVEMENT, ch, 0, "Unretired");
    ch->specials2.retiredon = 0;
}

// Maps an 8-bit Latin-1 accented character to 7-bit ASCII.
// Bug: unmapped high bytes (128-191, 253-255) return 255 (0xFF) rather than 0. The c < 128 test
// relies on the build's -funsigned-char; with a signed char every byte would pass through
// unchanged.
char unaccent(char c)
{
#define B(bottom, c, top) ((c) >= (bottom) && (c) <= (top))
    if (c < 128)
        return c;

    if (B(192, c, 198))
        return 'A';
    if (c == 199)
        return 'C';
    if (B(200, c, 203))
        return 'E';
    if (B(204, c, 207))
        return 'I';
    if (c == 208)
        return 'D';
    if (c == 209)
        return 'N';
    if (B(210, c, 214) || c == 216)
        return 'O';
    if (c == 215)
        return '*';
    if (B(217, c, 220))
        return 'U';
    if (c == 221)
        return 'Y';
    if (c == 222)
        return 'P';
    if (c == 223)
        return 's';
    if (B(224, c, 230))
        return 'a';
    if (c == 231)
        return 'c';
    if (B(232, c, 235))
        return 'e';
    if (B(236, c, 239))
        return 'i';
    if (c == 240)
        return 'd';
    if (c == 241)
        return 'n';
    if (B(242, c, 246) || c == 248)
        return 'o';
    if (c == 247)
        return '/';
    if (B(249, c, 252))
        return 'u';

#undef B
    return 255;
}

// Returns about 200 * sqrt(i) by interpolating square_root[] (ch is unused).
// Bug: square_root[] has 171 elements, so any i >= 680 reads square_root[171] out of bounds
// (unreachable from get_weapon_damage today).
inline int
do_squareroot(int i, struct char_data* ch)
{
    if (i / 4 > 170)
        i = 170 * 4;

    return ((4 - i % 4) * square_root[i / 4] + (i % 4) * square_root[i / 4 + 1]);
}

namespace {
// The game hour's fast-update phase last published through set_current_time_phase(); 0 until
// the first one.
int current_time_phase = 0;
} // namespace

char get_current_time_phase()
{
    static_assert(FAST_UPDATE_RATE <= std::numeric_limits<char>::max(),
        "Every time phase fits in a char.");
    return static_cast<char>(current_time_phase);
}

void set_current_time_phase(int time_phase)
{
    if (time_phase < 0 || time_phase >= FAST_UPDATE_RATE) {
        const std::string message = std::string("SYSERR: ") + __func__ + ": ignoring time phase "
            + std::to_string(time_phase) + ", outside 0 to " + std::to_string(FAST_UPDATE_RATE - 1)
            + ".";
        log(message.c_str());
        return;
    }

    current_time_phase = time_phase;
}

int default_exit_width[] = {
    2, /* #define SECT_INSIDE          0 */
    4, /* #define SECT_CITY            1 */
    6, /* #define SECT_FIELD           2 */
    5, /* #define SECT_FOREST          3 */
    5, /* #define SECT_HILLS           4 */
    5, /* #define SECT_MOUNTAIN        5 */
    5, /* #define SECT_WATER_SWIM      6 */
    5, /* #define SECT_WATER_NOSWIM    7 */
    5, /* #define SECT_UNDERWATER      8 */
    4, /* #define SECT_ROAD            9 */
    3, /* #define SECT_CRACK          10 */
    3, /* #define SECT_DENSE_FOREST   11 */
    5, /* #define SECT_SWAMP          12 */
    0
};

int get_race_weight(const struct char_data* ch)
{
    int gender_mod;

    if (GET_SEX(ch) == SEX_FEMALE)
        gender_mod = 8;
    else
        gender_mod = 10;

    switch (GET_RACE(ch)) {
    case RACE_GOD:
        return 100000 * gender_mod / 10;

    case RACE_HUMAN:
        return 17000 * gender_mod / 10;

    case RACE_DWARF:
        return 20000 * gender_mod / 10;

    case RACE_WOOD:
        return 12000 * gender_mod / 10;

    case RACE_HOBBIT:
        return 7000 * gender_mod / 10;

    case RACE_HIGH:
        return 13000 * gender_mod / 10;

    case RACE_URUK:
        return 16000 * gender_mod / 10;

    case RACE_HARAD:
        return 17000 * gender_mod / 10;

    case RACE_ORC:
        return 9000 * gender_mod / 10;

    case RACE_EASTERLING:
        return 17000 * gender_mod / 10;

    case RACE_MAGUS:
        return 16000 * gender_mod / 10;

    case RACE_TROLL:
        return 80000 * gender_mod / 10;

    case RACE_BEORNING:
        return 80000 * gender_mod / 10;

    case RACE_OLOGHAI:
        return 40000 * gender_mod / 10;

    case RACE_HARADRIM:
        return 17000 * gender_mod / 10;

    case RACE_UNDEAD:
        return 5000 * gender_mod / 10;

    default:
        return 15000;
    }

    return 0;
}

int get_race_height(const struct char_data* ch)
{
    int gender_mod;

    if (GET_SEX(ch) == SEX_FEMALE)
        gender_mod = 9;
    else
        gender_mod = 10;

    switch (GET_RACE(ch)) {
    case RACE_GOD:
        return 200 * gender_mod / 10;

    case RACE_HUMAN:
        return 180 * gender_mod / 10;

    case RACE_DWARF:
        return 130 * gender_mod / 10;

    case RACE_WOOD:
        return 200 * gender_mod / 10;

    case RACE_HOBBIT:
        return 110 * gender_mod / 10;

    case RACE_HIGH:
        return 210 * gender_mod / 10;

    case RACE_URUK:
        return 170 * gender_mod / 10;

    case RACE_HARAD:
        return 180 * gender_mod / 10;

    case RACE_ORC:
        return 120 * gender_mod / 10;

    case RACE_EASTERLING:
        return 180 * gender_mod / 10;

    case RACE_MAGUS:
        return 170 * gender_mod / 10;

    case RACE_TROLL:
        return 225 * gender_mod / 10;

    case RACE_UNDEAD:
        return 180 * gender_mod / 10;

    case RACE_HARADRIM:
        return 180 * gender_mod / 10;

    case RACE_BEORNING:
        return 225 * gender_mod / 10;

    case RACE_OLOGHAI:
        return 200 * gender_mod / 10;

    default:
        return 200;
    }

    return 0;
}

sh_int
get_race_perception(const struct char_data* ch)
{
    switch (GET_RACE(ch)) {
    case RACE_GOD:
        return 0;
    case RACE_HUMAN:
        return 30;
    case RACE_DWARF:
        return 0;
    case RACE_WOOD:
        return 50;
    case RACE_HOBBIT:
        return 30;
    case RACE_HIGH:
        return 100;
    case RACE_URUK:
        return 30;
    case RACE_HARAD:
        return 30;
    case RACE_ORC:
        return 10;
    case RACE_EASTERLING:
        return 30;
    case RACE_MAGUS:
        return 30;
    case RACE_UNDEAD:
        return 60;
    case RACE_TROLL:
        return 30;
    case RACE_HARADRIM:
        return 30;
    case RACE_BEORNING:
        return 30;
    case RACE_OLOGHAI:
        return 30;
    default:
        return 0;
    }
    return 0;
}

sh_int
get_naked_perception(const struct char_data* ch)
{
    int tmp;

    if (IS_NPC(ch)) {
        if (MOB_FLAGGED(ch, MOB_SHADOW))
            return 100;
        else
            return GET_PERCEPTION(ch);
    }

    tmp = get_race_perception(ch);
    tmp += GET_PROF_LEVEL(PROF_CLERIC, ch) * 2;

    return tmp;
}

sh_int
get_naked_willpower(const struct char_data* ch)
{
    return GET_PROF_LEVEL(PROF_CLERIC, ch) + GET_WILL(ch) - (get_confuse_modifier(ch) / 10);
}

// Returns the explicit exit_width for room's exit in direction dir, or the sector default
// (-1 if room is null, dir is out of range, or no exit exists).
int get_exit_width(const struct room_data* room, int dir)
{
    if (!room || (dir < 0) || (dir >= NUM_OF_DIRS))
        return -1;
    if (!room->dir_option[dir])
        return -1;

    if (room->dir_option[dir]->exit_width != 0)
        return room->dir_option[dir]->exit_width;

    return default_exit_width[room->sector_type];
}

/*
 * A flag answer can hold several changes, "p4 m2 p7", applied left to right.
 * It stops at the first word that is not p or m plus a bit number 0-31; that
 * word is left in *stopped (the changes before it stay made).
 */
int string_to_new_value(char* arg, int* value, char** stopped)
{
    char* p;
    int bit;

    if (stopped)
        *stopped = 0;
    while (*arg && (*arg <= ' '))
        arg++;

    if (!*arg)
        return *value;

    if (*arg == 'p' || *arg == 'P' || *arg == 'm' || *arg == 'M') {
        while (*arg) {
            p = arg + 1;
            bit = 0;
            while (isdigit((unsigned char)*p) && bit <= 31)
                bit = bit * 10 + (*p++ - '0');
            if ((*arg != 'p' && *arg != 'P' && *arg != 'm' && *arg != 'M')
                || p == arg + 1 || bit > 31 || (*p && *p > ' ')) {
                if (stopped)
                    *stopped = arg;
                break;
            }
            if (*arg == 'p' || *arg == 'P')
                *value |= (int)(1u << bit);
            else
                *value &= ~(int)(1u << bit);
            for (arg = p; *arg && *arg <= ' '; arg++)
                ;
        }
        return *value;
    }

    if (isdigit(*arg))
        *value = atoi(arg);
    if (*arg == '+')
        *value += atoi(arg + 1);
    if (*arg == '-')
        *value -= atoi(arg + 1);

    return *value;
}

/*
 * For the few prompts where a negative number is a real value (alignment,
 * saving throw, an exit's "no keyhole" key or "leads nowhere" room): a typed
 * "-N" sets -N, where string_to_new_value would subtract N.  Returns 1 if it
 * set the value, 0 if the input was anything else.
 */
int string_to_negative_value(const char* arg, int* value)
{
    while (*arg && (*arg <= ' '))
        arg++;

    if (*arg == '-' && isdigit(arg[1])) {
        *value = -atoi(arg + 1);
        return 1;
    }
    return 0;
}

// Computes bow/crossbow damage from weapon (and owner-capped) level, OB coef, and bulk.
int get_bow_weapon_damage(const obj_data& weapon)
{
    const char_data* owner = weapon.get_owner();
    int level_factor = 0;
    if (owner) {
        level_factor = std::min(weapon.get_level(), owner->get_level()) / 3;
    } else {
        level_factor = weapon.get_level() / 3;
    }
    return level_factor + weapon.get_ob_coef() + weapon.get_bulk();
}

int weapon_swing_speed(int ability, int weight, int bulk)
{
    // Use 64-bit math because object shaping allows weights and bulks whose product overflows int.
    const long long resistance = static_cast<long long>(weight) * (static_cast<long long>(bulk) + 3);
    if (resistance == 0) {
        return 0;
    }
    return static_cast<int>(static_cast<long long>(ability) * 2500000 / resistance);
}

int combined_swing_speed(int swing_speed, int null_speed)
{
    if (swing_speed == 0 || null_speed == 0) {
        return 0;
    }

    // A negative swing_speed (such as from bulk < -3) can cancel out or flip the combined slowness.
    const int slowness = 1000000 / swing_speed + 1000000 / (null_speed * null_speed);
    return slowness > 0 ? 1000000 / slowness : 0;
}

//============================================================================
int get_weapon_damage(struct obj_data* obj)
{
    int parry_coef, OB_coef, dam_coef;
    int tmp, bulk, str_speed, null_speed, ene_regen;
    int obj_level, skill_type;
    struct char_data* owner;

    if (GET_ITEM_TYPE(obj) != ITEM_WEAPON) {
        mudlog("Calculating damage for non-weapon!", NRM, LEVEL_IMMORT, TRUE);
        return 1;
    }

    game_types::weapon_type w_type = obj->get_weapon_type();
    if (w_type == game_types::WT_BOW || w_type == game_types::WT_CROSSBOW) {
        return get_bow_weapon_damage(*obj);
    }

    parry_coef = obj->obj_flags.value[1];
    OB_coef = obj->obj_flags.value[0];
    bulk = obj->obj_flags.value[2];
    skill_type = weapon_skill_num(obj->obj_flags.value[3]);
    obj_level = obj->obj_flags.level;
    owner = obj->carried_by;

    /*
     * If the weapon is owned by someone (i.e., we aren't just statting
     * an object), then that person will affect how well the weapon
     * works.  Currently, there are two maluses:
     *   (1) If the wielder's level is a good deal lower than the
     *       object's level, then the level of the object is lowered
     *       to be closer to the wielder's; thus reducing damage.
     *   (2) If the wielder has low weapon skill for the object, then
     *       we reduce the damage.
     */
    if (owner != NULL) {
        /* Case (1) */
        if (obj_level > (GET_LEVEL(owner) * 4 / 3 + 7))
            obj_level -= (obj_level - GET_LEVEL(owner) * 4 / 3 - 7) * 2 / 3;

        // Case (2): scales obj_level linearly by owner's weapon skill (0 at skill 0).
        obj_level = obj_level * GET_SKILL(owner, skill_type) / 100;
    }

    switch (obj->obj_flags.value[3]) {
    case 2: /* whip */
        parry_coef += 8;
        OB_coef -= 5;
        break;

    case 3:
    case 4:
        parry_coef -= 2;
        break;

    case 6:
    case 7:
        parry_coef += 3;
        break;
    }

    if (parry_coef < -7)
        parry_coef = parry_coef / 3 - 1; /* i.e. parry < -7 */
    else if (parry_coef < 0)
        parry_coef = parry_coef / 2;

    if (parry_coef > 5)
        parry_coef = parry_coef * 2 - 5;

    if (OB_coef < -7)
        OB_coef = OB_coef / 2 - 1;
    else if (OB_coef < 0)
        OB_coef = OB_coef * 2 / 3;

    if (OB_coef > 40)
        OB_coef = 40; /* just against crashes */

    null_speed = 225;
    // Bug: mutates GET_OBJ_WEIGHT(obj) in place when weight is 0.
    if (GET_OBJ_WEIGHT(obj) == 0)
        GET_OBJ_WEIGHT(obj) = 1;

    /* all equal damage in 2-hands, with 20 str 20 dex. 100% attack */
    str_speed = weapon_swing_speed(2 * 20, GET_OBJ_WEIGHT(obj), bulk);

    tmp = combined_swing_speed(str_speed, null_speed);

    // Typical weapons yield an ene_regen around 100; unswingable weapons yield 0.
    ene_regen = do_squareroot(tmp / 100, NULL) / 20;
    if (ene_regen == 0) {
        return 0;
    }

    /* dam_coef is about 3000 on avg. low weapon */
    dam_coef = (40 + obj_level - parry_coef) * (50 - OB_coef) * 4 / 3;
    dam_coef = dam_coef * (20 - abs(bulk - 3)) / 20;
    dam_coef = dam_coef / ene_regen * 3;

    if (dam_coef > 70)
        dam_coef = 70 + (dam_coef - 70) * 3 / 4;

    if (dam_coef > 90)
        dam_coef = 90 + (dam_coef - 90) * 3 / 4;

    return dam_coef; /* returning damage * 10 */
}

// Returns the armor weight divisor for obj's wear slot (3 body, 2 arms/legs, 1 other).
int weight_coof(const struct obj_data* obj)
{
    if (CAN_WEAR(obj, ITEM_WEAR_BODY))
        return 3;
    if (CAN_WEAR(obj, ITEM_WEAR_ARMS))
        return 2;
    if (CAN_WEAR(obj, ITEM_WEAR_LEGS))
        return 2;

    return 1;
}

int armor_absorb(const struct obj_data* obj)
{
    int absorb, points, encumb_points;

    if (obj->obj_flags.value[0] == -1)
        return 0;

    encumb_points = obj->obj_flags.value[2] * 6 + GET_OBJ_WEIGHT(obj) / weight_coof(obj) / 20;

    points = obj->obj_flags.level + encumb_points;

    /* bonus of 15 abs. at 30 abs., double at 0 */
    if (encumb_points < 30)
        points += encumb_points * (60 - encumb_points) / 90;

    if (obj->obj_flags.value[2]) /* encumb for low encumb */
        points += 3;

    absorb = points - obj->obj_flags.value[1] * 9;
    if (absorb < 0)
        absorb = 0;

    if (absorb > 50)
        absorb = 100 - 2500 / absorb;

    return (absorb);
}

/*
 * get_real_stealth has sort of turned into the default
 * "how stealthy is this person?" function.  It now takes
 * into account specialization and sneak in addition to
 * stealth skill, race, sector type and encumbrance.
 */
int get_real_stealth(const struct char_data* ch)
{
    int percent;

    /* This is the only bonus we give for the stealth skill */
    percent = GET_RAW_SKILL(ch, SKILL_STEALTH) / 4;

    /* This is the only place where stealth spec helps hiders */
    if (GET_SPEC(ch) == PLRSPEC_STLH)
        percent += 5;

    /* Now, sneaking helps stealth */
    if (IS_AFFECTED(ch, AFF_SNEAK) && IS_SET(ch->specials2.hide_flags, HIDING_SNUCK_IN)) {
        if (IS_NPC(ch))
            // Bug: std::max(100, ...) always adds at least 100 for sneaking NPCs.
            percent += std::max(100, 10 * GET_LEVEL(ch) / 30);
        else
            percent += GET_SKILL(ch, SKILL_SNEAK) / 20;
    }

    switch (world[ch->in_room].sector_type) {
    case SECT_INSIDE:
        percent -= 20;
        break;
    case SECT_CITY:
        percent -= 10;
        break;
    case SECT_FIELD:
        percent += 0;
        break;
    case SECT_FOREST:
        percent += 15;
        break;
    case SECT_HILLS:
        percent += 5;
        break;
    case SECT_MOUNTAIN:
        percent += 0;
        break;
    case SECT_WATER_SWIM:
        percent -= 20;
        break;
    case SECT_WATER_NOSWIM:
        percent -= 20;
        break;
    case SECT_UNDERWATER:
        percent -= 20;
        break;
    case SECT_ROAD:
        percent -= 5;
        break;
    case SECT_CRACK:
        percent -= 10;
        break;
    case SECT_DENSE_FOREST:
        percent += 20;
        break;
    case SECT_SWAMP:
        percent += 5;
        break;
    }

    if (GET_RACE(ch) == RACE_DWARF)
        percent -= 10;

    if (GET_RACE(ch) == RACE_HOBBIT || GET_RACE(ch) == RACE_BEORNING || GET_RACE(ch) == RACE_HARADRIM)
        percent += 5;

    percent -= utils::get_leg_encumbrance(*ch);
    percent -= utils::get_encumbrance(*ch) / 4;

    return (percent);
}

int get_real_OB(char_data* ch)
{
    if (IS_NPC(ch)) {
        int base_npc_ob = (GET_OB(ch) + GET_BAL_STR(ch) + 15 - utils::get_skill_penalty(*ch) + GET_LEVEL(ch) / 2);
        if (IS_AFFECTED(ch, AFF_CONFUSE)) {
            base_npc_ob -= (get_confuse_modifier(ch) * 2 / 3);
        }
        return base_npc_ob;
    }

    int sun_mod = 0;
    int tmpob, tactics, weapon_skill = 0;

    obj_data* weapon = ch->equipment[WIELD];

    int warrior_level = GET_PROF_LEVEL(PROF_WARRIOR, ch);
    int max_warrior_level = GET_MAX_RACE_PROF_LEVEL(PROF_WARRIOR, ch);
    int offense_stat = GET_BAL_STR(ch);

    // Light fighters can use dex and some of their ranger level with light weapons.
    if (utils::get_specialization(*ch) == game_types::PS_LightFighting) {
        if (weapon) {
            int bulk = weapon->get_bulk();
            if (bulk <= 2 || (bulk == 3 && weapon->get_weight() <= LIGHT_WEAPON_WEIGHT_CUTOFF)) {
                offense_stat = std::max(offense_stat, int(ch->tmpabilities.dex));

                int ranger_bonus = GET_PROF_LEVEL(PROF_RANGER, ch) / 3;
                warrior_level += ranger_bonus;
            }
        }
    }

    int ob_bonus = (warrior_level * 3 + 3 * max_warrior_level * GET_LEVELA(ch) / 30) / 2 + offense_stat;

    tmpob = GET_OB(ch);
    tmpob -= utils::get_skill_penalty(*ch);

    player_spec::weapon_master_handler weapon_master(ch);
    tmpob += weapon_master.get_bonus_OB();

    if (!weapon && utils::get_raw_knowledge(*ch, SKILL_NATURAL_ATTACK) == 0) {
        return tmpob + ob_bonus;
    } else if (!weapon && utils::get_raw_knowledge(*ch, SKILL_NATURAL_ATTACK) > 0) {
        weapon_skill = utils::get_raw_knowledge(*ch, SKILL_NATURAL_ATTACK);
        tmpob -= (GET_STR(ch) / 2 - 6);
    } else {
        weapon_skill = utils::get_raw_knowledge(*ch, weapon_skill_num(weapon->get_weapon_type()));

        if (IS_TWOHANDED(ch)) {
            if (weapon->is_ranged_weapon()) {
                tmpob += weapon->obj_flags.value[2] * (200 + GET_RAW_SKILL(ch, SKILL_ARCHERY)) / 100 - 15;
                weapon_skill = (weapon_skill + GET_RAW_SKILL(ch, SKILL_ARCHERY)) / 2;
            } else {
                tmpob += weapon->obj_flags.value[2] * (200 + GET_RAW_KNOWLEDGE(ch, SKILL_TWOHANDED)) / 100 - 15;
                weapon_skill = (weapon_skill + GET_RAW_KNOWLEDGE(ch, SKILL_TWOHANDED)) / 2;
            }
        } else {
            tmpob -= (weapon->obj_flags.value[2] * 2 - 6);
        }
    }

    switch (GET_TACTICS(ch)) {
    case TACTICS_DEFENSIVE:
        tmpob += ob_bonus - ob_bonus / 4 - 8;
        tactics = 4;
        break;
    case TACTICS_CAREFUL:
        tmpob += ob_bonus - ob_bonus / 8 - 4;
        tactics = 6;
        break;
    case TACTICS_NORMAL:
        tmpob += ob_bonus;
        tactics = 8;
        break;
    case TACTICS_AGGRESSIVE:
        tmpob += ob_bonus + ob_bonus / 16 + 2;
        tactics = 10;
        break;
    case TACTICS_BERSERK:
        tmpob += ob_bonus + ob_bonus / 16 + 5 + GET_RAW_SKILL(ch, SKILL_BERSERK) / 8;
        tactics = 10;
        break;
    default:
        // Bug: leaves tactics uninitialized before multiplying by it below.
        tmpob += ob_bonus + GET_BAL_STR(ch);
        break;
    };

    if (IS_AFFECTED(ch, AFF_CONFUSE))
        tmpob -= (get_confuse_modifier(ch) * 2 / 3);

    /* to get the pre-power of arda malus, substitute 10 for sun_mod */
    sun_mod = get_power_of_arda(ch);
    if (sun_mod) {
        if (GET_RACE(ch) == RACE_URUK)
            tmpob = tmpob * 4 / 5 - sun_mod;
        if (GET_RACE(ch) == RACE_ORC)
            tmpob = tmpob * 3 / 4 - sun_mod;
        if (GET_RACE(ch) == RACE_MAGUS)
            tmpob = tmpob * 4 / 5 - sun_mod;
        if (GET_RACE(ch) == RACE_OLOGHAI)
            tmpob = tmpob * 4 / 5 - sun_mod;
    }

    if (!CAN_SEE(ch))
        tmpob -= 10;

    if (!weapon)
        tmpob += weapon_skill * (GET_STR(ch) + 20) * tactics / 1000;
    else
        tmpob += weapon_skill * (weapon->obj_flags.value[2] + 20) * tactics / 1000;

    return tmpob;
}

int get_real_parry(struct char_data* ch)
{
    int sun_mod = 0;

    if (IS_NPC(ch))
        if (IS_AFFECTED(ch, AFF_CONFUSE))
            return (GET_PARRY(ch) + GET_LEVEL(ch) / 2 + 15) - (get_confuse_modifier(ch) * 2 / 3);
        else
            return (GET_PARRY(ch) + GET_LEVEL(ch) / 2 + 15);

    int tmpparry, tmpskill, tactics, bonus, weapon_bonus = 0;
    struct obj_data* weapon;

    tmpparry = GET_PARRY(ch);
    bonus = GET_PROF_LEVEL(PROF_WARRIOR, ch) * 2 + std::min(30, GET_LEVEL(ch)) + GET_BAL_STR(ch);

    player_spec::weapon_master_handler weapon_master(ch);
    tmpparry += weapon_master.get_bonus_PB();

    weapon = ch->equipment[WIELD];
    if (!weapon && utils::get_raw_knowledge(*ch, SKILL_NATURAL_ATTACK) == 0) {
        return tmpparry + bonus / 2;
    } else if (!weapon && utils::get_raw_knowledge(*ch, SKILL_NATURAL_ATTACK) > 0) {
        tmpskill = GET_RAW_SKILL(ch, SKILL_NATURAL_ATTACK);
    } else {
        weapon_bonus = weapon->obj_flags.value[1];

        tmpskill = GET_RAW_KNOWLEDGE(ch, weapon_skill_num(weapon->obj_flags.value[3]));
        if (isname("bow", weapon->name)) {
            tmpskill = GET_RAW_SKILL(ch, SKILL_ARCHERY);
        }

        if (IS_TWOHANDED(ch)) {
            tmpskill = (tmpskill + GET_RAW_KNOWLEDGE(ch, SKILL_TWOHANDED)) / 2;
            if (isname("bow", weapon->name)) {
                tmpskill = (tmpskill + GET_RAW_SKILL(ch, SKILL_ARCHERY)) / 2;
            }
        }
    }

    tmpskill = (tmpskill + 3 * GET_RAW_KNOWLEDGE(ch, SKILL_PARRY)) / 4;
    if (GET_TACTICS(ch) == TACTICS_BERSERK) {
        tmpskill /= 2;
    }

    switch (GET_TACTICS(ch)) {
    case TACTICS_DEFENSIVE:
        tmpparry += bonus / 2 + 3 * bonus / 16;
        tactics = 4;
        break;
    case TACTICS_CAREFUL:
        tmpparry += bonus / 2 + bonus / 8;
        tactics = 6;
        break;
    case TACTICS_NORMAL:
        tmpparry += bonus / 2;
        tactics = 8;
        break;
    case TACTICS_AGGRESSIVE:
        tmpparry += bonus / 2 - bonus / 8;
        tactics = 10;
        break;
    case TACTICS_BERSERK:
        tmpparry += bonus / 2 - bonus / 8;
        tactics = 12;
        break;
    default:
        tmpparry += bonus / 2;
        tactics = 10;
        break;
    };

    tmpparry += tmpskill * (weapon_bonus + 20) * (14 - tactics) / 1000;
    // Parry should now have bigger effect on two-handers:
    if (IS_AFFECTED(ch, AFF_TWOHANDED))
        tmpparry += weapon_bonus / 2;

    if (IS_AFFECTED(ch, AFF_CONFUSE))
        tmpparry -= (get_confuse_modifier(ch) * 2 / 3);

    sun_mod = get_power_of_arda(ch);
    if (sun_mod) {
        if (GET_RACE(ch) == RACE_URUK)
            tmpparry = tmpparry * 9 / 10 - sun_mod;
        if (GET_RACE(ch) == RACE_ORC)
            tmpparry = tmpparry * 8 / 9 - sun_mod;
        if (GET_RACE(ch) == RACE_MAGUS)
            tmpparry = tmpparry * 9 / 10 - sun_mod;
        if (GET_RACE(ch) == RACE_OLOGHAI)
            tmpparry = tmpparry * 9 / 10 - sun_mod;
    }

    if (!CAN_SEE(ch)) {
        tmpparry -= 10;
    }

    return tmpparry;
}

int get_real_dodge(const struct char_data* ch)
{
    int sun_mod = 0;

    if (IS_NPC(ch))
        if (IS_AFFECTED(ch, AFF_CONFUSE))
            return (GET_DODGE(ch) + GET_DEX(ch) - 5 + GET_LEVEL(ch) / 2) - (get_confuse_modifier(ch) * 2 / 3);
        else
            return (GET_DODGE(ch) + GET_DEX(ch) - 5 + GET_LEVEL(ch) / 2);

    int dodge = ((GET_SKILL(ch, SKILL_DODGE) + GET_SKILL(ch, SKILL_STEALTH) / 2 + 60) * GET_PROF_LEVEL(PROF_RANGER, ch) / 200 + (GET_SKILL(ch, SKILL_DODGE) + GET_SKILL(ch, SKILL_STEALTH) / 4) / 20);
    dodge -= utils::get_dodge_penalty(*ch);
    dodge += 3;

    if (GET_RACE(ch) == RACE_BEORNING) {
        dodge += 20;
    }

    if (GET_TACTICS(ch) == TACTICS_BERSERK)
        dodge /= 2;

    if (IS_AFFECTED(ch, AFF_CONFUSE))
        dodge -= (get_confuse_modifier(ch) * 2 / 3);

    sun_mod = get_power_of_arda(ch);
    if (sun_mod) {
        if (GET_RACE(ch) == RACE_URUK)
            dodge = dodge * 9 / 10 - sun_mod;
        if (GET_RACE(ch) == RACE_ORC)
            dodge = dodge * 8 / 9 - sun_mod;
        if (GET_RACE(ch) == RACE_MAGUS)
            dodge = dodge * 9 / 10 - sun_mod;
        if (GET_RACE(ch) == RACE_OLOGHAI)
            dodge = dodge * 9 / 10 - sun_mod;
    }

    switch (GET_TACTICS(ch)) {
    case TACTICS_DEFENSIVE:
        return (dodge + GET_DODGE(ch) + 6) + GET_DEX(ch);
    case TACTICS_CAREFUL:
        return (dodge + GET_DODGE(ch) + 4) + GET_DEX(ch);
    case TACTICS_NORMAL:
        return (dodge + GET_DODGE(ch)) + GET_DEX(ch);
    case TACTICS_AGGRESSIVE:
        return (dodge + GET_DODGE(ch) - 4) + GET_DEX(ch);
    case TACTICS_BERSERK:
        return (dodge + GET_DODGE(ch) - 4) + GET_DEX(ch) / 2;
    default:
        return (dodge + GET_DODGE(ch) + GET_DEX(ch));
    };
}

// Returns the sum of levels (minimum 2 each) of non-guardian charmed followers of ch.
int get_followers_level(const char_data* ch)
{
    int levels = 0;

    for (char_data* tmpch = character_list; tmpch; tmpch = tmpch->next) {
        if ((tmpch->master == ch) && IS_AFFECTED(tmpch, AFF_CHARM)) {
            if (!utils::is_guardian(*tmpch)) {
                levels += std::max(2, tmpch->get_level());
            }
        }
    }

    return levels;
}

// returns a random number from 0.0 to 1.0
double number()
{
    double roll = std::rand();
    double max = RAND_MAX;
    return roll / max;
}

// returns a random number from 0.0 to max
double number(double max)
{
    return number() * max;
}

// Returns a random double intended for [from, to].
// Bug: returns number(to) + from (range [from, from + to]) instead of [from, to].
double number_d(double from, double to)
{
    if (from > to) {
        std::swap(from, to);
    }

    return number(to) + from;
}

/* creates a random number in interval [from;to] */
int number(int from, int to)
{
    if (from == to) {
        return from;
    }
    // Ensure that our to/from is in the proper order.
    if (from > to) {
        std::swap(to, from);
    }

    int upper_end = to - from + 1;
    // Bug: sets to = from without updating upper_end, causing std::rand() % 0 below.
    if (upper_end == 0) {
        //       fprintf(stderr, "SYSERR: number(%d, %d)\n",from,to);
        to = from;
    }

    return (std::rand() % upper_end) + from;
}

/* simulates dice roll */
int dice(int number, int size)
{
    int r;
    int sum = 0;

    //   assert(size >= 1);
    if (size < 1) {
        mudlog("Dice rolled with size < 1!", BRF, LEVEL_IMMORT, TRUE);
        return 0;
    }

    for (r = 1; r <= number; r++) {
        sum += (std::rand() % size) + 1;
    }

    return (sum);
}

/* Create a duplicate of a string */
char* str_dup(const char* source)
{
    if (!source)
        return NULL;

    char* new_string;
    int length = std::strlen(source);

    CREATE(new_string, char, ((int)(length / 0x100) + 1) * 0x100);

    for (int i = 0; i < length; i++) {
        new_string[i] = source[i];
    }
    new_string[length] = 0;

    return new_string;
}

/* returns: 0 if equal, 1 if arg1 > arg2, -1 if arg1 < arg2  */
/* scan 'till found different or end of both                 */
int str_cmp(const char* arg1, const char* arg2)
{
    int chk, i;

    for (i = 0; *(arg1 + i) || *(arg2 + i); i++)
        if ((chk = LOWER(*(arg1 + i)) - LOWER(*(arg2 + i))))
            if (chk < 0)
                return (-1);
            else
                return (1);
    return (0);
}

/* returns: 0 if equal, 1 if arg1 > arg2, -1 if arg1 < arg2  */
/* scan 'till found different, end of both, or n reached     */
int strn_cmp(const char* arg1, const char* arg2, int n)
{
    int chk, i;

    for (i = 0; (*(arg1 + i) || *(arg2 + i)) && (n > 0); i++, n--)
        if ((chk = LOWER(*(arg1 + i)) - LOWER(*(arg2 + i))))
            if (chk < 0)
                return (-1);
            else
                return (1);

    return (0);
}

/* writes a string to the log */
void log(const char* str)
{
    // time_t ct(0);
    // char* time_string = asctime(localtime(&ct));

    //*(time_string + std::strlen(time_string) - 1) = '\0';
    // fprintf(stderr, "%-19.19s :: %s\n", time_string, str);

    long ct;
    char* tmstr;
    ct = time(0);
    tmstr = asctime(localtime(&ct));
    *(tmstr + strlen(tmstr) - 1) = '\0';
    fprintf(stderr, "%-19.19s :: %s\n", tmstr, str);
}

void mudlog(const char* str, char type, sh_int level, byte file)
{
    char buf[8000];
    extern struct descriptor_data* descriptor_list;
    struct descriptor_data* i;
    char* tmp;
    long ct;
    char tp;

    ct = time(0);
    tmp = asctime(localtime(&ct));
    // time_t ct(0);
    // char* tmp = asctime(localtime(&ct));

    if (file)
        fprintf(stderr, "%d, %-19.19s :: %s\n", type, tmp, str);
    if (level < 0)
        return;

    if (level < LEVEL_AREAGOD)
        level = LEVEL_AREAGOD;

    sprintf(buf, "[ %s ]\n\r", str);

    for (i = descriptor_list; i; i = i->next)
        if (!i->connected && !PLR_FLAGGED(i->character, PLR_WRITING)) {
            tp = ((PRF_FLAGGED(i->character, PRF_LOG1) ? 1 : 0) + (PRF_FLAGGED(i->character, PRF_LOG2) ? 2 : 0) + (PRF_FLAGGED(i->character, PRF_LOG3) ? 4 : 0));

            if ((GET_LEVEL(i->character) >= level) && (tp >= type)) {
                send_to_char(CC_FIX(i->character, CGRN), i->character);
                send_to_char(buf, i->character);
                send_to_char(CC_NORM(i->character), i->character);
            }
        }
    return;
}

/* Whether mudlog(..., type, level, ...) would show a message to ch.  Mirrors
 * mudlog's own test, so a caller that also tells a builder directly does not
 * tell them the same thing twice. */
bool mudlog_reaches(const struct char_data* ch, int level, int type)
{
    if (!ch || !ch->desc || ch->desc->connected || PLR_FLAGGED(ch, PLR_WRITING))
        return false;
    if (level < LEVEL_AREAGOD)
        level = LEVEL_AREAGOD;
    int tp = (PRF_FLAGGED(ch, PRF_LOG1) ? 1 : 0) + (PRF_FLAGGED(ch, PRF_LOG2) ? 2 : 0)
        + (PRF_FLAGGED(ch, PRF_LOG3) ? 4 : 0);
    return GET_LEVEL(ch) >= level && tp >= type;
}

void mudlog_debug_mob(const char* buf, const char_data* ch)
{
    mudlog_aliased_mob(buf, ch, "debug");
}

void mudlog_aliased_mob(const char* buf, const char_data* ch, const char* mob_alias)
{
    if (strstr(ch->player.name, mob_alias)) {
        mudlog(buf, SPL, LEVEL_GOD, FALSE);
    }
}

int has_debug_flag(const char_data* ch)
{
    return ch ? ch->debug_flag : 0;
}

void debug_flag_msg(const char* buf, const char_data* ch)
{
    if (has_debug_flag(ch))
        send_to_char(buf, ch);
}

void vmudlog(char type, const char* format, ...)
{
#define BUFSIZE 2048
    char buf[BUFSIZE];
    va_list ap;

    va_start(ap, format);
    vsnprintf(buf, BUFSIZE - 1, format, ap);
    buf[BUFSIZE - 1] = '\0';
    va_end(ap);

    mudlog(buf, type, LEVEL_GOD, TRUE);
}

/*
 * Sprintbit now contains an extra variable (int var) so it can
 * discern when identify is using it.
 */
void sprintbit(long vektor, char* names[], char* result, int var)
{
    long nr;
    int count;
    // Flags are 32 bits. Take the low 32 unsigned so bit 31 (e.g. PRF_ADVANCED_PROMPT) neither
    // sign-extends nor, where long is 64-bit, fills the upper half with extra bits.
    unsigned long bits = (unsigned long)(unsigned int)vektor;

    *result = '\0';
    count = 0;

    if (bits == 0) {
        if (var != 0)
            strcpy(result, "has no additional attributes. ");
        else
            strcpy(result, "<NONE>");
        return;
    }

    for (nr = 0; bits; bits >>= 1) {
        if (IS_SET(1, bits) && (bits != BFS_MARK)) {
            /*
             * Where the variable passed in is not 0
             * then identify is using sprintbit
             * The block of code contained here is used only
             * for identify.
             */
            if (var != 0) {
                if (var == 2) {
                    if (count == 0)
                        strcat(result, " ");
                    else
                        strcat(result, " and ");
                } else {
                    if (count == 0)
                        strcat(result, "has the following attributes:\r\n");
                    else
                        strcat(result, "\r\n");
                }
            } else /* normal sprintbit resumes here */
                strcat(result, " ");
            // A bit past the end of the names list still gets a separator.
            strcat(result, *names[nr] != '\n' ? names[nr] : "UNDEFINE");
            count++;
        }
        if (*names[nr] != '\n')
            nr++;
    }

    if (!*result)
        strcat(result, "NOFLAGS");

    // Identify lists one attribute per line, without a closing period.
    if (var != 1)
        strcat(result, ".");
}

void sprinttype(int type, char* names[], char* result)
{
    int nr;

    for (nr = 0; (*names[nr] != '\n'); nr++)
        ;
    // Bug: checks type < nr without checking type < 0, reading before names[] on negative type.
    if (type < nr)
        strcpy(result, names[type]);
    else
        strcpy(result, "UNDEFINED");
}

/* Copy str into result with every occurrence of patern removed.

   The previous form consumed the pattern and then unconditionally copied the character sitting
   after it, which at the end of the string was the terminator itself - copied into result, after
   which the loop's own i++ stepped past it and kept reading past the end of str. Advancing over
   the match and letting the loop re-test its condition removes that case: the terminator is only
   ever reached by the guard, never consumed as data. */
void remove_pattern(const char* str, char* result, const char* patern)
{
    const int pattern_length = (int)strlen(patern);
    int n = 0;

    for (int i = 0; str[i] != '\0';) {
        if (pattern_length > 0 && strncmp(str + i, patern, pattern_length) == 0) {
            i += pattern_length;
            continue;
        }

        result[n++] = str[i++];
    }

    result[n] = '\0';
}

// Formats set bits of vektor into result, one per line with percentages.
// - When use_affect_magnitudes != 0 (resistances), uses effective_resist_magnitude() (falling
//   back to default_percent when 0). The physical line uses the melee weighting (flag worth 22%);
//   archery and wild swings weigh the flag at 33%, so they may resist differently from what is
//   shown.
// - When use_affect_magnitudes == 0 (vulnerabilities), always displays default_percent and never
//   reads affects (APPLY_RESIST says nothing about vulnerability).
// Bug: increments nr on unset bits before checking the "\n" sentinel, so high bits can walk
// past the end of names[].
void sprintbit_resistances(const char_data* ch, long vektor, char* names[], char* result,
    int default_percent, int use_affect_magnitudes)
{
    char tmp[255];
    int nr = 0;

    *result = '\0';
    if (vektor < 1)
        return;

    for (; vektor; vektor >>= 1, nr++) {
        if (!(vektor & 1))
            continue;
        if (*names[nr] == '\n')
            break;
        if (!*names[nr])
            continue;

        remove_pattern(names[nr], tmp, (char*)"V-");
        ascii::to_lower_in_place(tmp);

        const int magnitude = use_affect_magnitudes ? effective_resist_magnitude(ch, nr, nr == RESIST_PHYS) : 0;
        const int percent = magnitude > 0 ? magnitude : default_percent;

        sprintf(result, "%s   %s (%d%%)\n\r", result, tmp, percent);
    }
}

/* Calculate the REAL time passed over the last t2-t1 centuries (secs) */
struct time_info_data real_time_passed(time_t t2, time_t t1)
{
    long secs;
    struct time_info_data now;

    secs = (long)(t2 - t1);

    now.hours = (secs / SECS_PER_REAL_HOUR) % 24; /* 0..23 hours */
    secs -= SECS_PER_REAL_HOUR * now.hours;

    now.day = (secs / SECS_PER_REAL_DAY); // Total whole real days.
    secs -= SECS_PER_REAL_DAY * now.day;

    now.month = 0;
    now.year = 0;

    return now;
}

/* Calculate the MUD time passed over the last t2-t1 centuries (secs) */
struct time_info_data mud_time_passed(time_t t2, time_t t1)
{
    long secs;
    struct time_info_data now;

    secs = (long)(t2 - t1);

    now.hours = (secs / SECS_PER_MUD_HOUR) % 24; /* 0..23 hours */
    secs -= SECS_PER_MUD_HOUR * now.hours;

    now.day = (secs / SECS_PER_MUD_DAY) % 30; // 0..29 days.
    now.moon = (secs / SECS_PER_MUD_DAY) % 28; // 0..27 lunar days.
    secs -= SECS_PER_MUD_DAY * now.day;

    now.month = (secs / SECS_PER_MUD_MONTH) % 12; // 0..11 months.
    secs -= SECS_PER_MUD_MONTH * now.month;

    now.year = (secs / SECS_PER_MUD_YEAR); /* 0..XX? years */

    return now;
}

struct time_info_data age(const struct char_data* ch)
{
    struct time_info_data player_age;

    player_age = mud_time_passed(time(0), ch->player.time.birth);

    player_age.year += 17; /* All players start at 17 */

    return player_age;
}

/*
** Turn off echoing (specific to telnet client)
*/

void echo_off(SocketType sock)
{

    char off_string[] = //"";
        {
            (char)IAC,
            (char)WILL,
            (char)TELOPT_ECHO,
            (char)0,
        };
    (void)rots_net::write_socket(sock, off_string, sizeof(off_string));
}

/*
** Turn on echoing (specific to telnet client)
*/

void echo_on(SocketType sock)
{
    char off_string[] = //"";
        {
            (char)IAC,
            (char)WONT,
            (char)TELOPT_ECHO,
            (char)TELOPT_NAOFFD,
            (char)TELOPT_NAOCRD,
            (char)0,
        };
    (void)rots_net::write_socket(sock, off_string, sizeof(off_string));
}

/* This is to work together with CREATE macro, to try fighting
   memory fault crashes.
   */

void* create_pointer = 0;

void* create_function(int elem_size, int elem_num, int line, const char* file)
{

    //  printf("want to allocate size=%d, num=%d\n",elem_size,elem_num);

    if (elem_size * elem_num == 0)
        create_pointer = calloc(1, 1);
    else
        create_pointer = calloc(elem_size, elem_num);

    // if (elem_size * elem_num == 0)
    //   create_pointer = malloc(1);
    // else
    //   create_pointer = malloc(elem_size * elem_num);

    if (!create_pointer) {
        printf("CREATE: could not allocate memory %d size %d elements at line %d, file %s.\n",
            elem_size, elem_num, line, file);
        exit(0);
    }
    //   for(i = 0; i<10; i++) j = random();
    //  printf("create_function, return%p\n",create_pointer);
    return create_pointer;
}

void free_function(void* pnt)
{
    create_pointer = pnt;
    //  printf("free_function, pnt=%p",create_pointer);
    if (create_pointer)
        free(create_pointer);
    //   for(i = 0; i<100; i++) j = random();
    //  printf("  free\n");
    create_pointer = 0;
}

std::string take_allocated_string(char* text)
{
    std::string value;
    if (text) {
        value = text;
    }
    RELEASE(text);
    return value;
}

void initialize_buffers()
{
    return;
}

unsigned char encrypt_line_lp[1000];
// Obfuscates len bytes of line in place via bit-rotation into bytes 32..159 (input is reduced to
// 7 bits; max 1000 bytes).
void encrypt_line(unsigned char* line, int len)
{
    unsigned char k1, k2;
    int tmp;
    /*static*/ unsigned char* lp = encrypt_line_lp;

    for (tmp = 0; tmp < len; tmp++)
        if (line[tmp] > 127)
            line[tmp] -= 128;

    for (tmp = 0; tmp < len - 1; tmp++) {
        k1 = (line[tmp] * 16); // here was *32...
        k2 = (line[tmp + 1] / 8);
        lp[tmp] = (k1 + k2) & 127;
        lp[tmp] += 32;
        //    printf("encoding: '%c' %d %d '%c'%d\n",line[tmp],k1,k2 ,lp[tmp],lp[tmp]);
    }
    k1 = (line[len - 1] * 16);
    k2 = (line[0] / 8);
    // k2 = 0;
    lp[len - 1] = (k1 + k2) & 127;
    lp[len - 1] += 32;
    //  printf("e-encoding: '%c' %d %d '%c'%d\n",line[len-1],k1,k2 ,lp[len-1],lp[len-1]);

    for (tmp = 0; tmp < len; tmp++)
        line[tmp] = lp[tmp];
}

unsigned char decrypt_line_line[1000];
// Reverses encrypt_line() on len bytes of lp in place (max 1000 bytes).
void decrypt_line(unsigned char* lp, int len)
{
    unsigned char k1, k2;
    int tmp;
    /*static*/ unsigned char* line = decrypt_line_line;

    k1 = ((lp[len - 1] - 32) * 8);
    // k1 = 0;
    k2 = ((lp[0] - 32) / 16);
    line[0] = (k1 + k2) & 127;
    //  printf("d-decoding: '%c'%d %d %d '%c'%d\n",lp[0],lp[0],k1,k2 ,line[0],line[0]);
    for (tmp = 1; tmp < len; tmp++) {
        k1 = ((lp[tmp - 1] - 32) * 8);
        k2 = ((lp[tmp] - 32) / 16); // here was /32
        line[tmp] = (k1 + k2) & 127;
        //    printf("decoding: '%c'%d %d %d '%c'%d\n",lp[tmp],lp[tmp],k1,k2 ,line[tmp],line[tmp]);
    }

    for (tmp = 0; tmp < len; tmp++)
        lp[tmp] = line[tmp];
}

char* strcpy_lang(char* str1, const char* str2, byte freq, int maxlen)
{
    int i, len;

    len = strlen(str2);
    if (len > maxlen)
        len = maxlen;

    for (i = 0; i < len; i++) {
        if ((number(1, 100) > freq) && isalpha(str2[i])) {
            if (isupper(str2[i]))
                str1[i] = number(65, 90);
            else
                str1[i] = number(97, 122);
        } else
            str1[i] = str2[i];
    }
    str1[i] = 0;

    return str1;
}

void reshuffle(int* arr, int len)
{
    int tmp, tmp2, num;
    int newarr[255];
    char flags[255];

    if (len >= 255) {
        len = 254;
        log("Reshuffle called for more than 255 elements.");
    }

    for (tmp = 0; tmp < len; tmp++)
        flags[tmp] = 1;

    for (tmp = 0; tmp < len; tmp++) {
        num = 1 + number(0, len - tmp - 1);
        for (tmp2 = 0; (tmp2 < len) && num; tmp2++)
            num -= flags[tmp2];
        if (tmp2 >= len + 1) {
            tmp2 = len - 1;
            log("trouble in reshuffle.");
        }
        flags[tmp2 - 1] = 0;
        newarr[tmp] = arr[tmp2 - 1];
    }
    for (tmp = 0; tmp < len; tmp++)
        arr[tmp] = newarr[tmp];
    return;
}

/*
 * Can character see at all?
 */
int CAN_SEE(const struct char_data* sub)
{
    return can_see_in_room(*sub, sub->in_room);
}

bool can_see_in_room(const char_data& viewer, int real_room)
{
    if (real_room == NOWHERE) {
        return false;
    }
    if (IS_AFFECTED(&viewer, AFF_BLIND) || PLR_FLAGGED(&viewer, PLR_WRITING)) {
        return false;
    }
    if (IS_SHADOW(&viewer)) {
        return true;
    }
    if (IS_LIGHT(real_room)) {
        return true;
    }

    const bool outdoors = !IS_SET(world[real_room].room_flags, INDOORS);
    const bool sees_by_moon
        = outdoors && IS_AFFECTED(&viewer, AFF_MOONVISION) && weather_info.moonlight;
    return IS_AFFECTED(&viewer, AFF_INFRARED) || PRF_FLAGGED(&viewer, PRF_HOLYLIGHT) || sees_by_moon;
}

/*
 * Can subject see character "obj"?  Returns 0 if sub
 * cannot see obj, and 1 if sub can see obj.  CAN_SEE
 * is called way too many times.  From testing, it's
 * called three times for a kill command.
 */
int CAN_SEE(struct char_data* sub, struct char_data* obj, int light_mode)
{
    int tmp;

    if (!obj)
        return CAN_SEE(sub);
    if ((sub) == (obj))
        return 1;
    if (PLR_FLAGGED(sub, PLR_WRITING))
        return 0;

    /*
     * If you aren't in the same room as it, and it's an NPC,
     * you can't see it, unless it's the guardian angel.
     */
    if (GET_LEVEL(sub) < LEVEL_IMMORT && sub->in_room != obj->in_room && IS_NPC(obj) && strcmp(GET_NAME(obj), "Guardian angel"))
        return 0;

    if (IS_SHADOW(obj) || IS_SHADOW(sub)) {
        if ((sub->specials.fighting == obj) || (obj->specials.fighting == sub))
            return 1;
        if (!(!IS_NPC(sub) && PRF_FLAGGED((sub), PRF_HOLYLIGHT)) && (GET_PERCEPTION(sub) * GET_PERCEPTION(obj) < number(1, 10000)))
            return 0;
    }

    /*
     * Light/physical dependent stuff in here: shadows can
     * see though physical objects (hence see hidden players)
     * and don't worry about light sources.
     */
    if (!(IS_SHADOW(sub))) {
        if (GET_HIDING(obj)) {
            /* mobs have a 10% chance to simply not see people that sneak in */
            if (IS_NPC(sub) && IS_SET(obj->specials2.hide_flags, HIDING_SNUCK_IN) && !number(0, 9) && !IS_NPC(obj)) {
                act("$n glances directly at you, but doesn't seem to notice "
                    "your presence.",
                    FALSE, sub, 0, obj, TO_VICT);
                return 0;
            } else
                tmp = see_hiding(sub);
            if ((tmp < GET_HIDING(obj)) && !(!IS_NPC(sub) && PRF_FLAGGED((sub), PRF_HOLYLIGHT))) {
                return 0;
            }
        }

        if (!light_mode) {
            if (!IS_LIGHT((obj)->in_room) && !IS_AFFECTED((sub), AFF_INFRARED) && !(!IS_NPC(sub) && PRF_FLAGGED((sub), PRF_HOLYLIGHT)) && !(OUTSIDE(sub) && IS_AFFECTED((sub), AFF_MOONVISION) && weather_info.moonlight))
                return 0;
        }
    }
    /* End light/physical dependent stuff */

    /* If obj has an invis level, you can't see it unless you're >= that level */
    if ((GET_LEVEL(sub) < GET_INVIS_LEV(obj)) && !IS_NPC(obj))
        return 0;

    /* Blinded players don't see anything */
    if (IS_AFFECTED((sub), AFF_BLIND))
        return 0;

    /* You can't see invisible objects; unless you're an imm with HOLYLIGHT */
    if (IS_AFFECTED((obj), AFF_INVISIBLE))
        if (!(!IS_NPC(sub) && PRF_FLAGGED((sub), PRF_HOLYLIGHT)))
            return 0;

    /* Ok, noone can see if they are sleeping :) */
    if (GET_POS((sub)) <= POSITION_SLEEPING)
        return 0;

    return 1;
}

/*
 * If a character is affected by the detect hidden spell,
 * can they sense a hidden character?  Returns 1 if sub
 * can see obj, returns 0 otherwise.
 */
int can_sense(const char_data* sub, const char_data* obj)
{
    if (!IS_AFFECTED((sub), AFF_DETECT_HIDDEN) || GET_PERCEPTION(obj) <= 0)
        return 0;

    if (30 + (GET_PROF_LEVEL(PROF_CLERIC, sub) * 3) > (100 - GET_PERCEPTION(obj) * GET_PERCEPTION(sub) / 100 + GET_HIDING(obj) / 4))
        return 1;
    else
        return 0;
}

int CAN_SEE_OBJ(const char_data* sub, const obj_data* obj)
{
    if (!sub || !obj)
        return 0;

    if (IS_SHADOW(sub))
        if (IS_SET((obj)->obj_flags.extra_flags, ITEM_MAGIC) || IS_SET((obj)->obj_flags.extra_flags, ITEM_WILLPOWER))
            return 1;
        else
            return 0;

    if ((!IS_SET((obj)->obj_flags.extra_flags, ITEM_INVISIBLE) || IS_AFFECTED((sub), AFF_DETECT_INVISIBLE)) && CAN_SEE(sub))
        return 1;

    return 0;
}

/* moved from utils.h */
int CAN_GO(const struct char_data* ch, int door)
{
    if ((EXIT(ch, door) && (EXIT(ch, door)->to_room != NOWHERE)) && (!(IS_SHADOW(ch) ? (IS_SET(EXIT(ch, door)->exit_info, EX_DOORISHEAVY) && IS_SET(EXIT(ch, door)->exit_info, EX_CLOSED)) : IS_SET(EXIT(ch, door)->exit_info, EX_CLOSED)) || IS_SET(EXIT(ch, door)->exit_info, EX_ISBROKEN)))
        return 1;

    return 0;
}

int get_confuse_modifier(const struct char_data* ch)
{
    struct affected_type* aff;
    int modifier = 0;

    if (IS_AFFECTED(ch, AFF_CONFUSE))
        for (aff = ch->affected; aff; aff = aff->next)
            if (aff->type == SPELL_CONFUSE)
                modifier = aff->duration * 2 - 10;

    return modifier;
}

int get_power_of_arda(const struct char_data* ch)
{
    struct affected_type* aff;
    int sun_mod;

    aff = affected_by_spell(ch, SPELL_ARDA);
    if (aff)
        sun_mod = aff->modifier / 25;
    else
        sun_mod = 0;

    return sun_mod;
}

// Bug: divides by GET_CON_BASE(ch) with no zero guard; affect_total() clamps abilities.con only
// to >= 0 (GET_STR_BASE maps 0 to -1, and dex is clamped to >= 1).
int has_critical_stat_damage(const struct char_data* ch)
{
    if (((GET_STR(ch) * 100) / GET_STR_BASE(ch) < 30) || ((GET_DEX(ch) * 100) / GET_DEX_BASE(ch) < 30) || ((GET_CON(ch) * 100) / GET_CON_BASE(ch) < 30))
        return 1;
    else
        return 0;
}

int can_breathe(const struct char_data* ch)
{
    int result;

    result = 1;
    if (world[ch->in_room].sector_type == SECT_UNDERWATER) {
        result = 0;
        if (IS_AFFECTED(ch, AFF_BREATHE) || IS_SHADOW(ch) || (GET_RACE(ch) == RACE_UNDEAD))
            result = 1;
    }
    if (world[ch->in_room].sector_type == SECT_WATER_NOSWIM && !(can_swim(ch)))
        result = 0;

    return result;
}

/*
 * Return the string corresponding to the "nth" number.
 * I.e., if n is 1, then the string is "1st", if n is 2
 * the string is "2nd", and so on.
 *
 * This string is dynamically allocated and must be freed
 * by the caller.
 */
char* nth(int n)
{
    char *s, *r;
    char* first = "st";
    char* second = "nd";
    char* third = "rd";
    char* other = "th";

    // Bug: checks n == 11/12/13 instead of n % 100, formatting 111..113 as 111st/112nd/113rd.
    if (n == 11 || n == 12 || n == 13)
        s = other;
    else {
        switch (n % 10) {
        case 1:
            s = first;
            break;
        case 2:
            s = second;
            break;
        case 3:
            s = third;
            break;
        default:
            s = other;
        }
    }

    asprintf(&r, "%d%s", n, s);

    return r;
}

void day_to_str(const struct time_info_data* loc_time_info, char* str)
{
    char* s;
    int day;
    extern char* month_name[];

    day = loc_time_info->day + 1; /* day in [1..35] */

    s = nth(day);

    sprintf(str, "the %s day of %s", s, month_name[(int)loc_time_info->month]);

    free(s);
}

int find_player_in_table(const char* name, int idnum)
{
    int i;

    for (i = 0; i <= top_of_p_table; i++)
        if (((idnum < 0) && (!str_cmp((player_table + i)->name, name))) || ((player_table + i)->idnum == idnum))
            break;

    if ((i > top_of_p_table) || (IS_SET((player_table + i)->flags, PLR_DELETED)))
        return -1;

    return i;
}

// The ID alone is not enough: a few old characters share one.
char_data* find_playing_char(int idnum, std::string_view name)
{
    extern descriptor_data* descriptor_list;

    for (const descriptor_data* connection = descriptor_list; connection != nullptr; connection = connection->next) {
        char_data* character = connection->character;
        if (character == nullptr || connection->connected != CON_PLYNG || character->specials2.idnum != idnum) {
            continue;
        }

        // A switched immortal plays a mob, which is nobody's character.
        if (IS_NPC(character)) {
            continue;
        }

        const char* playing_name = GET_NAME(character);
        if (ascii::equals_ignoring_case(playing_name, name)) {
            return character;
        }
    }

    return nullptr;
}

void set_mental_delay(struct char_data* ch, int value)
{
    if (!GET_MENTAL_DELAY(ch))
        set_fighting(ch, 0);

    GET_MENTAL_DELAY(ch) += value;
}

int universal_list_counter = 0;
int used_in_universal_list = 0;

/*
 * Takes the address of a linked list of universal_list structures
 * and its associated pool list and adds a new item at the beginning.
 * If a free universal_list structure is available in the pool it is
 * removed and returned.  If not, a new structure is created and
 * returned. Counts are kept of the number of universal list
 * structures created and the number in current use.
 */

struct universal_list*
pool_to_list(struct universal_list** list, struct universal_list** head)
{
    struct universal_list* tmplist;

    if (*head) {
        tmplist = *head;
        *head = tmplist->next;
        used_in_universal_list++;
    } else {
        CREATE1(tmplist, universal_list);
        universal_list_counter++;
        used_in_universal_list++;
    }

    tmplist->next = *list;
    *list = tmplist;

    return tmplist;
}

// Unlinks body from *list and frees it directly (does not return it to *head).
// Bug: dereferences (*list)->next if *list == nullptr and frees body even if not found in *list.
void from_list_to_pool(universal_list** list, universal_list** head, universal_list* body)
{
    if (*list == body) {
        *list = body->next;
    } else {
        universal_list* tmplist = NULL;
        for (tmplist = *list; tmplist->next; tmplist = tmplist->next) {
            if (tmplist->next == body) {
                break;
            }
        }

        if (tmplist->next == body) {
            tmplist->next = body->next;
        }
    }

    /* Thus not putting universal lists into a pool, but freeing the memory */
    used_in_universal_list--;
    universal_list_counter++; /* added because we are freeing body */

    freed_log::note_freed(body);
    free(body);
}

/* The RESIST_* an attack is resisted as. Weapon damage types and archery have no skills[]
   row of their own and all count as physical. */
int resist_type_for_attack(int attack_type)
{
    extern skill_data skills[];

    if (((attack_type >= TYPE_HIT) && (attack_type <= TYPE_CRUSH)) || (attack_type == SKILL_ARCHERY))
        return RESIST_PHYS;

    if ((attack_type >= 0) && (attack_type < MAX_SKILLS))
        return skills[attack_type].resist;

    return RESIST_NONE;
}

// Returns true for weapon damage types (TYPE_HIT..TYPE_CRUSH) and SKILL_ARCHERY, which still
// check their legacy skills[].skill_spec slot before their physical resistance element.
static bool uses_legacy_weapon_spec(int attack_type)
{
    return ((attack_type >= TYPE_HIT) && (attack_type <= TYPE_CRUSH))
        || (attack_type == SKILL_ARCHERY);
}

// Returns 1 if victim resists attack_type, -1 if vulnerable, or 0 if neither.
// - If matched_resist_type is non-null, writes the RESIST_* bit that decided the result so the
//   caller reads the magnitude of the matched element.
// - Weapon types and archery check their legacy skills[].skill_spec bit first, deliberately
//   (fixing it changes 46 live mobs; see docs/systems/magic-system.md), then check
//   resist_type_for_attack(). No legacy bit carries a magnitude, so a hit decided by one uses
//   the flat rule.
int check_resistances(const char_data* victim, int attack_type, int* matched_resist_type)
{
    extern skill_data skills[];

    const int resist_type = resist_type_for_attack(attack_type);
    int matched = resist_type;
    int result = 0;

    if (uses_legacy_weapon_spec(attack_type)) {
        const int legacy_spec = skills[attack_type].skill_spec;
        if (legacy_spec != resist_type) {
            if (IS_RESISTANT(victim, legacy_spec)) {
                matched = legacy_spec;
                result = 1;
            } else if (IS_VULNERABLE(victim, legacy_spec)) {
                matched = legacy_spec;
                result = -1;
            }
        }
    }

    if (result == 0) {
        if (IS_RESISTANT(victim, resist_type))
            result = 1;
        else if (IS_VULNERABLE(victim, resist_type))
            result = -1;
    }

    if (matched_resist_type)
        *matched_resist_type = matched;

    return result;
}

std::string object_version_text(int version)
{
    if (version == 0)
        return "none";
    return std::to_string(version > 0 ? version : -version) + (version > 0 ? " (on)" : " (off)");
}

int count_object_enchants(const obj_data* obj)
{
    int count = 0;
    for (int i = 0; i < MAX_OBJ_ENCHANT; i++)
        if (obj->enchants[i].type != ENCHANT_NONE)
            count++;
    return count;
}

std::string object_enchants_text(const obj_data* obj)
{
    std::string text;
    for (int i = 0; i < MAX_OBJ_ENCHANT; i++) {
        const obj_enchant_type& enchant = obj->enchants[i];
        if (enchant.type == ENCHANT_NONE)
            continue;
        if (!text.empty())
            text += ", ";
        text += enchant.type == ENCHANT_OB ? "ob" : "unknown";
        text += (enchant.amount < 0 ? " " : " +") + std::to_string(enchant.amount);
        text += enchant.align == ENCHANT_ALIGN_GOOD ? " (good)" : enchant.align == ENCHANT_ALIGN_EVIL ? " (evil)" : " (neutral)";
    }
    return text.empty() ? "none" : text;
}

/* ENCHANT_OB is the enchant weapon spell, and this is the spell's own test. */
bool object_takes_enchant(const obj_data* obj, const obj_enchant_type& enchant)
{
    if (enchant.type != ENCHANT_OB)
        return false;
    if (obj->obj_flags.type_flag != ITEM_WEAPON || IS_SET(obj->obj_flags.extra_flags, ITEM_MAGIC))
        return false;
    for (int i = 0; i < MAX_OBJ_AFFECT; i++)
        if (obj->affected[i].location != APPLY_NONE)
            return false;
    return true;
}

/* Puts the enchant's effect on the object; the caller has asked object_takes_enchant. */
void apply_object_enchant(obj_data* obj, const obj_enchant_type& enchant)
{
    if (enchant.type != ENCHANT_OB)
        return;
    SET_BIT(obj->obj_flags.extra_flags, ITEM_MAGIC);
    obj->affected[0].location = APPLY_OB;
    obj->affected[0].modifier = enchant.amount;
    if (enchant.align == ENCHANT_ALIGN_GOOD)
        SET_BIT(obj->obj_flags.extra_flags, ITEM_ANTI_EVIL);
    else if (enchant.align == ENCHANT_ALIGN_EVIL)
        SET_BIT(obj->obj_flags.extra_flags, ITEM_ANTI_GOOD);
}

bool record_object_enchant(obj_data* obj, const obj_enchant_type& enchant)
{
    for (int i = 0; i < MAX_OBJ_ENCHANT; i++)
        if (obj->enchants[i].type == ENCHANT_NONE) {
            obj->enchants[i] = enchant;
            return true;
        }
    return false;
}

// Refreshes a saved object copy from proto when proto->obj_flags.version > 0 and differs.
// - Copies extra_flags (preserving ITEM_BROKEN), bitvector, affected[], and version from proto.
// - Leaves runtime state (contents, timer, loaded_by) untouched.
// - Re-applies recorded enchants[] that still pass object_takes_enchant(), clearing any that fail.
// - Returns true if refreshed, false otherwise.
bool refresh_object_to_prototype_version(obj_data* obj, const obj_data* proto)
{
    const int proto_version = proto->obj_flags.version;
    if (proto_version <= 0 || obj->obj_flags.version == proto_version)
        return false;

    const long broken = obj->obj_flags.extra_flags & ITEM_BROKEN;
    obj->obj_flags.extra_flags = proto->obj_flags.extra_flags | broken;
    obj->obj_flags.bitvector = proto->obj_flags.bitvector;
    for (int i = 0; i < MAX_OBJ_AFFECT; i++)
        obj->affected[i] = proto->affected[i];
    obj->obj_flags.version = proto_version;

    for (int i = 0; i < MAX_OBJ_ENCHANT; i++) {
        if (obj->enchants[i].type == ENCHANT_NONE)
            continue;
        if (object_takes_enchant(obj, obj->enchants[i]))
            apply_object_enchant(obj, obj->enchants[i]);
        else
            obj->enchants[i] = obj_enchant_type {};
    }
    return true;
}

/*
 * Show 'target' to 'observer' if 'observer' can see 'target'.
 * Enemies are shown as starred races, colored by 'observer's
 * enemy color preference.  If 'target' is a recruited orc mob,
 * it will show up as an enemy.
 *
 * If 'capitalize' is true, then we attempt to capitalize the
 * final string.  If 'force_visible' is true, then we assume
 * that 'observer' can see 'target' even if they fail CAN_SEE.
 * force_visible is notably used by global communications,
 * where we always want everyone to appear visible.
 *
 * NOTE: It is the responsibility of the -caller- to preserve
 * any color settings in a string where PERS is used!
 */
char* PERS(struct char_data* target, struct char_data* observer,
    int capitalize, int force_visible)
{
    static char name[128];

    if (CAN_SEE(observer, target) || force_visible) {
        if (other_side(observer, target)) {
            snprintf(name, 127, "%s%s%s",
                CC_USE(observer, COLOR_ENMY),
                pc_star_types[GET_RACE(target)],
                CC_NORM(observer));
        } else if (IS_NPC(target) && MOB_FLAGGED(target, MOB_ORC_FRIEND) && MOB_FLAGGED(target, MOB_PET) && other_side(target, observer)) {
            snprintf(name, 127, "%s%s%s",
                CC_USE(observer, COLOR_ENMY),
                pc_star_types[GET_RACE(target)],
                CC_NORM(observer));
        } else
            snprintf(name, 127, "%s", GET_NAME(target));

        name[127] = '\0';
    } else
        sprintf(name, "someone");

    // Note: CAP(name) never changes an enemy name; it starts with the COLOR_ENMY escape for
    // color users and otherwise with the '*' of pc_star_types[].
    if (capitalize)
        CAP(name);

    return name;
}

int has_alias(const char_data* host, const char* keyword)
{
    if (strstr(host->player.name, keyword)) {
        return 1;
    } else {
        return 0;
    }
}

