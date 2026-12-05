#ifndef MSDP_MODE_H
#define MSDP_MODE_H

#include <optional>
#include <string_view>

// A character's MSDP mode: how MSDP data reaches its client in the game, chosen with 'set msdp'
// and held in two of its preference bits.

struct char_data;

// How MSDP data reaches a character's client in the game.
enum class msdp_mode {
    off, // Nothing is sent.
    always, // Every variable is sent as it changes, reported or not.
    standard, // Only the variables the client reports are sent.
};

// The mode a new character starts in.
inline constexpr msdp_mode NEW_CHARACTER_MSDP_MODE = msdp_mode::standard;

// The mode character's preferences choose: PRF_MSDP alone is 'always', PRF_MSDP with
// PRF_MSDP_STANDARD is 'standard', and without PRF_MSDP it is 'off'. An NPC, such as a mob an
// immortal has switched into, is always in 'off'.
msdp_mode msdp_mode_of(const char_data& character);

// Puts character in mode by setting its two MSDP preference bits. Saves and the account-wide
// preference copy carry the bits as they are; every other change of mode goes through here.
void set_msdp_mode(char_data& character, msdp_mode mode);

// The word players type and read for mode: "off", "always" or "standard".
const char* msdp_mode_name(msdp_mode mode);

// The mode a word names in any case, if it names one; "on" is the older name of "always".
std::optional<msdp_mode> msdp_mode_named(std::string_view name);

#endif // MSDP_MODE_H
