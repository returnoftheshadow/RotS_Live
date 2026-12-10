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
// Returns mana gained per game hour for ch.
float mana_gain(const char_data* ch);
// Returns character's bonus mana regeneration per game hour.
float get_bonus_mana_gain(const char_data* character);

// Returns hit points gained per game hour for ch.
float hit_gain(const char_data* ch);
// Returns character's bonus hit point regeneration per game hour.
float get_bonus_hit_gain(const char_data* character);

// Returns movement points gained per game hour for ch.
float move_gain(const char_data* ch);
// Returns character's bonus movement regeneration per game hour.
float get_bonus_move_gain(const char_data* character);
// int spirit_gain(const char_data* ch);

// Returns cumulative experience required to reach level.
int xp_to_level(int level);

// Initializes a newly created player character's starting state and brings them to level 1.
void do_start(struct char_data* ch);
// Finishes one-time start initialization and starting room assignment for a new character.
void finalize_new_character_start_state(struct char_data* ch);
// Sets ch's title to their default racial title, replacing any existing title.
void set_title(struct char_data* ch);
/* The most experience a single award can bank. */
const int constexpr MAX_EXP_PER_GAIN = 7000;

/*
 * How much of a prospective award would actually be banked by gain_exp.
 * Callers that announce an award to the player should report this, not
 * the raw amount, so the number shown matches the experience received.
 */
int cap_exp_gain(int gain);
// Awards or deducts experience for ch subject to normal per-call limits and level rules.
void gain_exp(struct char_data* ch, int gain);
// Adjusts a PC's experience directly without gain_exp() caps, applying any level changes
// (no-op for NPCs).
void gain_exp_regardless(struct char_data* ch, int gain);
// Adjusts a character condition (FULL, THIRST, or DRUNK) by value and notifies ch on thresholds.
void gain_condition(struct char_data* ch, int condition, int value);
// Advances ch's idle timer and applies idle transitions. Returns non-zero if ch was extracted.
int check_idling(struct char_data* ch);
// Runs the periodic game-hour world, character, and object maintenance pass.
void point_update(void);
/* A decaying object drops what it holds where it was (point_update). */
void spill_decayed_contents(struct obj_data* j);
// Recomputes victim's position from their current hit points (defined in fight.cpp).
void update_pos(struct char_data* victim);
// Removes fame-war PK stat bonuses from ch and recalculates abilities.
void remove_fame_war_bonuses(struct char_data* ch, const struct affected_type* pkaff);

// Legacy level-based title table entry.
struct title_type {
    char* title_m; // Male title string.
    char* title_f; // Female title string.
    int exp; // Experience threshold for this title.
};

#endif /* LIMITS_H */
