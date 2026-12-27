#ifndef GAME_BOOT_OPTIONS_H
#define GAME_BOOT_OPTIONS_H

// Game-wide settings staff can change without a code change. Read once at boot from
// lib/misc/game_boot_options.json. A change takes effect when it is set, or at the next reboot
// for a setting marked reboot (one the running game can't take mid-run). A missing file,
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
// - BOOT_SHAPE_COPY: 1 lets builders use shape copy and shape reset on this port; 0 (default) refuses them.
// - BOOT_PERF_TIMER: 1 (default) times each pulse (perf_monitor.h); 0 switches the timer off.
// - BOOT_BACKGROUND_LOG: 1 writes the server log and last_cmds on a thread of their own
//   (server_log.h), so that a slow disk does not stop the game; 0 (default) writes each line at once.
// - BOOT_OPTION_COUNT: sentinel count sizing BOOT_OPTION_DEFS and boot_options_values::v.
enum { BOOT_BANK_SLOTS,
    BOOT_BANK_COIN_LIMIT_GOLD,
    BOOT_DAILY_REBOOT_HOUR_UTC,
    BOOT_SHAPE_COPY,
    BOOT_PERF_TIMER,
    BOOT_BACKGROUND_LOG,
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
    // Human-readable description shown by do_gameoptions: 29 characters at most,
    // " (at reboot)" included, to keep the line within 78.
    const char* what;
    // True when a change waits for the next reboot; false when it takes effect when set.
    bool reboot;
};
// Metadata table indexed by the BOOT_* enum constants.
extern const boot_option_def BOOT_OPTION_DEFS[BOOT_OPTION_COUNT];

// Indices into BOOT_TEXT_OPTION_DEFS and boot_options_values::text:
// - BOOT_TEXT_LIVE_LIB: live's lib directory as this port sees it; shape copy/reset read
//   object versions from it. Empty: live's versions are not checked.
// - BOOT_TEXT_OPTION_COUNT: sentinel count.
enum { BOOT_TEXT_LIVE_LIB,
    BOOT_TEXT_OPTION_COUNT };

// Longest text value a text option takes.
constexpr int BOOT_TEXT_OPTION_MAX = 200;

// Static metadata for one text boot option; every text option defaults to empty.
struct boot_text_option_def {
    // JSON key and command-line setting name.
    const char* name;
    // Human-readable description shown by do_gameoptions.
    const char* what;
    // True when a change waits for the next reboot; false when it takes effect when set.
    bool reboot;
};
// Metadata table indexed by the BOOT_TEXT_* enum constants.
extern const boot_text_option_def BOOT_TEXT_OPTION_DEFS[BOOT_TEXT_OPTION_COUNT];

// Snapshot of values for all boot options.
struct boot_options_values {
    // Option values indexed by the BOOT_* enum constants.
    int v[BOOT_OPTION_COUNT];
    // Text option values indexed by the BOOT_TEXT_* enum constants.
    std::string text[BOOT_TEXT_OPTION_COUNT];
};

// Returns a boot_options_values populated with each option's built-in default.
boot_options_values boot_options_defaults();
// Parses JSON option overrides onto built-in defaults.
// Unknown keys are ignored and signed 64-bit integer values outside an option's bounds fall back
// to defaults, appending messages to `warnings` (if non-null). Malformed JSON, non-integer values,
// or integers outside signed 64-bit (`int64_t`) range return all defaults with a single
// unreadable-file warning.
boot_options_values boot_options_parse(const std::string& json, std::vector<std::string>* warnings);
// Formats `values` as a pretty-printed JSON object containing all BOOT_OPTION_DEFS keys.
std::string boot_options_serialize(const boot_options_values& values);
// Returns the BOOT_* index matching `name`, or -1 if unknown.
int boot_option_index(const std::string& name);
// Returns the BOOT_TEXT_* index matching `name`, or -1 if unknown.
int boot_text_option_index(const std::string& name);

// Loads `path` into running and pending option values, logging any warnings.
// Marks the file unreadable if it exists on disk but cannot be opened or parsed.
void boot_options_load(const char* path = BOOT_OPTIONS_PATH);
// Returns the value in use for this boot (`index` must be in [0, BOOT_OPTION_COUNT)).
int boot_option(int index);
// Returns the pending value active after the next reboot (`index` in [0, BOOT_OPTION_COUNT)).
int boot_option_pending(int index);
// Validates `value`, saves it to `path`, and updates the pending value for `index`, and the
// running value too unless the setting is marked reboot.
// Requires `index` in [0, BOOT_OPTION_COUNT) and non-null `error`; on failure returns false
// and writes a user-facing reason to `*error`.
bool boot_option_set(int index, int value, std::string* error, const char* path = BOOT_OPTIONS_PATH);
// Overwrites the running value for `index` in place (test helper; valid `index` required).
void boot_options_set_running_for_tests(int index, int value);
// Text option value in use for this boot (`index` in [0, BOOT_TEXT_OPTION_COUNT)).
const std::string& boot_text_option(int index);
// Text option value active after the next reboot.
const std::string& boot_text_option_pending(int index);
// As boot_option_set, for a text option; empty `value` clears it. Refuses control
// characters and values longer than BOOT_TEXT_OPTION_MAX. For BOOT_TEXT_LIVE_LIB it also
// refuses this port's own lib and a directory with no object files the game can read.
bool boot_text_option_set(int index, const std::string& value, std::string* error,
    const char* path = BOOT_OPTIONS_PATH);
// Overwrites the running text value for `index` in place (test helper).
void boot_text_options_set_running_for_tests(int index, const std::string& value);
// Returns true if the options file existed at boot but could not be read or parsed.
// When true, defaults are in use and boot_option_set refuses so the file is not overwritten.
bool boot_options_file_unreadable();

// Minutes until the routine daily reboot for which a notice is due at `now`:
// 30, 5, 4, or 1; 0 when it is time to reboot; -1 otherwise.
// Evaluated in UTC so the reboot never shifts with daylight saving.
int daily_reboot_minutes_left(time_t now, int reboot_hour_utc);

// Immortal command (`gameoptions`) to list boot options or change one.
ACMD(do_gameoptions);

#endif
