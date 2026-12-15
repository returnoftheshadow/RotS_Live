#pragma once

#include "rots/color_palette/color_slot.h"
#include <string>
#include <string_view>

namespace rots::color_palette {
// Rendering mode chosen by the caller.
enum class ColorCapability {
    Plain, // Suppress color.
    Ansi, // Sixteen-color approximation.
    Xterm, // 256-color cube.
    TrueColor // Full RGB channels.
};

// Map letter shorthand to its four-byte code, or an empty view for unknown letters.
std::string_view letter_code(char letter);
// Recognize F/B followed by three cube digits, ignoring trailing text.
bool is_valid_colour(std::string_view code);
// Return an escape borrowing scratch or a literal. Invalid codes reset enabled color.
std::string_view color_escape(std::string_view code, ColorCapability capability, char (&scratch)[24]);
// Replace out_text with the escape for a letter or four-byte cube code.
void render_color(std::string_view code, ColorCapability capability, std::string& out_text);
// Return the nearest palette index for 8-bit channels, preferring the first tie.
int nearest_ansi_color(int red, int green, int blue);
// Write a terminated combined slot sequence when capacity permits. The fallback
// uses the supplied 15-entry ANSI table only for a valid non-default foreground.
void render_slot(const color_slot_data& slot, int fallback, const char* const* color_sequence,
    char* buffer, std::size_t capacity);
} // namespace rots::color_palette
