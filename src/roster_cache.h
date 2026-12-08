#ifndef ROSTER_CACHE_H
#define ROSTER_CACHE_H

#include "structs.h"

#include <string>

namespace roster_cache {

// Compact per-character data needed to render and sort account roster rows without re-reading the
// full character JSON file. Display name comes from account.characters and side derives from race.
struct RosterSummary {
    // Character level read from the character file.
    unsigned char level = 0;
    // Character race ID read from the character file; used to derive side via other_side_num().
    unsigned char race = 0;
    // True when the character file was read and parsed; false renders as "[ ?? ???]" and is cached
    // to avoid repeatedly parsing broken files.
    bool readable = false;
    // Clamped square_root[] indices (0..170) per profession; stored as short so unvalidated inputs
    // cannot wrap in a single byte.
    short prof_coof[MAX_PROFS + 1] = { 0 };
};

// Populates `*summary` for one linked character, reading from disk only on a cache miss (or when
// caching is disabled).
// - Returns false only when `summary` is null.
// - Unreadable or missing character files return true with `summary->readable == false`.
// - Bug: the cache key omits `account_name` even though the reader enforces account ownership, so
//   a cached call with a non-owning `account_name` stores `readable == false` and poisons later
//   lookups for the real owner.
bool get(const std::string& root_directory, const std::string& account_name,
    const std::string& character_name, RosterSummary* summary);

// Evicts the cached entry for one character under `root_directory`.
// Called from write_account_character_file() so frequent autosaves do not flush the entire cache.
void invalidate_character(const std::string& root_directory, const std::string& character_name);

// Evicts all cached entries. Call in test fixtures for isolation.
void clear();

// Enables or disables memoization in get(). Defaults to false so tests keep uncached behavior;
// the live server enables it at boot.
void set_enabled(bool enabled);
// Returns true when get() memoizes lookups.
bool is_enabled();

// Signature of the backing on-disk character reader invoked by get() on a cache miss.
using ReaderFn = bool (*)(const std::string&, const std::string&, const std::string&,
    char_file_u*, std::string*);

// Test seam: overrides the backing reader used by get(). Pass nullptr to restore
// account::read_account_character_file(). Not thread-safe.
void set_backing_reader_for_testing(ReaderFn reader);

} // namespace roster_cache

#endif
