#pragma once

#include "base_utils.h"

struct room_data;
struct weather_data;

namespace utils {
// Returns true if room does not have the INDOORS flag.
bool is_room_outside(const room_data& room);

// Returns true if room has no light sources and is either flagged DARK or unlit at night
// (SUN_DARK outside SECT_INSIDE and SECT_CITY).
bool is_dark(const room_data& room, const weather_data& weather);

// Returns whether room is lit under weather.
// Bug: returns is_dark(room, weather) instead of its negation.
bool is_light(const room_data& room, const weather_data& weather);

// Returns true if weather is SUN_LIGHT, adjacent_room is sunlit, and the exit at door_index in
// current_room is broken or not closed.
// Bug: dereferences current_room.dir_option[door_index] without bounds or null checks.
bool is_sunlit_exit(const weather_data& weather, const room_data& current_room, const room_data& adjacent_room, int door_index);

// Returns true if adjacent_room has the SHADOWY flag and the exit at door_index in current_room
// is not closed.
// Bug: dereferences current_room.dir_option[door_index] without bounds or null checks.
bool is_shadowy_exit(const room_data& current_room, const room_data& adjacent_room, int door_index);

// Returns true if weather is SUN_LIGHT and room is not flagged DARK, SHADOWY, or INDOORS.
bool is_room_sunlit(const weather_data& weather, const room_data& room);

// Returns whether room is a water sector.
// Bug: always returns true because SECT_WATER_NOSWIM and SECT_UNDERWATER are not compared to
// room.sector_type.
bool is_water_room(const room_data& room);
}
