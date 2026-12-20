#ifndef ROTS_OPERATIONAL_IMPORT_REPORT_H
#define ROTS_OPERATIONAL_IMPORT_REPORT_H

#include "rots/persistence_codec/decode_issues.h"
#include "rots/storage_fs/file_issue_sink.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <iosfwd>
#include <optional>
#include <string_view>
#include <vector>

namespace rotstool::operational {

// The origin of a problem, independent of file names or displayed identities.
enum class Store {
    COMMAND, // Whole request or directory.
    BOARDS, // Bulletin board posts and projections.
    MAIL, // Letters or mailbox groups.
    KILLS, // Complete kill history.
    BANS // Site restrictions.
};
// The step active when the failure was observed.
enum class Phase {
    SOURCE, // Snapshot inventory or read.
    DESTINATION, // Scratch root inspection.
    VALIDATE, // Layout, values and budgets.
    OPEN, // Begin a single batch.
    STAGE, // Queue one output artifact.
    COMMIT, // Publish or roll back the batch.
    VERIFY // Reopen and compare the result.
};
// Distinguish all outputs of a single board.
enum class Artifact {
    DATA, // Primary JSON document.
    INDEX, // Board navigation.
    HTML // Rendered posts.
};

// A safe label for a source collection or one published file.
struct Location {
    Store store = Store::COMMAND; // Collection, or command-wide scope.
    std::size_t number = 0; // Board vnum or one-based mailbox group.
    Artifact artifact = Artifact::DATA; // Projection for a companion file.
    std::optional<std::size_t> header = { }; // Lowest original header byte for the mailbox.
    std::optional<std::size_t> bytes = { }; // Measured target size or input allowance.
    bool cleanup_failed = false; // This batch item left scratch to inspect.
};

// Collect one command's diagnostics synchronously. Outlive the source and destination.
// Only fixed labels and numeric positions may cross this boundary.
class ImportReport final : public rots::storage_fs::FileIssueSink {
public:
    // Select context before calling the filesystem or a codec.
    void bind(Phase phase, Location location) noexcept;
    // Capture a backend issue without allocation, stream I/O or exceptions.
    void record(const rots::storage_fs::FileIssue& issue) noexcept override;
    // Collect during preflight only. Retain every warning outside the error allowance.
    // Copying warnings may allocate before a transaction exists.
    void collect(Location location, const rots::persistence_codec::DecodeIssues& issues);
    // Record a fixed, non-sensitive reason with static lifetime in the active scope.
    void reject(std::string_view reason) noexcept;
    // Link a one-based output mismatch to its original source position.
    void mismatch(std::size_t output, const rots::persistence_codec::SourcePosition& source) noexcept;
    // Number of errors observed, regardless of retained detail.
    [[nodiscard]] std::size_t errors() const noexcept { return observed; }
    // Output after publication decisions. A broken stream cannot change the exit.
    void print(int code, std::ostream& out, std::ostream& err) const noexcept;

    std::vector<Location> targets; // Fixed stage order. Only cleanup flags change after opening.
    std::array<std::optional<std::size_t>, 4> counts { }; // Posts, letters, kills, bans. Absent when unchecked.
    std::vector<std::int32_t> absent; // Catalog vnums with no input.
    bool excluded_mail_board = false; // The unrelated board mail file was present.
    bool complete = true; // False after incomplete framing, unsafe roots or resource exhaustion.

private:
    // Safe coordinates for a draft encountered in a fully decoded board.
    struct DraftWarning {
        std::size_t vnum; // Board object number in the catalog.
        rots::persistence_codec::BoardDraft draft; // Original position and message number.
    };

    // One bounded observation, containing no input strings.
    struct Detail {
        Phase phase; // Step that observed this failure.
        Location location; // Safe collection coordinates.
        std::string_view reason; // Fixed application label.
        std::optional<rots::persistence_codec::DecodeIssue> decode = { }; // Original source position.
        std::optional<rots::storage_fs::FileIssue> file = { }; // Backend operation and system code.
        std::size_t output = 0; // One-based position of a mismatched entry.
        rots::persistence_codec::SourcePosition original = { }; // Pre-sort coordinates of that entry.
    };

    void append(Detail detail) noexcept;
    static void describe(const Detail& detail, std::ostream& err);

    Phase current = Phase::VALIDATE; // Active step.
    Location active; // Explicit context for single reads.
    std::vector<DraftWarning> drafts; // In catalog order, then display order.
    std::vector<std::size_t> ignored_blocks; // Byte offsets from DecodeIssues::ignored_blocks, in file order; one warning each.
    std::array<Detail, 100> details { }; // Shared validation and verification allowance.
    std::array<std::optional<Detail>, 4> critical { }; // First publication, rollback, cleanup and verification failures.
    std::size_t used = 0; // Populated ordinary slots.
    std::size_t observed = 0; // Total including suppressed diagnostics.
    std::array<std::size_t, 5> failures { }; // Command, boards, mail, kills and bans, including omissions.
    std::size_t wide_references = 0; // References beyond the legacy unindexed range.
    std::size_t wide_rows = 0; // Distinct rows containing those references.
};

} // namespace rotstool::operational
#endif
