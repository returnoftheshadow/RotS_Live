#ifndef ROTS_COLOR_PALETTE_COLOR_SLOT_H
#define ROTS_COLOR_PALETTE_COLOR_SLOT_H

// CNRM (0) is terminal default/reset; 1..7 are standard colors; 8..14 are bold/bright variants.
inline constexpr int CNRM = 0;
inline constexpr int CRED = 1;
inline constexpr int CGRN = 2;
inline constexpr int CYEL = 3;
inline constexpr int CBLU = 4;
inline constexpr int CMAG = 5;
inline constexpr int CCYN = 6;
inline constexpr int CWHT = 7;
inline constexpr int CBRED = 8;
inline constexpr int CBGRN = 9;
inline constexpr int CBYEL = 10;
inline constexpr int CBBLU = 11;
inline constexpr int CBMAG = 12;
inline constexpr int CBCYN = 13;
inline constexpr int CBWHT = 14;

// How a foreground or background color value is stored and rendered.
enum class ColorValueMode : unsigned char {
    // Inherit terminal default (or legacy foreground color if set).
    DEFAULT = 0,
    // Render using the 16-color palette index stored in ColorValueData::ansi.
    ANSI16 = 1,
    // Render using the 24-bit RGB triplet stored in ColorValueData::red/green/blue.
    TRUECOLOR = 2,
};

// One foreground or background color value for a color slot.
struct ColorValueData {
    // Active representation determining whether ansi or red/green/blue is rendered.
    ColorValueMode mode = ColorValueMode::DEFAULT;
    // ANSI-16 index (CNRM..CBWHT); also stores the nearest ANSI-16 fallback in truecolor mode.
    unsigned char ansi = CNRM;
    // 8-bit red channel (0..255), used when mode is ColorValueMode::TRUECOLOR.
    unsigned char red = 0;
    // 8-bit green channel (0..255), used when mode is ColorValueMode::TRUECOLOR.
    unsigned char green = 0;
    // 8-bit blue channel (0..255), used when mode is ColorValueMode::TRUECOLOR.
    unsigned char blue = 0;
};

// Foreground and background color settings for one configurable color slot.
struct ColorSlotData {
    // Foreground color applied to text rendered in this slot.
    ColorValueData foreground;
    // Background color applied to text rendered in this slot.
    ColorValueData background;
};

#endif
