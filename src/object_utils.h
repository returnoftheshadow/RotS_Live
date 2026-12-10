#pragma once

#include "base_utils.h"

struct obj_data;

namespace utils {
// Returns whether object is an artifact (currently always returns false).
bool is_artifact(const obj_data& object);

// Returns object's ITEM_* type constant.
int get_item_type(const obj_data& object);

// Returns true if object can be worn on the given body_part slot.
bool can_wear(const obj_data& object, int body_part);

// Returns object's weight.
int get_object_weight(const obj_data& object);

// Returns true if object has the given ITEM_* extra-flag stat bit set.
bool is_object_stat(const obj_data& object, int stat);

// Returns object's bulk rating.
int get_item_bulk(const obj_data& object);

// Returns the damage rating for weapon, or 1.0 if weapon is not a weapon.
double get_weapon_damage(const obj_data& weapon);
}
