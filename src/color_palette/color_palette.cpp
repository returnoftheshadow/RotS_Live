#include "rots/color_palette/color_palette.h"
#include "rots/text_formatting/ascii.h"

#include <cstdio>
#include <iterator>
#include <limits>

namespace rots::color_palette {
namespace {
    constexpr int RGB_COLOUR_CODE_LENGTH = 4;
    constexpr char ANSI_CLEAR[] = "\033[0;00m";

    // Maps a single-letter `\t<letter>` shorthand to its 4-character ColourRGB() code.
    struct colour_letter {
        char letter; // Shorthand letter following `\t`.
        std::string_view rgb_code; // Equivalent ColourRGB() code (e.g. "F200").
    };

    constexpr colour_letter COLOUR_LETTERS[] = {
        { 'r', "F200" },
        { 'R', "F500" },
        { 'g', "F020" },
        { 'G', "F050" },
        { 'y', "F220" },
        { 'Y', "F550" },
        { 'b', "F002" },
        { 'B', "F005" },
        { 'm', "F202" },
        { 'M', "F505" },
        { 'c', "F022" },
        { 'C', "F055" },
        { 'w', "F222" },
        { 'W', "F555" },
        { 'a', "F014" },
        { 'A', "F025" },
        { 'j', "F031" },
        { 'J', "F052" },
        { 'l', "F140" },
        { 'L', "F250" },
        { 'o', "F520" },
        { 'O', "F530" },
        { 'p', "F301" },
        { 'P', "F502" },
        { 't', "F210" },
        { 'T', "F321" },
        { 'v', "F104" },
        { 'V', "F205" },
    };

    // Normal-intensity ANSI foreground colours.
    static const char ANSI_DARK_BLACK[] = "\033[0;30m";
    static const char ANSI_DARK_RED[] = "\033[0;31m";
    static const char ANSI_DARK_GREEN[] = "\033[0;32m";
    static const char ANSI_DARK_YELLOW[] = "\033[0;33m";
    static const char ANSI_DARK_BLUE[] = "\033[0;34m";
    static const char ANSI_DARK_MAGENTA[] = "\033[0;35m";
    static const char ANSI_DARK_CYAN[] = "\033[0;36m";
    static const char ANSI_DARK_WHITE[] = "\033[0;37m";

    // Bold/bright ANSI foreground colours (bold black renders as dark grey).
    static const char ANSI_BOLD_BLACK[] = "\033[1;30m";
    static const char ANSI_BOLD_RED[] = "\033[1;31m";
    static const char ANSI_BOLD_GREEN[] = "\033[1;32m";
    static const char ANSI_BOLD_YELLOW[] = "\033[1;33m";
    static const char ANSI_BOLD_BLUE[] = "\033[1;34m";
    static const char ANSI_BOLD_MAGENTA[] = "\033[1;35m";
    static const char ANSI_BOLD_CYAN[] = "\033[1;36m";
    static const char ANSI_BOLD_WHITE[] = "\033[1;37m";

    // ANSI background colours (also enable bold foreground).
    static const char ANSI_BACKGROUND_BLACK[] = "\033[1;40m";
    static const char ANSI_BACKGROUND_RED[] = "\033[1;41m";
    static const char ANSI_BACKGROUND_GREEN[] = "\033[1;42m";
    static const char ANSI_BACKGROUND_YELLOW[] = "\033[1;43m";
    static const char ANSI_BACKGROUND_BLUE[] = "\033[1;44m";
    static const char ANSI_BACKGROUND_MAGENTA[] = "\033[1;45m";
    static const char ANSI_BACKGROUND_CYAN[] = "\033[1;46m";
    static const char ANSI_BACKGROUND_WHITE[] = "\033[1;47m";

    // Returns the ANSI SGR background escape sequence for `color_index` (CNRM..CBWHT),
    // or "\x1B[49m" (default background) if out of range.
    const char* ansi_background_sequence(int color_index)
    {
        static const char* background_sequences[] = {
            "\x1B[49m",
            "\x1B[41m",
            "\x1B[42m",
            "\x1B[43m",
            "\x1B[44m",
            "\x1B[45m",
            "\x1B[46m",
            "\x1B[47m",
            "\x1B[01m\x1B[41m",
            "\x1B[01m\x1B[42m",
            "\x1B[01m\x1B[43m",
            "\x1B[01m\x1B[44m",
            "\x1B[01m\x1B[45m",
            "\x1B[01m\x1B[46m",
            "\x1B[01m\x1B[47m",
        };

        if (color_index < 0 || color_index >= 15)
            return "\x1B[49m";
        return background_sequences[color_index];
    }

    // Appends `escape_sequence` to `buffer` (capacity `buffer_size`), advancing `*length`
    // without overflowing. No-op on null pointers or a full buffer.
    void append_escape(char* buffer, size_t buffer_size, size_t* length, const char* escape_sequence)
    {
        if (buffer == nullptr || buffer_size == 0 || length == nullptr || escape_sequence == nullptr)
            return;

        const size_t remaining = (*length < buffer_size) ? (buffer_size - *length) : 0;
        if (remaining == 0)
            return;

        const int written = snprintf(buffer + *length, remaining, "%s", escape_sequence);
        if (written <= 0)
            return;

        *length += static_cast<size_t>(written);
        if (*length >= buffer_size)
            *length = buffer_size - 1;
    }

    // Appends an SGR 24-bit color sequence (38;2;R;G;B foreground or 48;2;R;G;B background)
    // to `buffer`, advancing `*length`. No-op on null pointers or a full buffer.
    void append_truecolor_escape(char* buffer, size_t buffer_size, size_t* length, bool foreground, const color_value_data& value)
    {
        if (buffer == nullptr || buffer_size == 0 || length == nullptr)
            return;

        const size_t remaining = (*length < buffer_size) ? (buffer_size - *length) : 0;
        if (remaining == 0)
            return;

        const int written = snprintf(buffer + *length, remaining, "\x1B[%d;2;%u;%u;%um",
            foreground ? 38 : 48,
            static_cast<unsigned int>(value.red),
            static_cast<unsigned int>(value.green),
            static_cast<unsigned int>(value.blue));
        if (written <= 0)
            return;

        *length += static_cast<size_t>(written);
        if (*length >= buffer_size)
            *length = buffer_size - 1;
    }

    // Maps an RGB triple (each channel 0-5) to the nearest 16-colour ANSI escape code (background if
    // `background` is true, else bold or normal foreground).
    static const char* get_ansi_colour(bool background, int red, int green, int blue)
    {
        const char* background_colour = nullptr;
        const char* bold_colour = nullptr;
        const char* dark_colour = nullptr;
        bool is_bright = false;

        if (red == green && red == blue && red < 2) {
            background_colour = ANSI_BACKGROUND_BLACK;
            bold_colour = ANSI_BOLD_BLACK;
            dark_colour = ANSI_DARK_BLACK;
            is_bright = red >= 1;
        } else if (red == green && red == blue) {
            background_colour = ANSI_BACKGROUND_WHITE;
            bold_colour = ANSI_BOLD_WHITE;
            dark_colour = ANSI_DARK_WHITE;
            is_bright = red >= 4;
        } else if (red > green && red > blue) {
            background_colour = ANSI_BACKGROUND_RED;
            bold_colour = ANSI_BOLD_RED;
            dark_colour = ANSI_DARK_RED;
            is_bright = red >= 3;
        } else if (red == green && red > blue) {
            background_colour = ANSI_BACKGROUND_YELLOW;
            bold_colour = ANSI_BOLD_YELLOW;
            dark_colour = ANSI_DARK_YELLOW;
            is_bright = red >= 3;
        } else if (red == blue && red > green) {
            background_colour = ANSI_BACKGROUND_MAGENTA;
            bold_colour = ANSI_BOLD_MAGENTA;
            dark_colour = ANSI_DARK_MAGENTA;
            is_bright = red >= 3;
        } else if (green > blue) {
            background_colour = ANSI_BACKGROUND_GREEN;
            bold_colour = ANSI_BOLD_GREEN;
            dark_colour = ANSI_DARK_GREEN;
            is_bright = green >= 3;
        } else if (green == blue) {
            background_colour = ANSI_BACKGROUND_CYAN;
            bold_colour = ANSI_BOLD_CYAN;
            dark_colour = ANSI_DARK_CYAN;
            is_bright = green >= 3;
        } else {
            background_colour = ANSI_BACKGROUND_BLUE;
            bold_colour = ANSI_BOLD_BLUE;
            dark_colour = ANSI_DARK_BLUE;
            is_bright = blue >= 3;
        }

        if (background) {
            return background_colour;
        }
        if (is_bright) {
            return bold_colour;
        }
        return dark_colour;
    }

    // Formats an xterm-256 escape code for RGB channels in 0-5 into the supplied buffer.
    static const char* get_xterm_colour(bool background, int red, int green, int blue, char (&escape_code)[24])
    {
        int xterm_colour_index = 16 + (red * 36) + (green * 6) + blue;
        std::snprintf(escape_code, sizeof(escape_code), "\033[%c8;5;%c%c%cm",
            '3' + background, // 38 = foreground, 48 = background.
            '0' + (xterm_colour_index / 100),
            '0' + ((xterm_colour_index % 100) / 10),
            '0' + (xterm_colour_index % 10));
        return escape_code;
    }

} // namespace

// Returns true if `rgb_code` matches the RGB colour format accepted by ColourRGB().
bool is_valid_colour(std::string_view rgb_code)
{
    if (rgb_code.size() < static_cast<std::size_t>(RGB_COLOUR_CODE_LENGTH)) {
        return false;
    }

    if (ascii::to_lower(rgb_code[0]) != 'f' && ascii::to_lower(rgb_code[0]) != 'b') {
        return false;
    }

    for (int digit_index = 1; digit_index < RGB_COLOUR_CODE_LENGTH; ++digit_index) {
        if (rgb_code[digit_index] < '0' || rgb_code[digit_index] > '5') {
            return false;
        }
    }

    return true;
}

int nearest_ansi_color(int red, int green, int blue)
{
    struct AnsiColor {
        int red;
        int green;
        int blue;
    };

    static const AnsiColor ansi_palette[] = {
        { 0, 0, 0 },
        { 170, 0, 0 },
        { 0, 170, 0 },
        { 170, 85, 0 },
        { 0, 0, 170 },
        { 170, 0, 170 },
        { 0, 170, 170 },
        { 170, 170, 170 },
        { 255, 85, 85 },
        { 85, 255, 85 },
        { 255, 255, 85 },
        { 85, 85, 255 },
        { 255, 85, 255 },
        { 85, 255, 255 },
        { 255, 255, 255 },
    };

    int best_index = CNRM;
    long best_distance = std::numeric_limits<long>::max();
    for (int index = 0; index < static_cast<int>(std::size(ansi_palette)); ++index) {
        const long red_distance = red - ansi_palette[index].red;
        const long green_distance = green - ansi_palette[index].green;
        const long blue_distance = blue - ansi_palette[index].blue;
        const long distance = red_distance * red_distance + green_distance * green_distance + blue_distance * blue_distance;
        if (distance < best_distance) {
            best_distance = distance;
            best_index = index;
        }
    }

    return best_index;
}

void render_slot(const color_slot_data& slot, int fallback, const char* const* color_sequence, char* buffer, std::size_t capacity)
{
    if (!buffer || !capacity) {
        return;
    }
    const auto& foreground = slot.foreground;
    const auto& background = slot.background;
    buffer[0] = '\0';
    size_t length = 0;

    if (foreground.mode == COLOR_VALUE_TRUECOLOR) {
        append_truecolor_escape(buffer, capacity, &length, true, foreground);
    } else {
        const int ansi_index = (foreground.mode == COLOR_VALUE_ANSI16)
            ? static_cast<int>(foreground.ansi)
            : static_cast<int>(fallback);
        // Guard against corrupt or hand-edited character/account files; out-of-range ANSI
        // indices render as no color instead of indexing past color_sequence[].
        if (ansi_index > CNRM && ansi_index <= CBWHT)
            append_escape(buffer, capacity, &length, color_sequence[ansi_index]);
    }

    if (background.mode == COLOR_VALUE_TRUECOLOR)
        append_truecolor_escape(buffer, capacity, &length, false, background);
    else if (background.mode == COLOR_VALUE_ANSI16)
        append_escape(buffer, capacity, &length, ansi_background_sequence(background.ansi));
}

std::string_view letter_code(char letter)
{
    for (const auto& colour : COLOUR_LETTERS) {
        if (colour.letter == letter) {
            return colour.rgb_code;
        }
    }
    return { };
}

std::string_view color_escape(std::string_view code, ColorCapability capability, char (&scratch)[24])
{
    if (capability == ColorCapability::Plain) {
        return { };
    }
    if (!is_valid_colour(code)) {
        return ANSI_CLEAR;
    }
    const bool background = ascii::to_lower(code[0]) == 'b';
    const int red = code[1] - '0';
    const int green = code[2] - '0';
    const int blue = code[3] - '0';
    if (capability == ColorCapability::Ansi) {
        return get_ansi_colour(background, red, green, blue);
    }
    if (capability == ColorCapability::Xterm) {
        return get_xterm_colour(background, red, green, blue, scratch);
    }
    std::snprintf(scratch, sizeof(scratch), "\033[%d;2;%d;%d;%dm", background ? 48 : 38, red * 51, green * 51, blue * 51);
    return scratch;
}

void render_color(std::string_view code, ColorCapability capability, std::string& out_text)
{
    if (code.size() == 1) {
        code = letter_code(code.front());
        if (code.empty()) {
            out_text.clear();
            return;
        }
    }
    char scratch[24];
    const auto escape = color_escape(code, capability, scratch);
    out_text.assign(escape);
}
} // namespace rots::color_palette
