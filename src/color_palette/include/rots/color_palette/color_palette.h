#ifndef ROTS_COLOR_PALETTE_COLOR_PALETTE_H
#define ROTS_COLOR_PALETTE_COLOR_PALETTE_H

#include "rots/color_palette/color_slot.h"
#include <string>
#include <string_view>

namespace rots::color_palette {
// Rendering mode chosen by the caller.
enum class ColorCapability {
    PLAIN, // Suppress color.
    ANSI, // Sixteen-color approximation.
    XTERM, // 256-color cube.
    TRUE_COLOR // Full RGB channels.
};

// Returns letter's four-byte code, or an empty view for unknown letters.
std::string_view letter_code(char letter);
// Whether code starts with F or B, in either case, and then three digits from 0 to 5. Any text
// after those four bytes is ignored.
bool is_valid_colour(std::string_view code);
// Returns the escape for a four-byte cube code, the reset escape for an invalid code, or an empty
// view for PLAIN. The view is valid until out_scratch is changed or destroyed.
std::string_view color_escape(std::string_view code, ColorCapability capability,
    char (&out_scratch)[24]);
// Replaces out_text with the escape for a shorthand letter or a four-byte cube code. out_text is
// empty for an unknown letter and for PLAIN; an invalid code gives the reset escape.
void render_color(std::string_view code, ColorCapability capability, std::string& out_text);
// Returns the index, CNRM to CBWHT, of the colour nearest to 8-bit channels; the lowest on a tie.
int nearest_ansi_color(int red, int green, int blue);
// Writes slot's foreground and background escapes into out_buffer as one terminated string, cut
// short to fit capacity. Writes nothing when out_buffer is null or capacity is 0.
// color_sequence holds 15 escapes indexed CNRM to CBWHT, and fallback is the index used when the
// slot's foreground is ColorValueMode::DEFAULT. CNRM or an index out of range adds no foreground.
void render_slot(const ColorSlotData& slot, int fallback, const char* const* color_sequence,
    char* out_buffer, std::size_t capacity);
} // namespace rots::color_palette

#endif
