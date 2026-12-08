#ifndef ACCOUNT_ERRORS_H
#define ACCOUNT_ERRORS_H

#include <cstddef>
#include <ctime>
#include <string>
#include <vector>

// In-memory ring buffer of account and character failures seen during this boot, so immortals can
// inspect recent errors after log lines have scrolled past. Never touches disk.
namespace account_errors {

// Maximum number of distinct failure entries kept in the ring buffer.
static constexpr std::size_t MAX_RECORDED_ERRORS = 100;

// Maximum byte length stored for each string field in an Entry.
static constexpr std::size_t MAX_RECORDED_FIELD_LENGTH = 240;

// Subsystem phase where an account or character failure occurred.
enum class Source {
    // Boot walk failed to read a character file or quarantined an account record.
    Boot,
    // Legacy character failed to convert into account storage.
    Migration,
    // Character save was refused instead of writing to disk.
    Save,
};

// One recorded failure in the ring buffer.
struct Entry {
    // Unix timestamp when this failure was most recently recorded.
    std::time_t when = 0;
    // Number of times this failure has been recorded since it entered the ring.
    std::size_t occurrences = 1;
    // Subsystem phase that reported the failure.
    Source source = Source::Boot;
    // Account name involved, truncated to MAX_RECORDED_FIELD_LENGTH (may be empty).
    std::string account;
    // Character name involved, truncated to MAX_RECORDED_FIELD_LENGTH (may be empty).
    std::string character;
    // Immortal who initiated the operation, if any, truncated to MAX_RECORDED_FIELD_LENGTH.
    std::string actor;
    // Failure description, truncated to MAX_RECORDED_FIELD_LENGTH.
    std::string reason;
};

// Records one failure in the ring buffer and logs a new entry via vmudlog().
// - All string arguments are truncated to MAX_RECORDED_FIELD_LENGTH.
// - Empty account, character, or reason values render as "?" in the log line so the
//   "ACCTERR <source> acct=<account> char=<character>: <reason>" format stays grep-stable.
// - When `actor` is non-empty, " by=<actor>" is appended after `char=<character>`.
// - Duplicate entries matching (source, account, character, reason) increment `occurrences`,
//   refresh `when`, move to the newest position without evicting other entries, and do not
//   re-log via vmudlog().
// - Bug: deduplication ignores `actor`, so a repeat with a different (or empty) `actor`
//   overwrites the stored `actor` and is suppressed as a duplicate without calling vmudlog().
void record(Source source, const std::string& account, const std::string& character,
    const std::string& reason, const std::string& actor = std::string());

// Returns at most `limit` recorded entries, ordered newest first.
std::vector<Entry> recent(std::size_t limit);

// Returns the number of entries currently in the ring buffer.
std::size_t size();
// Removes all recorded entries from the ring buffer.
void clear();

// Returns the lowercase log label for `source` ("boot", "migration", "save", or "unknown").
const char* source_name(Source source);

} // namespace account_errors

#endif
