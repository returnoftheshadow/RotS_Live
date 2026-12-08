#pragma once

#include "base_utils.h"
#include <vector>

struct char_data;
struct obj_data;
struct weather_data;
struct room_data;

namespace utils {
// Returns character's effective dodge (NPC formula for NPCs; skill, penalty, stance, confuse, and
// sun modifiers for PCs).
// Bug: omits the Beorning +20 dodge that legacy get_real_dodge (utility.cpp) adds. Latent: only
// combat_manager calls this, and nothing constructs it today.
double get_real_dodge(const char_data& character);

// Returns character's effective parry in room under weather (NPC formula for NPCs; base parry,
// weapon/skill bonuses, tactics, confuse, sun, and visibility modifiers for PCs).
// Bug: applies the -10 visibility penalty when can_see() is true rather than false.
double get_real_parry(const char_data& character, const weather_data& weather, const room_data& room);

// Returns character's effective offensive bonus (OB) in room under weather.
// Bug: applies the -10 visibility penalty when can_see() is true rather than false.
double get_real_ob(const char_data& character, const weather_data& weather, const room_data& room);

// Returns all characters currently engaged in combat with character in room.
// Bug: for room occupants fighting character, inserts other->specials.fighting (character) instead
// of other.
std::vector<char_data*> get_engaged_characters(const char_data* character, const room_data& room);

//============================================================================
// Returns true if the victim is a player, a player's follower, a player's mount,
// or a player's follower's mount.
//============================================================================
bool is_victim_player(const char_data* victim);

//============================================================================
// Gets the controlling character of a character passed in.
//============================================================================
char_data* get_controlling_player(char_data* character);

//============================================================================
// Gives the attacker anger.  If the attack involved PK, alerts Big  Brother.
//============================================================================
void on_attacked_character(char_data* attacker, char_data* victim);
}
