#pragma once

#include "base_utils.h"

struct room_data;
struct weather_data;

namespace utils {
// Returns true if room is outdoors.
bool is_room_outside(const room_data& room);

// Returns true if room is dark under the given weather conditions.
bool is_dark(const room_data& room, const weather_data& weather);

// Returns true if room is lit under the given weather conditions.
bool is_light(const room_data& room, const weather_data& weather);

// Returns true if sunlight from adjacent_room reaches current_room through the exit at door_index.
// Requires door_index to identify a valid, non-null exit in current_room.
bool is_sunlit_exit(const weather_data& weather, const room_data& current_room, const room_data& adjacent_room, int door_index);

// Returns true if adjacent_room is shadowy and open to current_room through the exit at door_index.
// Requires door_index to identify a valid, non-null exit in current_room.
bool is_shadowy_exit(const room_data& current_room, const room_data& adjacent_room, int door_index);

// Returns true if room is directly lit by sunlight under the given weather conditions.
bool is_room_sunlit(const weather_data& weather, const room_data& room);

// Returns true if room is a water room.
bool is_water_room(const room_data& room);
}
