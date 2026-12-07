#ifndef MSDP_AUTOEXITS_BIT_H
#define MSDP_AUTOEXITS_BIT_H

#include <ctime>

// Gives a character saved before its MSDP preference bit meant MSDP the mode a new character
// starts in.

struct char_data;

// The start of 2025-09-26 UTC, the day the MSDP preference replaced autoexits in its bit. A
// character last saved before it holds the autoexits default, set for every new character, in
// that bit.
inline constexpr std::time_t MSDP_PREFERENCE_INTRODUCED_AT = 1758844800;

// Puts character in NEW_CHARACTER_MSDP_MODE when saved_last_logon, the time its save was written,
// is before MSDP_PREFERENCE_INTRODUCED_AT and its MSDP bit is set.
void apply_pre_msdp_save_mode(char_data& character, std::time_t saved_last_logon);

#endif // MSDP_AUTOEXITS_BIT_H
