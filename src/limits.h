/* ************************************************************************
 *   File: limits.h                                      Part of CircleMUD *
 *  Usage: header file: protoypes of functions in limits.c                 *
 *                                                                         *
 *  All rights reserved.  See license.doc for complete information.        *
 *                                                                         *
 *  Copyright (C) 1993 by the Trustees of the Johns Hopkins University     *
 *  CircleMUD is based on DikuMUD, Copyright (C) 1990, 1991.               *
 ************************************************************************ */

#ifndef LIMITS_H
#define LIMITS_H

struct char_data;
struct affected_type;

// Public procedures
// Returns mana gained per game hour for ch (PC stats/stance/professions or NPC level,
// modified by poison, hunger/thirst, low-level boost, and bonus mana regen).
float mana_gain(const char_data* ch);
// Returns character's flat bonus mana regen (points.mana_regen).
float get_bonus_mana_gain(const char_data* character);

// Returns hit points gained per game hour for ch.
float hit_gain(const char_data* ch);
// Returns character's bonus hit point regen (points.health_regen plus perception-scaled
// curing/restlessness/regeneration spell modifiers).
float get_bonus_hit_gain(const char_data* character);

// Returns movement points gained per game hour for ch.
float move_gain(const char_data* ch);
// Returns character's bonus move regen (points.move_regen plus perception-scaled
// curing/restlessness/vitality spell modifiers).
float get_bonus_move_gain(const char_data* character);
// int spirit_gain(const char_data* ch);

// Returns cumulative experience required to reach level (level * level * 1500).
int xp_to_level(int level);

// Initializes a new level-0 player character's starting stats, skills, gold, and conditions
// (promoting the character to LEVEL_IMPL if the player table was empty).
void do_start(struct char_data* ch);
// Runs do_start() and affect_total() for a level-0 character and sets load_room from race.
void finalize_new_character_start_state(struct char_data* ch);
// Sets ch's title to "the <Race>" (reallocating any previous title).
void set_title(struct char_data* ch);
/* The most experience a single award can bank. */
const int constexpr MAX_EXP_PER_GAIN = 7000;

/*
 * How much of a prospective award would actually be banked by gain_exp.
 * Callers that announce an award to the player should report this, not
 * the raw amount, so the number shown matches the experience received.
 */
int cap_exp_gain(int gain);
// Adds or removes experience for ch with per-call caps (+MAX_EXP_PER_GAIN / -10000) and
// immortal level guards, delegating to gain_exp_regardless().
void gain_exp(struct char_data* ch, int gain);
// Applies gain directly to a PC's experience (no-op for NPCs), advancing mini-levels/levels
// or applying level loss on negative gain and recalculating totals.
void gain_exp_regardless(struct char_data* ch, int gain);
// Adjusts ch's FULL, THIRST, or DRUNK condition (clamped to [0, 24]) and sends status messages
// when a condition reaches 0 (no-op for shadows or conditions set to -1).
void gain_condition(struct char_data* ch, int condition, int value);
// Advances ch's idle timer (AFK >3 min, void >8 min, force-rent/extract >28 min).
// Returns 1 if ch was extracted, 0 otherwise.
int check_idling(struct char_data* ch);
// Per-tick update pass over zone power, room/bleed tracks, reboot warnings, characters,
// and decaying/timed objects.
void point_update(void);
/* A decaying object drops what it holds where it was (point_update). */
void spill_decayed_contents(struct obj_data* j);
// Updates victim's position (FIGHTING, STANDING, STUNNED, INCAP, DEAD) from hit points and CON
// thresholds (defined in fight.cpp).
void update_pos(struct char_data* victim);
// Removes fame-war PK stat bonuses from ch and recalculates abilities.
// Bug: ignores pkaff, looks up SPELL_FAME_WAR via affected_by_spell(), and dereferences it
// without a null check.
void remove_fame_war_bonuses(struct char_data* ch, const struct affected_type* pkaff);

// Legacy level-based title table entry.
struct title_type {
    char* title_m; // Male title string.
    char* title_f; // Female title string.
    int exp; // Experience threshold for this title.
};

#endif /* LIMITS_H */
