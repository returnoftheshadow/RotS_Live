#ifndef MSDP_MODE_H
#define MSDP_MODE_H

#include <optional>
#include <string_view>

// Per-character MSDP delivery mode, configured via `set msdp` and stored in two preference bits.

struct char_data;

// Controls which MSDP variable values are sent to a character's client while in the game.
enum class msdp_mode {
    off, // Send no MSDP variable values (blocks updates and SEND).
    always, // Send every variable as it changes, whether reported or not.
    standard, // Send only variables the client has asked for via REPORT.
};

// Default MSDP mode assigned to newly created characters.
inline constexpr msdp_mode NEW_CHARACTER_MSDP_MODE = msdp_mode::standard;

// Returns `character`'s active MSDP mode from its preference flags (PRF_MSDP alone -> always,
// PRF_MSDP + PRF_MSDP_STANDARD -> standard, otherwise off). NPCs are always `off`.
msdp_mode msdp_mode_of(const char_data& character);

// Updates `character`'s two MSDP preference bits to `mode`.
void set_msdp_mode(char_data& character, msdp_mode mode);

// Returns the display/command name for `mode`: "off", "always", or "standard".
const char* msdp_mode_name(msdp_mode mode);

// Parses a mode name (case-insensitive), returning std::nullopt if unrecognized.
// Accepts "on" as a legacy alias for "always".
std::optional<msdp_mode> msdp_mode_named(std::string_view name);

#endif // MSDP_MODE_H
