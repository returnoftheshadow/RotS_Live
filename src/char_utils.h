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

// Returns true if character is a player character (not flagged MOB_ISNPC).
bool is_pc(const char_data& character);

// Returns true if character is flagged MOB_ISNPC.
bool is_npc(const char_data& character);

// Returns true if character is an NPC with a valid prototype index (nr >= 0).
bool is_mob(const char_data& character);

// Returns true if character has PLR_RETIRED set in specials2.act.
bool is_retired(const char_data& character);

// Returns true if mob is an NPC and has flag set in specials2.act.
bool is_mob_flagged(const char_data& mob, long flag);

// Returns true if character is a PC and has flag set in specials2.act.
bool is_player_flagged(const char_data& character, long flag);

// Returns true if character has flag set in specials2.pref.
bool is_preference_flagged(const char_data& character, long flag);

// Stub: always returns false (specials2.mode does not exist).
bool is_player_mode_on(const char_data& character, long flag);

// Returns true if character has affect bit skill_id set in specials.affected_by.
bool is_affected_by(const char_data& character, long skill_id);

// Returns true if character is currently fighting (specials.fighting != nullptr).
const bool is_fighting(const char_data& character);

// Returns the first affect of type skill_id on character (scanning up to MAX_AFFECT), or nullptr.
affected_type* is_affected_by_spell(char_data& character, int skill_id);

// Returns "his", "her", or "its" based on character.player.sex.
const char* his_or_her(const char_data& character);

// Returns "he", "she", or "it" based on character.player.sex.
const char* he_or_she(const char_data& character);

// Returns "him", "her", or "it" based on character.player.sex.
const char* him_or_her(const char_data& character);

// Returns character's combat tactics stance (0 for NPCs).
int get_tactics(const char_data& character);

// Sets a PC's combat tactics stance (values <= 0 default to TACTICS_NORMAL; no-op for NPCs).
void set_tactics(char_data& character, int value);

// Returns character's archery shooting stance (0 for NPCs).
int get_shooting(const char_data& character);

// Sets a PC's shooting stance (values <= 0 default to SHOOTING_NORMAL; no-op for NPCs).
void set_shooting(char_data& character, int value);

// Returns character's spellcasting pace (0 for NPCs).
int get_casting(const char_data& character);

// Sets a PC's casting pace (values <= 0 default to CASTING_NORMAL; no-op for NPCs).
void set_casting(char_data& character, int value);

// Returns specials2.conditions[index] for index in [0, 2], or 0 if out of range.
int get_condition(const char_data& character, int index);

// Sets specials2.conditions[index] to value if index is in [0, 2].
void set_condition(char_data& character, int index, sh_int value);

// Returns a PC's player_index, or -1 for NPCs.
int get_index(const char_data& character);

// Returns player.short_descr for NPCs or player.name for PCs (may be null).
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

// Returns the display name of skill_id from the global skills table.
// Bug: does not bounds-check skill_id.
const char* get_skill_name(const int skill_id);

// Returns player.level for NPCs, or min(player.level, LEVEL_MAX) for PCs.
int get_level_a(const char_data& character);

// Alias for get_level_a(); caps PC level at LEVEL_MAX.
int get_level_legend_cap(const char_data& character);

// Returns player.level for NPCs, or a softened legend-scaled level for PCs above LEVEL_MAX.
int get_level_b(const char_data& character);

// Returns character's level in profession prof (or player.level for NPCs/PROF_GENERAL).
// Bug: checks prof > MAX_PROFS without checking prof < 0 or character.profs == nullptr.
int get_prof_level(int prof, const char_data& character);

// Returns the racial maximum profession level for prof (20 for orcs, 27 for uruk mages, else 30).
int get_max_race_prof_level(int prof, const char_data& character);

// Sets a PC's profession level for prof (no-op for NPCs, PROF_GENERAL, or prof > MAX_PROFS).
// Bug: does not check prof < 0 or character.profs == nullptr.
void set_prof_level(int prof, char_data& character, sh_int value);

// Returns race-adjusted profession coefficient (1000 = 100%) for prof, or 1000 for PROF_GENERAL.
// Bug: checks prof > MAX_PROFS without checking prof < 0 or character.profs == nullptr.
int get_prof_coof(int prof, const char_data& character);

// Returns the raw stored profession points (profs->prof_coof[prof]), or 0 if prof > MAX_PROFS.
// Bug: does not check prof < 0 or character.profs == nullptr.
int get_prof_points(int prof, const char_data& character);

// Returns character.player.race.
int get_race(const char_data& character);

// Returns the 1-based profession ID (PROF_MAGE..PROF_WARRIOR) with the highest prof level.
int get_highest_coeffs(const char_data& character);

// Returns a capped strength score to offset some of the unbalancing impacts of
// overly high strength scores.
int get_bal_strength(const char_data& character);

// Floating-point counterpart to get_bal_strength() (halves strength above the racial cap).
double get_bal_strength_d(const char_data& character);

// Returns true if character's race is uruk, orc, magus, olog-hai, or haradrim.
bool is_evil_race(const char_data& character);

// Returns effective worn weight, adjusted for Heavy/Light Fighting specialization.
int get_worn_weight(const char_data& character);

// Returns effective encumbrance-weighted gear weight, adjusted for Heavy/Light Fighting spec.
int get_encumbrance_weight(const char_data& character);

// Returns effective total encumbrance, adjusted for Heavy/Light Fighting specialization.
int get_encumbrance(const char_data& character);

// Returns effective leg encumbrance, adjusted for Heavy/Light Fighting specialization.
int get_leg_encumbrance(const char_data& character);

// Computes the encumbrance-based skill/OB penalty for character.
int get_skill_penalty(const char_data& character);

// Computes the leg-encumbrance and worn-weight dodge penalty for character.
int get_dodge_penalty(const char_data& character);

// Returns specials2.idnum for PCs, or -1 for NPCs.
long get_idnum(const char_data& character);

// Returns true if character's position is above POSITION_SLEEPING.
bool is_awake(const char_data& character);

// Returns the ranking tier (<= 3 as-is, capped at 4) for character.player.ranking.
int get_ranking_tier(const char_data& character);

// Returns ranking capped at 4.
int get_ranking_tier(int ranking);

// Returns character's skill value for skill_index (0 if bodytype == 2).
// Bug: calls get_knowledge() instead of get_raw_knowledge(), applying confuse modifier here.
int get_raw_skill(const char_data& character, int skill_index);

// Returns character's effective skill value for skill_index, penalized when AFF_CONFUSE is set.
// Bug: subtracts confuse modifier a second time because get_raw_skill() calls get_knowledge().
int get_skill(const char_data& character, int skill_index);

// Bug: duplicate declaration of get_skill_name(const int skill_id) above.
const char* get_skill_name(const int skill_id);

// Sets character.skills[skill_index] to value if character.skills is non-null.
void set_skill(char_data& character, int skill_index, byte value);

// Returns character.knowledge[skill_index], or 80 if character.knowledge is null.
int get_raw_knowledge(const char_data& character, int skill_index);

// Returns get_raw_knowledge() minus the confuse modifier when AFF_CONFUSE is set.
int get_knowledge(const char_data& character, int skill_index);

// Sets character.knowledge[skill_index] to value if character.knowledge is non-null.
void set_knowledge(char_data& character, int skill_index, byte value);

// Returns whether character can see in room under weather.
// Bug: ends with 'return true;', so characters not in NOWHERE, not AFF_BLIND, and not PLR_WRITING
// always return true even in darkness without infravision, holylight, or moonvision.
bool can_see(const char_data& character, const weather_data& weather, const room_data& room);

// Returns the maximum total weight character can carry (2000 + 1000 * tmpabilities.str).
int get_carry_weight_limit(const char_data& character);

// Returns the maximum number of items character can carry (5 + dex/2 + level/2).
int get_carry_item_limit(const char_data& character);

// Returns true if character has AFF_TWOHANDED set.
bool is_twohanded(const char_data& character);

// Returns true if adding object stays strictly below character's carry weight and item limits.
bool can_carry_object(const char_data& character, const obj_data& object);

// Returns true if character can perceive object in room under weather (shadows see magic/willpower
// items; others require can_see() and visibility of invisible items).
bool can_see_object(const char_data& character, const obj_data& object, const weather_data& weather,
    const room_data& room);

// Returns true if object is takeable, character can carry it, and character can see it.
bool can_get_object(const char_data& character, const obj_data& object, const weather_data& weather,
    const room_data& room);

// Returns true if character is in shadow form (MOB_SHADOW for NPCs, PLR_ISSHADOW for PCs).
bool is_shadow(const char_data& character);

// Returns true if character's race is a good race (0 < race < 10).
bool is_race_good(const char_data& character);

// Returns true if character's race is an evil race (race > 10).
bool is_race_evil(const char_data& character);

// Returns true if character's race is Easterling (14).
bool is_race_easterling(const char_data& character);

// Returns true if character's race passes is_race_magi(int).
bool is_race_magi(const char_data& character);

// Returns true if character's race is Haradrim (18).
bool is_race_haradrim(const char_data& character);

// Returns true if race is in (0, 10).
bool is_race_good(int race);

// Returns true if race > 10.
bool is_race_evil(int race);

// Returns true if race == 14 (RACE_EASTERLING).
bool is_race_easterling(int race);

// Returns true if race == 15 (RACE_MAGUS).
// Bug: checks only race == 15, whereas RACE_MAGI in utils.h matches 15 or 18.
bool is_race_magi(int race);

// Returns true if race == 18 (RACE_HARADRIM).
bool is_race_haradrim(int race);

// Returns object.short_description if character can see object, otherwise "something".
const char* get_object_string(const char_data& character, const obj_data& object, const weather_data& weather,
    const room_data& room);

// Returns first keyword of object.name via fname() (static buffer) if visible, else "something".
const char* get_object_name(const char_data& character, const obj_data& object, const weather_data& weather,
    const room_data& room);

// Returns true if character.specials2.alignment >= 100.
bool is_good(const char_data& character);

// Returns true if character.specials2.alignment <= -100.
bool is_evil(const char_data& character);

// Returns true if character is neither good nor evil (alignment in (-100, 100)).
bool is_neutral(const char_data& character);

// Returns true if NPC character is hostile to victim by race war side or race-aggression flags.
bool is_hostile_to(const char_data& character, const char_data& victim);

// Checks whether character passes the RP race-flag filter for victim.
// Bug: checks specials2.rp_flag != 0 instead of == 0, returning true for any NPC with any rp_flag
// bit set regardless of victim race and false for NPCs with rp_flag == 0.
bool is_rp_race_check(const char_data& character, const char_data& victim);

// Returns true if character has a valid living mount in mount_data.
bool is_riding(const char_data& character);

// Returns true if character has a valid living rider in mount_data.
bool is_ridden(const char_data& character);

// Returns a 2-char profession abbreviation for a PC, or "--" for NPCs.
// Bug: does not bounds-check character.player.prof.
const char* get_prof_abbrev(const char_data& character);

// Returns a 3-char race abbreviation for a PC, or "--" for NPCs.
// Bug: local table has "??" at indices 17 (RACE_OLOGHAI) and 18 (RACE_HARADRIM), and does not
// bounds-check character.player.race.
const char* get_race_abbrev(const char_data& character);

// Returns character's perception (100 for shadows; racial default if -1; otherwise clamped 0..100).
int get_perception(const char_data& character);

// Returns the minimum perception floor for insight checks based on character's race.
int get_minimum_insight_perception(const char_data& character);

// Returns true if character is a shadow or a PC with PRF_MENTAL set.
bool is_mental(const char_data& character);

// Returns a PC's player_specs specialization, or PS_None for NPCs or null profs.
game_types::player_specs get_specialization(const char_data& character);

// Updates a PC's specialization, extra_specialization_data, and mage tracking list.
void set_specialization(char_data& character, game_types::player_specs value);

// Returns true if character has resistance bit (1 << attack_group) set.
bool is_resistant(const char_data& character, int attack_group);

// Returns true if character has vulnerability bit (1 << attack_group) set.
bool is_vulnerable(const char_data& character, int attack_group);

// Returns true if character is a charmed MOB_GUARDIAN NPC with a non-null master.
bool is_guardian(const char_data& character);

// Bug: declared with no definition or callers in src/.
void report_status_to_group(const group_data& group);

// Bug: declared with no definition or callers in src/.
void perform_group_roll(const group_data& group);

// Bug: declared with no definition or callers in src/.
void split_gold(const group_data& group, int gold);

// Bug: declared with no definition or callers in src/.
void split_exp(const group_data& group, int exp);

// Returns character.points.ENE_regen scaled by Wild Fighting attack speed multiplier.
int get_energy_regen(const char_data& character);

// Returns character->points.spirit (assumes character is non-null).
int get_spirits(const char_data* character);

// Adds spirits to character->points.spirit if the result does not exceed MAX_SPIRITS.
void add_spirits(char_data* character, int spirits);

// Sets character->points.spirit to spirits if spirits <= MAX_SPIRITS.
void set_spirits(char_data* character, int spirits);

// Returns character->tmpabilities.move (assumes character is non-null).
int get_current_moves(const char_data* character);

// Returns character->abilities.move (assumes character is non-null).
int get_max_moves(const char_data* character);

// Gets current hit points of a mobile
int get_current_hit(const char_data& character);

// Gets max hit points of a mobile
int get_max_hit(const char_data& character);
}
