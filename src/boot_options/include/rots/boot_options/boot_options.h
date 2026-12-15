#pragma once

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
    BankSlots, // Item capacity per vault.
    BankCoinLimitGold, // Gold capacity per vault.
    DailyRebootHourUtc, // Reboot and bank fee boundary.
    Count // Extent only, never a valid option.
};

// Metadata for one staff-editable option.
struct OptionSpec {
    const char* name; // Exact JSON and command key.
    int default_value; // Fallback for an absent setting.
    int min_value; // Inclusive lower bound.
    int max_value; // Inclusive upper bound.
    const char* description; // Staff-facing help.
};

// One snapshot in schema order.
struct Values {
    std::array<int, static_cast<std::size_t>(OptionId::Count)> entries {}; // Indexed by valid OptionId.

    // Read a setting by schema key.
    int operator[](OptionId option) const { return entries[static_cast<std::size_t>(option)]; }
    // Update a setting after validation.
    int& operator[](OptionId option) { return entries[static_cast<std::size_t>(option)]; }
};

// Result of decoding one complete document.
struct ParseResult {
    Values values; // Accepted overrides, or all defaults for malformed text.
    bool malformed = false; // Fatal syntax or integer error.
    std::vector<std::string> warnings; // Ordered diagnostics, replaced on fatal failure.
};

// Look up metadata for a valid option.
[[nodiscard]] const OptionSpec& spec_for(OptionId option);
// Find an exact, case-sensitive key.
[[nodiscard]] std::optional<OptionId> find_option(std::string_view name);
// Validate before narrowing the supplied value.
[[nodiscard]] bool is_in_range(OptionId option, std::int64_t value);
// Return the built-in configuration.
[[nodiscard]] Values defaults();
// Blank text uses defaults. Unknown and out-of-range entries leave prior values intact.
[[nodiscard]] ParseResult parse(std::string_view text);
// Format every setting in schema order with a final newline.
[[nodiscard]] std::string serialize(const Values& values);
// Return 30, 5, 4 or 1 at notice times, 0 during the two reboot minutes, otherwise -1.
[[nodiscard]] int daily_reboot_minutes_left(std::int64_t epoch_seconds_utc, int reboot_hour_utc);

} // namespace rots::boot_options
