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

// Returns true if character is a player character.
bool is_pc(const char_data& character);

// Returns true if character is an NPC.
bool is_npc(const char_data& character);

// Returns true if character is an NPC backed by a mobile prototype.
bool is_mob(const char_data& character);

// Returns true if character is retired.
bool is_retired(const char_data& character);

// Returns true if mob is an NPC with the given mob flag set.
bool is_mob_flagged(const char_data& mob, long flag);

// Returns true if character is a PC with the given player flag set.
bool is_player_flagged(const char_data& character, long flag);

// Returns true if character has the given preference flag set.
bool is_preference_flagged(const char_data& character, long flag);

// Stub; always returns false.
bool is_player_mode_on(const char_data& character, long flag);

// Returns true if character has the given affect flag set.
bool is_affected_by(const char_data& character, long skill_id);

// Returns true if character is currently in combat.
const bool is_fighting(const char_data& character);

// Returns the first active affect matching skill_id on character, or nullptr.
affected_type* is_affected_by_spell(char_data& character, int skill_id);

// Returns the possessive pronoun ("his", "her", or "its") for character.
const char* his_or_her(const char_data& character);

// Returns the subject pronoun ("he", "she", or "it") for character.
const char* he_or_she(const char_data& character);

// Returns the object pronoun ("him", "her", or "it") for character.
const char* him_or_her(const char_data& character);

// Returns character's combat tactics stance (0 for NPCs).
int get_tactics(const char_data& character);

// Sets a PC's combat tactics stance (defaults to normal when <= 0; no-op for NPCs).
void set_tactics(char_data& character, int value);

// Returns character's archery shooting stance (0 for NPCs).
int get_shooting(const char_data& character);

// Sets a PC's shooting stance (defaults to normal when <= 0; no-op for NPCs).
void set_shooting(char_data& character, int value);

// Returns character's spellcasting pace (0 for NPCs).
int get_casting(const char_data& character);

// Sets a PC's casting pace (defaults to normal when <= 0; no-op for NPCs).
void set_casting(char_data& character, int value);

// Returns character's condition value for index in [0, 2], or 0 if out of range.
int get_condition(const char_data& character, int index);

// Sets character's condition value for index in [0, 2]; no-op if out of range.
void set_condition(char_data& character, int index, sh_int value);

// Returns a PC's player table index, or -1 for NPCs.
int get_index(const char_data& character);

// Returns character's display name (may be null).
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

// Returns the display name for skill_id.
const char* get_skill_name(const int skill_id);

// Returns character's level, capped at LEVEL_MAX for PCs.
int get_level_a(const char_data& character);

// Alias for get_level_a(); caps PC level at LEVEL_MAX.
int get_level_legend_cap(const char_data& character);

// Returns character's level, using softened legend scaling for PCs above LEVEL_MAX.
int get_level_b(const char_data& character);

// Returns character's level in profession prof (or overall level for NPCs and PROF_GENERAL).
int get_prof_level(int prof, const char_data& character);

// Returns the racial maximum profession level for character in profession prof.
int get_max_race_prof_level(int prof, const char_data& character);

// Sets a PC's profession level for prof (no-op for NPCs or PROF_GENERAL).
void set_prof_level(int prof, char_data& character, sh_int value);

// Returns character's race-adjusted profession coefficient (1000 = 100%) for prof.
int get_prof_coof(int prof, const char_data& character);

// Returns character's stored profession points for prof, or 0 if out of range.
int get_prof_points(int prof, const char_data& character);

// Returns character's race ID.
int get_race(const char_data& character);

// Returns the profession ID in which character has the highest profession level.
int get_highest_coeffs(const char_data& character);

// Returns a capped strength score to offset some of the unbalancing impacts of
// overly high strength scores.
int get_bal_strength(const char_data& character);

// Floating-point counterpart to get_bal_strength().
double get_bal_strength_d(const char_data& character);

// Returns true if character belongs to a playable evil race.
bool is_evil_race(const char_data& character);

// Returns character's effective worn gear weight.
int get_worn_weight(const char_data& character);

// Returns character's effective encumbrance-weighted gear weight.
int get_encumbrance_weight(const char_data& character);

// Returns character's effective total encumbrance.
int get_encumbrance(const char_data& character);

// Returns character's effective leg encumbrance.
int get_leg_encumbrance(const char_data& character);

// Returns character's encumbrance-based skill penalty.
int get_skill_penalty(const char_data& character);

// Returns character's encumbrance-based dodge penalty.
int get_dodge_penalty(const char_data& character);

// Returns a PC's unique ID number, or -1 for NPCs.
long get_idnum(const char_data& character);

// Returns true if character is awake.
bool is_awake(const char_data& character);

// Returns character's ranking tier.
int get_ranking_tier(const char_data& character);

// Returns the ranking tier for ranking.
int get_ranking_tier(int ranking);

// Returns character's base skill value for skill_index.
int get_raw_skill(const char_data& character, int skill_index);

// Returns character's effective skill value for skill_index.
int get_skill(const char_data& character, int skill_index);

// Redundant redeclaration of get_skill_name().
const char* get_skill_name(const int skill_id);

// Sets character's skill value for skill_index (no-op if character has no skill table).
void set_skill(char_data& character, int skill_index, byte value);

// Returns character's unpenalized knowledge value for skill_index.
int get_raw_knowledge(const char_data& character, int skill_index);

// Returns character's effective knowledge value for skill_index.
int get_knowledge(const char_data& character, int skill_index);

// Sets character's knowledge value for skill_index (no-op if character has no knowledge table).
void set_knowledge(char_data& character, int skill_index, byte value);

// Returns true if character can see in room under weather.
bool can_see(const char_data& character, const weather_data& weather, const room_data& room);

// Returns the maximum total weight character can carry.
int get_carry_weight_limit(const char_data& character);

// Returns the maximum number of items character can carry.
int get_carry_item_limit(const char_data& character);

// Returns true if character is fighting two-handed.
bool is_twohanded(const char_data& character);

// Returns true if character can carry object within weight and item limits.
bool can_carry_object(const char_data& character, const obj_data& object);

// Returns true if character can see object in room under weather.
bool can_see_object(const char_data& character, const obj_data& object, const weather_data& weather,
    const room_data& room);

// Returns true if character can see, take, and carry object.
bool can_get_object(const char_data& character, const obj_data& object, const weather_data& weather,
    const room_data& room);

// Returns true if character is in shadow form.
bool is_shadow(const char_data& character);

// Returns true if character belongs to a good-aligned race.
bool is_race_good(const char_data& character);

// Returns true if character belongs to an evil-aligned race.
bool is_race_evil(const char_data& character);

// Returns true if character's race is Easterling.
bool is_race_easterling(const char_data& character);

// Returns true if character's race is Magus (excludes Haradrim).
bool is_race_magi(const char_data& character);

// Returns true if character's race is Haradrim.
bool is_race_haradrim(const char_data& character);

// Returns true if race is a good-aligned race.
bool is_race_good(int race);

// Returns true if race is an evil-aligned race.
bool is_race_evil(int race);

// Returns true if race is Easterling.
bool is_race_easterling(int race);

// Returns true if race is Magus (excludes Haradrim; check is_race_haradrim() separately).
bool is_race_magi(int race);

// Returns true if race is Haradrim.
bool is_race_haradrim(int race);

// Returns object's short description if visible to character, otherwise "something".
const char* get_object_string(const char_data& character, const obj_data& object, const weather_data& weather,
    const room_data& room);

// Returns object's first keyword (static buffer) if visible to character, else "something".
const char* get_object_name(const char_data& character, const obj_data& object, const weather_data& weather,
    const room_data& room);

// Returns true if character's alignment is good.
bool is_good(const char_data& character);

// Returns true if character's alignment is evil.
bool is_evil(const char_data& character);

// Returns true if character's alignment is neutral.
bool is_neutral(const char_data& character);

// Returns true if NPC character is hostile toward victim.
bool is_hostile_to(const char_data& character, const char_data& victim);

// Returns true if character passes the RP race-flag filter for victim.
bool is_rp_race_check(const char_data& character, const char_data& victim);

// Returns true if character is riding a living mount.
bool is_riding(const char_data& character);

// Returns true if character is being ridden by a living rider.
bool is_ridden(const char_data& character);

// Returns a 2-character profession abbreviation for a PC, or "--" for NPCs.
const char* get_prof_abbrev(const char_data& character);

// Returns a 3-character race abbreviation for a PC, or "--" for NPCs.
const char* get_race_abbrev(const char_data& character);

// Returns character's effective perception score.
int get_perception(const char_data& character);

// Returns the minimum perception floor for insight checks for character's race.
int get_minimum_insight_perception(const char_data& character);

// Returns true if character uses mental perception.
bool is_mental(const char_data& character);

// Returns a PC's specialization, or PS_None for NPCs or characters without profession data.
game_types::player_specs get_specialization(const char_data& character);

// Updates a PC's specialization and related specialization state.
void set_specialization(char_data& character, game_types::player_specs value);

// Returns true if character is resistant to attack_group.
bool is_resistant(const char_data& character, int attack_group);

// Returns true if character is vulnerable to attack_group.
bool is_vulnerable(const char_data& character, int attack_group);

// Returns true if character is a charmed guardian NPC.
bool is_guardian(const char_data& character);

// Declared only: no definition or callers in src/.
void report_status_to_group(const group_data& group);

// Declared only: no definition or callers in src/.
void perform_group_roll(const group_data& group);

// Declared only: no definition or callers in src/.
void split_gold(const group_data& group, int gold);

// Declared only: no definition or callers in src/.
void split_exp(const group_data& group, int exp);

// Returns character's effective energy regeneration rate.
int get_energy_regen(const char_data& character);

// Returns character's current spirit points (character must be non-null).
int get_spirits(const char_data* character);

// Adds spirits to character if the result stays within the spirit cap.
void add_spirits(char_data* character, int spirits);

// Sets character's spirit points if within the spirit cap.
void set_spirits(char_data* character, int spirits);

// Returns character's current movement points (character must be non-null).
int get_current_moves(const char_data* character);

// Returns character's maximum movement points (character must be non-null).
int get_max_moves(const char_data* character);

// Gets current hit points of a mobile
int get_current_hit(const char_data& character);

// Gets max hit points of a mobile
int get_max_hit(const char_data& character);
}
