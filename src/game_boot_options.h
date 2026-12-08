#ifndef GAME_BOOT_OPTIONS_H
#define GAME_BOOT_OPTIONS_H

// Game-wide settings staff can change without a code change. Read once at boot from
// lib/misc/game_boot_options.json; changes take effect at the next reboot. A missing file,
// missing key, or bad value falls back to the built-in default and never stops the boot.

#include "interpre.h"

#include <ctime>
#include <string>
#include <vector>

// Default path relative to the server's lib/ working directory.
constexpr const char* BOOT_OPTIONS_PATH = "misc/game_boot_options.json";

// Indices into BOOT_OPTION_DEFS and boot_options_values::v:
// - BOOT_BANK_SLOTS: maximum item slots in each bank vault.
// - BOOT_BANK_COIN_LIMIT_GOLD: maximum gold a single bank vault can hold.
// - BOOT_DAILY_REBOOT_HOUR_UTC: UTC hour of the daily reboot and bank fee-day boundary.
// - BOOT_OPTION_COUNT: sentinel count sizing BOOT_OPTION_DEFS and boot_options_values::v.
enum { BOOT_BANK_SLOTS,
    BOOT_BANK_COIN_LIMIT_GOLD,
    BOOT_DAILY_REBOOT_HOUR_UTC,
    BOOT_OPTION_COUNT };

// Static metadata and validation bounds for one boot option.
struct boot_option_def {
    // JSON key and command-line setting name.
    const char* name;
    // Built-in default value used when the file or key is missing or invalid.
    int def;
    // Minimum allowed integer value (inclusive).
    int min;
    // Maximum allowed integer value (inclusive).
    int max;
    // Human-readable description shown by do_gameoptions.
    const char* what;
};
// Metadata table indexed by the BOOT_* enum constants.
extern const boot_option_def BOOT_OPTION_DEFS[BOOT_OPTION_COUNT];

// Snapshot of integer values for all boot options.
struct boot_options_values {
    // Option values indexed by the BOOT_* enum constants.
    int v[BOOT_OPTION_COUNT];
};

// Returns a boot_options_values populated with each option's built-in default.
boot_options_values boot_options_defaults();
// Parses JSON option overrides onto built-in defaults.
// Unknown keys are ignored and out-of-range values fall back to defaults, appending messages
// to `warnings` (if non-null). Malformed JSON or non-integer values return all defaults with
// a single unreadable-file warning.
boot_options_values boot_options_parse(const std::string& json, std::vector<std::string>* warnings);
// Formats `values` as a pretty-printed JSON object containing all BOOT_OPTION_DEFS keys.
std::string boot_options_serialize(const boot_options_values& values);
// Returns the BOOT_* index matching `name`, or -1 if unknown.
int boot_option_index(const std::string& name);

// Reads `path` into both running and pending option values, logging each parse warning.
// Marks the file unreadable if it exists on disk but cannot be opened or parsed.
void boot_options_load(const char* path = BOOT_OPTIONS_PATH);
// Returns the value in use for this boot for `index`.
// Bug: does not bounds-check `index` against [0, BOOT_OPTION_COUNT).
int boot_option(int index);
// Returns the pending value (stored on disk, active after next reboot) for `index`.
// Bug: does not bounds-check `index` against [0, BOOT_OPTION_COUNT).
int boot_option_pending(int index);
// Validates `value`, atomically rewrites `path` via `<path>.tmp`, and updates pending state.
// Returns false and writes a reason to `*error` if the file was unreadable at boot, `value`
// is out of range, or writing/renaming fails.
// Bug: does not bounds-check `index` and dereferences `error` without a null check.
bool boot_option_set(int index, int value, std::string* error, const char* path = BOOT_OPTIONS_PATH);
// Overwrites the running value for `index` in place (test helper).
// Bug: does not bounds-check `index` against [0, BOOT_OPTION_COUNT).
void boot_options_set_running_for_tests(int index, int value);
// Returns true if the options file existed at boot but could not be read or parsed.
// When true, defaults are in use and boot_option_set refuses so the file is not overwritten.
bool boot_options_file_unreadable();

// Minutes until the routine daily reboot for which a notice is due at `now`:
// 30, 5, 4, or 1; 0 when it is time to reboot; -1 otherwise.
// Evaluated in UTC so the reboot never shifts with daylight saving.
int daily_reboot_minutes_left(time_t now, int reboot_hour_utc);

// Immortal command (`gameoptions`) to list boot options or schedule a change for next reboot.
ACMD(do_gameoptions);

#endif
