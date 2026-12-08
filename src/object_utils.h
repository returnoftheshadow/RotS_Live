#pragma once

#include "base_utils.h"

struct obj_data;

namespace utils {
// Returns whether object is an artifact (stub: always returns false).
bool is_artifact(const obj_data& object);

// Returns object's item type (obj_flags.type_flag).
int get_item_type(const obj_data& object);

// Returns true if object.obj_flags.wear_flags has the body_part bit set.
bool can_wear(const obj_data& object, int body_part);

// Returns object.obj_flags.weight.
int get_object_weight(const obj_data& object);

// Returns true if object.obj_flags.extra_flags has the stat bit set.
bool is_object_stat(const obj_data& object, int stat);

// Returns object's bulk (obj_flags.value[2]).
int get_item_bulk(const obj_data& object);

// Computes scaled damage for weapon (flat bow formula for bows/crossbows; damage * 10 for melee
// weapons). Logs and returns 1.0 if weapon is not an ITEM_WEAPON.
double get_weapon_damage(const obj_data& weapon);
}
