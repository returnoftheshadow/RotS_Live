#ifndef ACCOUNT_ERRORS_H
#define ACCOUNT_ERRORS_H

#include <cstddef>
#include <ctime>
#include <string>
#include <vector>

// Account and character failures this boot, kept so an immortal can ask about them afterwards.
//
// Every one of these already reached the log at the moment it happened, and the log is where the
// detail lives. What was missing is retrieval: a player reports "my character is gone" or "it would
// not convert" hours later, and the lines have scrolled away. This holds the last
// MAX_RECORDED_ERRORS of them in memory -- fixed size, nothing allocated until something fails, and
// no disk touched at any point.
namespace account_errors {

// Maximum number of distinct failure entries kept in the ring buffer.
static constexpr std::size_t MAX_RECORDED_ERRORS = 100;

// Bounds one stored entry so a long path or reader message cannot make the ring grow without limit.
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

// Records one failure AND announces it, so the two can never disagree: an
// "ACCTERR <source> acct=<account> char=<character>: <reason>" line to the log and the mudlog.
// The fixed field order is what makes `acct=<x> char=<y>` a precise grep for one character on one
// account. Either name may be empty; it renders as "?" rather than vanishing, so the shape of the
// line never changes.
// `actor` names the immortal who asked for the operation, when a person did; it renders as an
// extra " by=<actor>" field and is omitted entirely otherwise, so the acct=/char= prefix a grep
// keys on stays the same either way.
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
