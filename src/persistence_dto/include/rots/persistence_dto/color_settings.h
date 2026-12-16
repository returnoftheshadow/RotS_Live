#pragma once
#include <cstdint>
#include <map>
#include <string>

namespace rots::persistence_dto {

// Named portable color channel, including the ANSI fallback for RGB clients.
struct ColorValue {
    std::string mode = "default"; // default, ansi16 or truecolor.
    std::int32_t value = 0; // ANSI fallback.
    std::int32_t red = 0; // Red channel.
    std::int32_t green = 0; // Green channel.
    std::int32_t blue = 0; // Blue channel.
};

// Both channels persist independently.
struct ColorSetting {
    ColorValue foreground; // Text color.
    ColorValue background; // Background color.
};

// Preserve slot names across changes to runtime ordering.
using ColorSettings = std::map<std::string, ColorSetting>;

} // namespace rots::persistence_dto
