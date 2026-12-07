#ifndef MSDP_AUTOEXITS_BIT_H
#define MSDP_AUTOEXITS_BIT_H

#include <ctime>

// The MSDP preference bit of a character saved before the bit meant MSDP. It was the autoexits
// preference until then, set for every new character, so such a character holds the autoexits
// default there and never chose MSDP.

struct char_data;

// The start of 2025-09-26 UTC, the day the MSDP preference replaced autoexits in its bit. A
// character last saved before it holds the autoexits default in that bit.
inline constexpr std::time_t MSDP_PREFERENCE_INTRODUCED_AT = 1758844800;

// Puts character in NEW_CHARACTER_MSDP_MODE when saved_last_logon, the time its save was written,
// is before MSDP_PREFERENCE_INTRODUCED_AT and its MSDP bit is set; a save time of 0, never written,
// counts as before. Leaves every other character as it is.
void replace_autoexits_msdp_bit(char_data& character, std::time_t saved_last_logon);

#endif // MSDP_AUTOEXITS_BIT_H
