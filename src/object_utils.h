#pragma once

#include "rots/bit_flags/base_utils.h"

struct obj_data;

namespace utils {
// Returns true if object has the given ITEM_* extra-flag stat bit set.
bool is_object_stat(const obj_data& object, int stat);
}
