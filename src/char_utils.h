#pragma once

#include "base_utils.h"
#include "structs.h"

struct char_data;
struct obj_data;
struct weather_data;
struct room_data;
struct affected_type;

namespace utils {
typedef signed short sh_int;
typedef unsigned char byte;

bool is_pc(const char_data& character);

bool is_npc(const char_data& character);

bool is_mob_flagged(const char_data& mob, long flag);

bool is_player_flagged(const char_data& character, long flag);

bool is_preference_flagged(const char_data& character, long flag);

bool is_affected_by(const char_data& character, long skill_id);

affected_type* is_affected_by_spell(char_data& character, int skill_id);

int get_tactics(const char_data& character);

void set_tactics(char_data& character, int value);

int get_shooting(const char_data& character);

void set_shooting(char_data& character, int value);

int get_casting(const char_data& character);

void set_casting(char_data& character, int value);

int get_condition(const char_data& character, int index);

const char* get_name(const char_data& character);

// The name get_name_or_someone() gives a character without one.
inline constexpr const char* UNNAMED_CHARACTER_NAME = "<someone>";

// Returns character's name as get_name() does, or UNNAMED_CHARACTER_NAME when that is null or
// empty, such as for a character still being built; never null.
const char* get_name_or_someone(const char_data& character);

// Returns how many whole game hours (ticks) a mobile has been in the world at now; an age that
// starts later than now reads as 0. Meaningful only after set_mob_age_in_ticks() has set the
// mobile's age.
int get_mob_age_in_ticks(const char_data& mob, WorldClock::time_point now);

// Makes a mobile ticks game hours old at now, as if it had entered the world that long ago.
// ticks is zero or more.
void set_mob_age_in_ticks(char_data& mob, int ticks, WorldClock::time_point now);

const char* get_skill_name(const int skill_id);

int get_level_a(const char_data& character);

int get_level_legend_cap(const char_data& character);

int get_prof_level(int prof, const char_data& character);

void set_prof_level(int prof, char_data& character, sh_int value);

int get_prof_coof(int prof, const char_data& character);

int get_prof_points(int prof, const char_data& character);

int get_race(const char_data& character);

int get_highest_coeffs(const char_data& character);

// Returns a capped strength score to offset some of the unbalancing impacts of
// overly high strength scores.
int get_bal_strength(const char_data& character);

bool is_evil_race(const char_data& character);

int get_worn_weight(const char_data& character);

int get_encumbrance_weight(const char_data& character);

int get_encumbrance(const char_data& character);

int get_leg_encumbrance(const char_data& character);

int get_skill_penalty(const char_data& character);

int get_dodge_penalty(const char_data& character);

long get_idnum(const char_data& character);

int get_ranking_tier(int ranking);

int get_raw_skill(const char_data& character, int skill_index);

int get_skill(const char_data& character, int skill_index);

const char* get_skill_name(const int skill_id);

int get_raw_knowledge(const char_data& character, int skill_index);

int get_knowledge(const char_data& character, int skill_index);

int get_carry_weight_limit(const char_data& character);

int get_carry_item_limit(const char_data& character);

bool is_twohanded(const char_data& character);

bool is_shadow(const char_data& character);

bool is_race_good(const char_data& character);

bool is_race_evil(const char_data& character);

bool is_race_magi(const char_data& character);

bool is_race_good(int race);

bool is_race_evil(int race);

bool is_race_easterling(int race);

bool is_race_magi(int race);

bool is_race_haradrim(int race);

bool is_riding(const char_data& character);

bool is_ridden(const char_data& character);

int get_perception(const char_data& character);

int get_minimum_insight_perception(const char_data& character);

game_types::player_specs get_specialization(const char_data& character);

void set_specialization(char_data& character, game_types::player_specs value);

bool is_resistant(const char_data& character, int attack_group);

bool is_guardian(const char_data& character);

int get_energy_regen(const char_data& character);

int get_spirits(const char_data* character);

void add_spirits(char_data* character, int spirits);

void set_spirits(char_data* character, int spirits);

int get_max_moves(const char_data* character);

// Gets max hit points of a mobile
int get_max_hit(const char_data& character);
}
