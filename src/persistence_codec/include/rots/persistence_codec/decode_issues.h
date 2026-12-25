#ifndef ROTS_PERSISTENCE_CODEC_DECODE_ISSUES_H
#define ROTS_PERSISTENCE_CODEC_DECODE_ISSUES_H

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace rots::persistence_codec {

// Coordinates in the original input. Zero is a valid byte offset.
struct SourcePosition {
    std::optional<std::size_t> item = { }; // One-based row, post or token group.
    std::optional<std::size_t> offset = { }; // Field byte or mail header byte.
    std::optional<std::size_t> block = { }; // Offending mail block byte, when known.
};

// Safe labels for fields whose contents must stay private.
enum class DecodeField {
    FILE_SIZE, // Whole source length.
    RECORD, // Entry framing or count.
    KILLER, // Credited player ID.
    VICTIM, // Defeated player ID.
    LEVEL, // Site restriction type.
    SITE, // Restricted site.
    DATE, // Creation timestamp.
    BOARD_COUNT, // Number of posts.
    BOARD_COUNTER, // Highest number issued.
    BOARD_NUMBER, // Individual post number.
    BOARD_HEADING, // Heading length or text.
    BOARD_BODY, // Body length or text.
    MAIL_SENDER, // Sender name slot.
    MAIL_RECIPIENT, // Delivery name slot.
    MAIL_BODY, // One body chunk or the complete length.
    MAIL_LINK, // Next block reference.
    MAIL_BLOCK, // Block type or ownership.
    MAIL_GROUP, // Distinct mailboxes.
    ACTOR // Staff name.
};

// Stable refusal codes, independent of message text.
enum class DecodeReason {
    LIMIT, // A size or count exceeded its ceiling.
    TRUNCATED, // A required field or record was incomplete.
    NEGATIVE_ID, // A stored player ID was below 0.
    MAIL_OWNED, // A previously claimed continuation was referenced again.
    MAIL_ORPHAN, // No live header claimed this continuation.
    INVALID_VALUE // The field has no supported interpretation.
};

// One recorded field failure, carrying location and code without source bytes.
struct DecodeIssue {
    SourcePosition source; // Coordinates before sorting.
    DecodeField field; // What the operator should inspect.
    DecodeReason reason; // Why the decoder refused the field.
};

// Original identity of a post saved without a body, before conversion to empty text.
struct BoardDraft {
    std::size_t post; // One-based display position in the legacy board.
    std::int32_t message_number; // Saved number, which can have gaps.
};

// Collects bounded field diagnostics, output source positions, and legacy decode metadata.
// Supply a fresh collector per legacy decode call; the decoder borrows it only for that call.
struct DecodeIssues {
    // Creates a collector retaining at most max_details failure entries while counting all observed failures.
    explicit DecodeIssues(std::size_t max_details = 100)
        : limit(max_details)
    {
    }

    // Count every failure, retaining only the first limit details.
    void report(const SourcePosition& source, DecodeField field, DecodeReason reason)
    {
        ++observed;
        if (details.size() < limit) {
            details.push_back({ source, field, reason });
        }
    }

    std::size_t observed = 0; // Includes details omitted for space.
    bool complete = true; // False if framing or limits stopped inspection.
    std::vector<DecodeIssue> details; // First failures in scan order with original coordinates.
    std::vector<SourcePosition> positions; // One per output entry on success, in output order.
    std::vector<BoardDraft> drafts; // Successful board decode only, bounded by board capacity.
    std::size_t wide_references = 0; // Positive IDs beyond the old unindexed encoding.
    std::size_t wide_rows = 0; // Kill rows containing one or more such IDs.
    std::size_t kills_without_player_killer = 0; // Kill rows with killer 0: an orc follower or a lost ID.
    std::size_t kills_without_victim = 0; // Kill rows with victim 0: a lost ID.
    std::vector<std::size_t> ignored_blocks; // File-order byte offsets of unknown-tag blocks skipped by decode_legacy_mail.

private:
    std::size_t limit; // Detail allowance for this file.
};

} // namespace rots::persistence_codec

#endif
