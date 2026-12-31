#include "rots/color_palette/color_palette.h"
#include "rots/text_formatting/ascii.h"

#include <cstdio>
#include <iterator>
#include <limits>

namespace rots::color_palette {
namespace {
    constexpr int RGB_COLOUR_CODE_LENGTH = 4;
    constexpr char ANSI_CLEAR[] = "\033[0;00m";

    // One single-letter colour shorthand and the cube code it stands for.
    struct ColourLetter {
        char letter; // Shorthand letter following `\t`.
        std::string_view rgb_code; // Four-byte code color_escape() accepts, such as "F200".
    };

    constexpr ColourLetter COLOUR_LETTERS[] = {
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
    constexpr char ANSI_DARK_BLACK[] = "\033[0;30m";
    constexpr char ANSI_DARK_RED[] = "\033[0;31m";
    constexpr char ANSI_DARK_GREEN[] = "\033[0;32m";
    constexpr char ANSI_DARK_YELLOW[] = "\033[0;33m";
    constexpr char ANSI_DARK_BLUE[] = "\033[0;34m";
    constexpr char ANSI_DARK_MAGENTA[] = "\033[0;35m";
    constexpr char ANSI_DARK_CYAN[] = "\033[0;36m";
    constexpr char ANSI_DARK_WHITE[] = "\033[0;37m";

    // Bold/bright ANSI foreground colours (bold black renders as dark grey).
    constexpr char ANSI_BOLD_BLACK[] = "\033[1;30m";
    constexpr char ANSI_BOLD_RED[] = "\033[1;31m";
    constexpr char ANSI_BOLD_GREEN[] = "\033[1;32m";
    constexpr char ANSI_BOLD_YELLOW[] = "\033[1;33m";
    constexpr char ANSI_BOLD_BLUE[] = "\033[1;34m";
    constexpr char ANSI_BOLD_MAGENTA[] = "\033[1;35m";
    constexpr char ANSI_BOLD_CYAN[] = "\033[1;36m";
    constexpr char ANSI_BOLD_WHITE[] = "\033[1;37m";

    // ANSI background colours (also enable bold foreground).
    constexpr char ANSI_BACKGROUND_BLACK[] = "\033[1;40m";
    constexpr char ANSI_BACKGROUND_RED[] = "\033[1;41m";
    constexpr char ANSI_BACKGROUND_GREEN[] = "\033[1;42m";
    constexpr char ANSI_BACKGROUND_YELLOW[] = "\033[1;43m";
    constexpr char ANSI_BACKGROUND_BLUE[] = "\033[1;44m";
    constexpr char ANSI_BACKGROUND_MAGENTA[] = "\033[1;45m";
    constexpr char ANSI_BACKGROUND_CYAN[] = "\033[1;46m";
    constexpr char ANSI_BACKGROUND_WHITE[] = "\033[1;47m";

    // Returns the ANSI SGR background escape sequence for `color_index` (CNRM..CBWHT),
    // or "\x1B[49m" (default background) if out of range.
    const char* ansi_background_sequence(int color_index)
    {
        static constexpr const char* BACKGROUND_SEQUENCES[] = {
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

        if (color_index < 0 || color_index >= static_cast<int>(std::size(BACKGROUND_SEQUENCES))) {
            return "\x1B[49m";
        }
        return BACKGROUND_SEQUENCES[color_index];
    }

    // Appends escape_sequence to out_buffer, which holds buffer_size bytes, and advances
    // in_out_length. Cuts the text short to fit. Does nothing on a null pointer or a full buffer.
    void append_escape(char* out_buffer, std::size_t buffer_size, std::size_t* in_out_length,
        const char* escape_sequence)
    {
        if (out_buffer == nullptr || buffer_size == 0 || in_out_length == nullptr
            || escape_sequence == nullptr) {
            return;
        }

        if (*in_out_length >= buffer_size) {
            return;
        }

        const std::size_t remaining = buffer_size - *in_out_length;
        const int written
            = std::snprintf(out_buffer + *in_out_length, remaining, "%s", escape_sequence);
        if (written <= 0) {
            return;
        }

        *in_out_length += static_cast<std::size_t>(written);
        if (*in_out_length >= buffer_size) {
            *in_out_length = buffer_size - 1;
        }
    }

    // Which part of the text an escape colours.
    enum class ColorLayer {
        FOREGROUND, // The characters.
        BACKGROUND // The cells behind them.
    };

    // The SGR parameter that selects an extended colour for layer: 38 or 48.
    int extended_color_parameter(ColorLayer layer)
    {
        if (layer == ColorLayer::BACKGROUND) {
            return 48;
        }
        return 38;
    }

    // Appends the 24-bit colour escape for value to out_buffer, with the same bounds as
    // append_escape().
    void append_truecolor_escape(char* out_buffer, std::size_t buffer_size,
        std::size_t* in_out_length, ColorLayer layer, const ColorValueData& value)
    {
        if (out_buffer == nullptr || buffer_size == 0 || in_out_length == nullptr) {
            return;
        }

        if (*in_out_length >= buffer_size) {
            return;
        }

        const std::size_t remaining = buffer_size - *in_out_length;
        const int layer_parameter = extended_color_parameter(layer);
        const int written = std::snprintf(out_buffer + *in_out_length, remaining,
            "\x1B[%d;2;%u;%u;%um",
            layer_parameter,
            static_cast<unsigned int>(value.red),
            static_cast<unsigned int>(value.green),
            static_cast<unsigned int>(value.blue));
        if (written <= 0) {
            return;
        }

        *in_out_length += static_cast<std::size_t>(written);
        if (*in_out_length >= buffer_size) {
            *in_out_length = buffer_size - 1;
        }
    }

    // Returns the 16-colour escape for the hue of an RGB triple with channels 0 to 5: the dominant
    // channel or pair picks the colour, and a strong one picks the bold foreground.
    const char* get_ansi_colour(ColorLayer layer, int red, int green, int blue)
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

        if (layer == ColorLayer::BACKGROUND) {
            return background_colour;
        }

        if (is_bright) {
            return bold_colour;
        }
        return dark_colour;
    }

    // Formats an xterm-256 escape code for RGB channels in 0-5 into the supplied buffer.
    const char* get_xterm_colour(ColorLayer layer, int red, int green, int blue,
        char (&out_escape_code)[24])
    {
        const int xterm_colour_index = 16 + (red * 36) + (green * 6) + blue;
        const int layer_parameter = extended_color_parameter(layer);
        std::snprintf(out_escape_code, sizeof(out_escape_code), "\033[%d;5;%c%c%cm",
            layer_parameter,
            '0' + (xterm_colour_index / 100),
            '0' + ((xterm_colour_index % 100) / 10),
            '0' + (xterm_colour_index % 10));
        return out_escape_code;
    }

} // namespace

bool is_valid_colour(std::string_view code)
{
    if (code.size() < static_cast<std::size_t>(RGB_COLOUR_CODE_LENGTH)) {
        return false;
    }

    const char layer_prefix = ascii::to_lower(code[0]);
    if (layer_prefix != 'f' && layer_prefix != 'b') {
        return false;
    }

    for (int digit_index = 1; digit_index < RGB_COLOUR_CODE_LENGTH; ++digit_index) {
        if (code[digit_index] < '0' || code[digit_index] > '5') {
            return false;
        }
    }

    return true;
}

int nearest_ansi_color(int red, int green, int blue)
{
    // One colour of the 16-colour palette as terminals commonly show it.
    struct AnsiColor {
        int red; // 8-bit red channel (0..255).
        int green; // 8-bit green channel (0..255).
        int blue; // 8-bit blue channel (0..255).
    };

    // Indexed by CNRM to CBWHT.
    static constexpr AnsiColor ANSI_PALETTE[] = {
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
    for (int index = 0; index < static_cast<int>(std::size(ANSI_PALETTE)); ++index) {
        const long red_distance = red - ANSI_PALETTE[index].red;
        const long green_distance = green - ANSI_PALETTE[index].green;
        const long blue_distance = blue - ANSI_PALETTE[index].blue;
        const long distance = red_distance * red_distance + green_distance * green_distance
            + blue_distance * blue_distance;
        if (distance < best_distance) {
            best_distance = distance;
            best_index = index;
        }
    }

    return best_index;
}

void render_slot(const ColorSlotData& slot, int fallback, const char* const* color_sequence,
    char* out_buffer, std::size_t capacity)
{
    if (out_buffer == nullptr || capacity == 0) {
        return;
    }
    const ColorValueData& foreground = slot.foreground;
    const ColorValueData& background = slot.background;
    out_buffer[0] = '\0';
    std::size_t length = 0;

    if (foreground.mode == ColorValueMode::TRUECOLOR) {
        append_truecolor_escape(out_buffer, capacity, &length, ColorLayer::FOREGROUND, foreground);
    } else {
        int ansi_index = fallback;
        if (foreground.mode == ColorValueMode::ANSI16) {
            ansi_index = foreground.ansi;
        }

        // Guard against corrupt or hand-edited character/account files; out-of-range ANSI
        // indices render as no color instead of indexing past color_sequence[].
        if (ansi_index > CNRM && ansi_index <= CBWHT) {
            append_escape(out_buffer, capacity, &length, color_sequence[ansi_index]);
        }
    }

    if (background.mode == ColorValueMode::TRUECOLOR) {
        append_truecolor_escape(out_buffer, capacity, &length, ColorLayer::BACKGROUND, background);
    } else if (background.mode == ColorValueMode::ANSI16) {
        const char* background_sequence = ansi_background_sequence(background.ansi);
        append_escape(out_buffer, capacity, &length, background_sequence);
    }
}

std::string_view letter_code(char letter)
{
    for (const ColourLetter& colour : COLOUR_LETTERS) {
        if (colour.letter == letter) {
            return colour.rgb_code;
        }
    }
    return { };
}

std::string_view color_escape(std::string_view code, ColorCapability capability,
    char (&out_scratch)[24])
{
    if (capability == ColorCapability::PLAIN) {
        return { };
    }

    if (!is_valid_colour(code)) {
        return ANSI_CLEAR;
    }

    ColorLayer layer = ColorLayer::FOREGROUND;
    if (ascii::to_lower(code[0]) == 'b') {
        layer = ColorLayer::BACKGROUND;
    }

    const int red = code[1] - '0';
    const int green = code[2] - '0';
    const int blue = code[3] - '0';
    if (capability == ColorCapability::ANSI) {
        return get_ansi_colour(layer, red, green, blue);
    }

    if (capability == ColorCapability::XTERM) {
        return get_xterm_colour(layer, red, green, blue, out_scratch);
    }

    constexpr int CHANNEL_STEP = 51; // Scales a cube digit, 0 to 5, to a channel of 0 to 255.
    const int layer_parameter = extended_color_parameter(layer);
    std::snprintf(out_scratch, sizeof(out_scratch), "\033[%d;2;%d;%d;%dm", layer_parameter,
        red * CHANNEL_STEP, green * CHANNEL_STEP, blue * CHANNEL_STEP);
    return out_scratch;
}

void render_color(std::string_view code, ColorCapability capability, std::string& out_text)
{
    if (code.size() == 1) {
        const char shorthand = code.front();
        code = letter_code(shorthand);
        if (code.empty()) {
            out_text.clear();
            return;
        }
    }
    char scratch[24];
    const std::string_view escape = color_escape(code, capability, scratch);
    out_text.assign(escape);
}
} // namespace rots::color_palette
