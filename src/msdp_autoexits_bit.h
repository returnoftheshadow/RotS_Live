#ifndef MSDP_AUTOEXITS_BIT_H
#define MSDP_AUTOEXITS_BIT_H

#include <ctime>

// One-time migration for character saves written before the MSDP preference existed.

struct char_data;

// 2025-09-26 00:00:00 UTC: when PRF_MSDP replaced the legacy autoexits bit. Saves written before
// this timestamp carry the old autoexits default (set on every new character).
inline constexpr std::time_t MSDP_PREFERENCE_INTRODUCED_AT = 1758844800;

// Switches `character` to NEW_CHARACTER_MSDP_MODE if `saved_last_logon` precedes
// MSDP_PREFERENCE_INTRODUCED_AT and `msdp_mode_of(character)` is not `msdp_mode::off`.
void apply_pre_msdp_save_mode(char_data& character, std::time_t saved_last_logon);

#endif // MSDP_AUTOEXITS_BIT_H
