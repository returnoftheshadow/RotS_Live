#pragma once

#include "base_utils.h"

struct obj_data;

namespace utils {
bool is_artifact(const obj_data& object);
int get_object_weight(const obj_data& object);

bool is_object_stat(const obj_data& object, int stat);
}
