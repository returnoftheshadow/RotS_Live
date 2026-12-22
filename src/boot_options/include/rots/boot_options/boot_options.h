#ifndef ROTS_BOOT_OPTIONS_BOOT_OPTIONS_H
#define ROTS_BOOT_OPTIONS_BOOT_OPTIONS_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rots::boot_options {

// Stable schema order for values and serialized output.
enum class OptionId : std::size_t {
    BANK_SLOTS, // Item capacity per vault.
    BANK_COIN_LIMIT_GOLD, // Gold capacity per vault.
    DAILY_REBOOT_HOUR_UTC, // Reboot and bank fee boundary.
    SHAPE_COPY, // Whether builders may use shape copy and shape reset on this port.
    PERF_TIMER, // Whether each pulse is timed.
    COUNT // Extent only, never a valid option.
};

// The options whose value is text. Each is empty by default.
enum class TextOptionId : std::size_t {
    LIVE_LIB, // Live's lib directory as this port sees it; empty when live is not to be read.
    COUNT // Extent only, never a valid option.
};

// The most characters a text option's value may hold.
inline constexpr std::size_t MAX_TEXT_VALUE_LENGTH = 200;

// Metadata for one staff-editable number.
struct OptionSpec {
    const char* name; // Exact JSON and command key.
    int default_value; // Used when the file gives no usable value.
    int min_value; // Inclusive lower bound.
    int max_value; // Inclusive upper bound.
    const char* description; // Staff-facing help.
    bool waits_for_reboot; // Whether a change is used only from the next boot.
};

// Metadata for one staff-editable text.
struct TextOptionSpec {
    const char* name; // Exact JSON and command key.
    const char* description; // Staff-facing help.
    bool waits_for_reboot; // Whether a change is used only from the next boot.
};

// One value for every boot option.
struct Values {
    // Indexed by valid OptionId.
    std::array<int, static_cast<std::size_t>(OptionId::COUNT)> entries { };
    // Indexed by valid TextOptionId.
    std::array<std::string, static_cast<std::size_t>(TextOptionId::COUNT)> texts { };

    // The value of option, which must not be COUNT.
    int operator[](OptionId option) const { return entries[static_cast<std::size_t>(option)]; }
    // The value of option for writing. The caller checks is_in_range() first.
    int& operator[](OptionId option) { return entries[static_cast<std::size_t>(option)]; }
    // The text of option, which must not be COUNT.
    const std::string& operator[](TextOptionId option) const { return texts[static_cast<std::size_t>(option)]; }
    // The text of option for writing. The caller checks text_problem() first.
    std::string& operator[](TextOptionId option) { return texts[static_cast<std::size_t>(option)]; }
};

// Result of decoding one complete document.
struct ParseResult {
    Values values; // Accepted overrides, or all defaults for malformed text.
    bool malformed = false; // Fatal syntax or integer error.
    std::vector<std::string> warnings; // Ordered diagnostics, replaced on fatal failure.
};

// Look up metadata for a valid option.
[[nodiscard]] const OptionSpec& spec_for(OptionId option);
[[nodiscard]] const TextOptionSpec& spec_for(TextOptionId option);
// The option whose key is exactly name, case included; nullopt when there is none.
[[nodiscard]] std::optional<OptionId> find_option(std::string_view name);
// As find_option, for the text options.
[[nodiscard]] std::optional<TextOptionId> find_text_option(std::string_view name);
// Whether value lies between option's min_value and max_value, both included.
[[nodiscard]] bool is_in_range(OptionId option, std::int64_t value);
// Why text cannot be a text option's value, worded to follow "the value "; empty when it can.
[[nodiscard]] std::string text_problem(std::string_view text);
// Return the built-in configuration.
[[nodiscard]] Values defaults();
// Reads a JSON object of option keys with a whole number, or a string for a text option; blank
// text gives the defaults. The last accepted value for a key wins. An unknown key or an
// unacceptable value is ignored with a warning, which for a value says what is used instead.
// Malformed text gives the defaults, malformed set and a single warning.
[[nodiscard]] ParseResult parse(std::string_view text);
// Writes every option as JSON that parse() reads, numbers then texts in schema order, ending with
// a newline.
[[nodiscard]] std::string serialize(const Values& values);
// Return 30, 5, 4 or 1 at notice times, 0 during the two reboot minutes, otherwise -1.
[[nodiscard]] int daily_reboot_minutes_left(std::int64_t epoch_seconds_utc, int reboot_hour_utc);

} // namespace rots::boot_options

#endif
