/* This file deals with procedures relating to profs. */

#include "platdef.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "comm.h"
#include "db.h"
#include "handler.h"
#include "interpre.h"
#include "limits.h"
#include "profs.h"
#include "rots/character_creation/ability_rolls.h"
#include "rots/character_creation/maximum_pools.h"
#include "rots/character_creation/stat_rise.h"
#include "rots/class_catalog/profession_coefficient.h"
#include "rots/class_catalog/profession_points.h"
#include "rots/class_catalog/race_traits.h"
#include "rots/dice/random_source.h"
#include "rots/equipment_ratings/swing_speed.h"
#include "spells.h"
#include "structs.h"
#include "utils.h"
#include "warrior_spec_handlers.h"

#include "char_utils.h"
#include "account_management.h"
#include <algorithm>
#include <cmath>

#include <iostream>
#include <sstream>
#include <string>

extern struct char_data* character_list;
extern int max_race_str[];
extern struct obj_data* object_list;

namespace {

// Returns true while an account-backed character is still in creation/login states so
// birth exploits and saves wait until character creation completes.
bool should_defer_account_backed_birth_persistence(const char_data* character)
{
    if (character == nullptr || character->desc == nullptr || *character->desc->account_name == '\0')
        return false;

    switch (character->desc->connected) {
    case CON_QSEX:
    case CON_QRACE:
    case CON_QPROF:
    case CON_CREATE:
    case CON_CREATE2:
    case CON_COLOR:
    case CON_LATIN:
        return true;
    default:
        return false;
    }
}

}

namespace {
// Returns character's points in the four professions, with slot 0 zero.
rots::class_catalog::ProfessionPoints::Split get_profession_split(const char_data& character)
{
    rots::class_catalog::ProfessionPoints::Split split { };
    for (int prof = PROF_MAGE; prof <= MAX_PROFS; ++prof) {
        split[prof] = utils::get_prof_points(prof, character);
    }
    return split;
}

// Returns what character's maximum hit points, mana and movement follow from.
rots::character_creation::PoolSources get_pool_sources(const char_data& character)
{
    rots::character_creation::PoolSources sources;
    sources.race = GET_RACE(&character);
    sources.level = GET_LEVEL(&character);
    sources.mini_level = GET_MINI_LEVEL(&character);
    sources.constitution = GET_CON(&character);
    sources.intelligence = GET_INT(&character);
    sources.will = GET_WILL(&character);
    sources.base_hit = character.constabilities.hit;
    sources.base_mana = character.constabilities.mana;
    sources.base_move = character.constabilities.move;
    sources.mage_level = GET_PROF_LEVEL(PROF_MAGE, &character);
    sources.ranger_level = GET_PROF_LEVEL(PROF_RANGER, &character);
    // GET_RAW_SKILL reads 0 for body type 2, so only travelling counts there.
    sources.stealth_knowledge = GET_RAW_SKILL(&character, SKILL_STEALTH);
    sources.travelling_knowledge = GET_RAW_KNOWLEDGE(&character, SKILL_TRAVELLING);
    sources.is_defender = utils::get_specialization(character) == game_types::PS_Defender;
    sources.points = get_profession_split(character);
    return sources;
}
} // end anonymous helper namespace

void draw_line(char* buf, int length)
{
    int k;
    char buff[81];

    for (k = 0; k < length; k++)
        buff[k] = '*';
    buff[k] = 0;
    strcat(buf, buff);
}

void draw_coofs(char* buf, const struct char_data* ch)
{
    char buf2[80];

    sprintf(buf, "\r\n"
                 "    0%%,      20%%,      40%%,      60%%,      80%%,      100%%"
                 "\n\r"
                 "    |         |         |         |         |         |\n\r");

    // A coefficient is at most 1303, whatever the points, so a line is at most 65 stars: 73 bytes
    // with its label and NUL in buf2[80].
    sprintf(buf2, "Mag: ");
    draw_line(buf2, GET_PROF_COOF(1, ch) / 20);
    strcat(buf, buf2);

    sprintf(buf2, "\n\rMys: ");
    draw_line(buf2, GET_PROF_COOF(2, ch) / 20);
    strcat(buf, buf2);

    sprintf(buf2, "\n\rRan: ");
    draw_line(buf2, GET_PROF_COOF(3, ch) / 20);
    strcat(buf, buf2);

    sprintf(buf2, "\n\rWar: ");
    draw_line(buf2, GET_PROF_COOF(4, ch) / 20);
    strcat(buf, buf2);
    strcat(buf, "\n\r\0");
}

void advance_level_prof(int prof, char_data* character)
{
    SET_PROF_LEVEL(prof, character, GET_PROF_LEVEL(prof, character) + 1);
    switch (prof) {
    case PROF_MAGE:
        GET_MAX_MANA(character) += 2;
        send_to_char("You feel more adept in magic!\n\r", character);
        break;
    case PROF_CLERIC: {
        send_to_char("Your spirit grows stronger!\n\r", character);

        // When the player's mystic level increases, scale their guardian if they are guardian spec.
        // Ensure that the guardian isn't healed to full in this case.
        if (utils::get_specialization(*character) == game_types::PS_Guardian) {
            int race_number = character->player.race;
            for (follow_type* follower = character->followers; follower; follower = follower->next) {
                int guardian_number = get_guardian_type(race_number, follower->follower);
                if (guardian_number != INVALID_GUARDIAN) {
                    bool restore_guardian_health = false;
                    extern int scale_guardian(int, const char_data*, char_data*, bool);
                    scale_guardian(guardian_number, character, follower->follower, restore_guardian_health);
                    break;
                }
            }
        }
    }

    break;
    case PROF_RANGER:
        send_to_char("You feel more agile!\n\r", character);
        break;
    case PROF_WARRIOR:
        send_to_char("You have become better at combat!\n\r", character);
        break;
    }
}

namespace {
// Returns the sum of character's six base (constabilities) stats.
int get_statsum(const char_data& character)
{
    return character.constabilities.con + character.constabilities.intel + character.constabilities.wil + character.constabilities.dex + character.constabilities.str + character.constabilities.lea;
}

// Draws through number() and dice(), so library rules share the game's random stream.
class GameRandomSource final : public rots::dice::RandomSource {
public:
    int next_int(int from, int to) override { return number(from, to); }
    int roll_dice(int count, int sides) override { return dice(count, sides); }
    double unit() override { return number(); }
};

// Raises one base and current ability of character by one, and tells the player and the exploits.
void raise_ability(char_data* character, signed char char_ability_data::*ability, const char* message, const char* record)
{
    send_to_char(message, character);
    add_exploit_record(EXPLOIT_STAT, character, GET_LEVEL(character), record);
    ++(character->constabilities.*ability);
    ++(character->tmpabilities.*ability);
}

// Rolls for a permanent +1 base stat increase on level-up above level 6.
void check_stat_increase(char_data* character)
{
    using rots::character_creation::RaisedAbility;

    if (!character)
        return;

    rots::character_creation::ProfessionCoefficients coefficients { };
    for (int profession = PROF_MAGE; profession <= MAX_PROFS; ++profession) {
        coefficients[profession] = utils::get_prof_coof(profession, *character);
    }

    GameRandomSource random;
    const RaisedAbility raised = rots::character_creation::roll_stat_rise(
        random, GET_LEVEL(character), get_statsum(*character), GET_RACE(character), coefficients);
    switch (raised) {
    case RaisedAbility::NONE:
        break;
    case RaisedAbility::STRENGTH:
        raise_ability(character, &char_ability_data::str, "Great strength flows through you!\n", "+1 str");
        break;
    case RaisedAbility::DEXTERITY:
        raise_ability(character, &char_ability_data::dex, "Your hands feel quicker!\n", "+1 dex");
        break;
    case RaisedAbility::WILL:
        raise_ability(character, &char_ability_data::wil, "You feel your mental resolve harden!\n", "+1 will");
        break;
    case RaisedAbility::INTELLIGENCE:
        raise_ability(character, &char_ability_data::intel, "Your intelligence has improved!\n", "+1 int");
        break;
    case RaisedAbility::CONSTITUTION:
        raise_ability(character, &char_ability_data::con, "You feel much more health!\n", "+1 con");
        break;
    case RaisedAbility::LEARNING:
        raise_ability(character, &char_ability_data::lea, "You seem more learned!\n", "+1 learn");
        break;
    }
}
} // end anonymous helper namespace

// Sends milestone unlock hints when reaching level 6, 12, 20, or 30.
void check_for_special_levels(const char_data* character)
{
    switch (GET_LEVEL(character)) {
    case 6:
        send_to_char("You are now able to see your statistics and reroll them!\n\rType stat to see your current statistics or type tell angel reroll to change them.\n\r", character);
        break;
    case 12:
        send_to_char("You are now able to pick a specialization!\n\rSee man spec all.\n\r", character);
        break;
    case 20:
        send_to_char("You are now able to set your title!\n\rSee man gen title.\n\r", character);
        break;
    case 30:
        send_to_char("You are now a legend character!\n\rSee man gen legend.\n\r", character);
        break;
    default:
        break;
    }
}

void advance_level(char_data* character)
{
    const bool defer_account_birth_persistence = should_defer_account_backed_birth_persistence(character);

    send_to_char("You feel more powerful!\n\r", character);

    if (GET_LEVEL(character) >= LEVEL_IMMORT) {
        for (int condition_index = 0; condition_index < 3; condition_index++) {
            GET_COND(character, condition_index) = (unsigned char)-1;
        }
        GET_RACE(character) = RACE_GOD;
    }

    sprintf(buf, "%s advanced to level %d", GET_NAME(character), GET_LEVEL(character));
    mudlog(buf, BRF, std::max(LEVEL_IMMORT, GET_INVIS_LEV(character)), TRUE);

    /* log following levels in exploits */
    if (!defer_account_birth_persistence && ((GET_LEVEL(character) == 6) || ((GET_LEVEL(character) > 6) && !(GET_LEVEL(character) % 5))))
        add_exploit_record(EXPLOIT_LEVEL, character, GET_LEVEL(character), NULL);

    /* add birth exploit */
    if (!defer_account_birth_persistence && GET_LEVEL(character) == 1) {
        add_exploit_record(EXPLOIT_BIRTH, character, 0, NULL);
    }

    if (GET_LEVEL(character) > 5 && GET_MAX_MINI_LEVEL(character) < 600) {
        GET_REROLLS(character)
        ++;
        roll_abilities(character, 80, 93);
    }

    if (GET_MAX_MINI_LEVEL(character) < GET_MINI_LEVEL(character)) {
        check_stat_increase(character);
    }

    check_for_special_levels(character);

    character->update_available_practice_sessions();

    if (!defer_account_birth_persistence)
        save_char(character, NOWHERE, 0);
}

// Rolls character's six base abilities, whose sum before the race's modifiers is from min_sum to
// max_sum, then recalculates its abilities and refills its current ones.
void roll_abilities(char_data* character, int min_sum, int max_sum)
{
    char stats[256];

    GameRandomSource random;
    const rots::class_catalog::ProfessionPoints::Split points = get_profession_split(*character);
    const rots::character_creation::BaseAbilities rolled = rots::character_creation::roll_base_abilities(
        random, points, GET_RACE(character), { min_sum, max_sum });
    character->constabilities.str = static_cast<signed char>(rolled.strength);
    character->constabilities.intel = static_cast<signed char>(rolled.intelligence);
    character->constabilities.wil = static_cast<signed char>(rolled.will);
    character->constabilities.dex = static_cast<signed char>(rolled.dexterity);
    character->constabilities.con = static_cast<signed char>(rolled.constitution);
    character->constabilities.lea = static_cast<signed char>(rolled.learning);

    if (character->player.level > 1) {
        const char_ability_data& abils = character->constabilities;
        const char* character_name = utils::get_name(*character);
        sprintf(stats, "STATS: %s rolled  %d %d %d %d %d %d",
            character_name, abils.str, abils.intel,
            abils.wil, abils.dex,
            abils.con, abils.lea);
        log(stats);
    }

    recalc_abilities(character);

    character->tmpabilities = character->abilities;
}

/* This is called whenever some of person's stats/level change */
// Recomputes a PC's derived abilities, max HP/mana/move, and weapon energy regeneration.
void recalc_abilities(char_data* character)
{
    int tmp, tmp2, dex_speed;
    struct obj_data* weapon;

    if (!IS_NPC(character)) {
        character->abilities.str = character->constabilities.str;
        character->abilities.lea = character->constabilities.lea;
        character->abilities.intel = character->constabilities.intel;
        character->abilities.wil = character->constabilities.wil;
        character->abilities.dex = character->constabilities.dex;
        character->abilities.con = character->constabilities.con;

        const rots::character_creation::MaximumPools maximums
            = rots::character_creation::maximum_pools(get_pool_sources(*character));
        character->abilities.hit = maximums.hit;
        character->abilities.mana = static_cast<sh_int>(maximums.mana);
        character->abilities.move = static_cast<sh_int>(maximums.move);

        character->tmpabilities.hit = std::min(character->tmpabilities.hit, character->abilities.hit);
        character->tmpabilities.mana = std::min(character->tmpabilities.mana, character->abilities.mana);
        character->tmpabilities.move = std::min(character->tmpabilities.move, character->abilities.move);

        weapon = character->equipment[WIELD];
        if (weapon) {
            if (GET_OBJ_WEIGHT(weapon) == 0) {
                // Clamp zero-weight weapons to 1 to avoid dividing by zero below.
                GET_OBJ_WEIGHT(weapon) = 1;
                sprintf(buf, "SYSERR: 0 weight weapon");
                mudlog(buf, NRM, LEVEL_GOD, TRUE);
            }

            int bulk = weapon->get_bulk();
            character->specials.null_speed = 3 * GET_DEX(character) + 2 * (GET_RAW_SKILL(character, SKILL_ATTACK) + GET_RAW_SKILL(character, SKILL_STEALTH) / 2) / 3 + 100;

            character->specials.str_speed = rots::equipment_ratings::weapon_swing_speed(GET_BAL_STR(character), GET_OBJ_WEIGHT(weapon), bulk);

            if (IS_TWOHANDED(character)) {
                character->specials.str_speed *= 2;
            }

            /* Dex adjustment by Fingol */
            if (bulk < 4) {
                dex_speed = rots::equipment_ratings::weapon_swing_speed(GET_DEX(character), GET_OBJ_WEIGHT(weapon), bulk);

                tmp2 = (character->specials.str_speed * bulk / 5) + (dex_speed * (5 - bulk) / 5);

                character->specials.str_speed = std::max(character->specials.str_speed, tmp2);
            }

            tmp = rots::equipment_ratings::combined_swing_speed(character->specials.str_speed, character->specials.null_speed);

            game_types::weapon_type w_type = weapon->get_weapon_type();
            GET_ENE_REGEN(character) = rots::class_catalog::doubled_square_root_coefficient(tmp / 100) / 20;

            // Custom energy regen based on race, etc.
            if (GET_RACE(character) == RACE_DWARF && weapon_skill_num(w_type) == SKILL_AXE) {
                GET_ENE_REGEN(character) += std::min(GET_ENE_REGEN(character) / 10, 10);
            } else if (GET_RACE(character) == RACE_HARADRIM && weapon_skill_num(w_type) == SKILL_SPEARS) {
                GET_ENE_REGEN(character) += std::min(GET_ENE_REGEN(character) / 20, 20);
            }

            // weapon masters get bonus attack speed with some weapons.
            player_spec::weapon_master_handler weapon_master(character);
            character->points.ENE_regen *= weapon_master.get_attack_speed_multiplier();

        } else {
            GET_ENE_REGEN(character) = 60 + 5 * GET_DEX(character);

            // No racial unarmed speed override currently applied here.
        }
    }
}
