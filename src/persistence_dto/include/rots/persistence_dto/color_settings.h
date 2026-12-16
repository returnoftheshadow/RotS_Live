#ifndef ROTS_PERSISTENCE_DTO_COLOR_SETTINGS_H
#define ROTS_PERSISTENCE_DTO_COLOR_SETTINGS_H
#include <cstdint>
#include <map>
#include <string>

namespace rots::persistence_dto {

// One foreground or background color.
struct ColorValue {
    std::string mode = "default"; // default, ansi16 or truecolor.

    // ANSI palette index: the color itself in ansi16 mode, the fallback in truecolor mode.
    std::int32_t value = 0;

    // Channels 0-255, used only in truecolor mode.
    std::int32_t red = 0;
    std::int32_t green = 0;
    std::int32_t blue = 0;
};

// The colors saved for one slot; either may stay default.
struct ColorSetting {
    // Colors of the text and of the area behind it.
    ColorValue foreground;
    ColorValue background;
};

// Saved colors by slot name, such as "chat" or "tell".
using ColorSettings = std::map<std::string, ColorSetting>;

} // namespace rots::persistence_dto

#endif
