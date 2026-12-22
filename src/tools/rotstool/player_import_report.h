#ifndef ROTS_ROTSTOOL_PLAYER_IMPORT_REPORT_H
#define ROTS_ROTSTOOL_PLAYER_IMPORT_REPORT_H

#include "import_outcome.h"
#include "input_name.h"
#include "player_snapshot_reader.h"
#include "rots/storage_fs/file_issue_sink.h"
#include "rots/storage_fs/player_import_plan.h"
#include <array>
#include <cstddef>
#include <iosfwd>
#include <string_view>
#include <vector>

namespace rotstool {

// Collects one player import's results and prints them. Names only snapshot files, and of those
// only the ones an operator must look at. Never holds a password, a hash or file contents.
class PlayerImportReport final : public rots::storage_fs::FileIssueSink {
public:
    // Enter a step. Later failures belong to it.
    void enter(Phase phase) noexcept { current = phase; }
    // Record a storage failure in the destination without allocating.
    void record(const rots::storage_fs::FileIssue& issue) noexcept override;
    // Record a fixed reason with static lifetime.
    void reject(std::string_view reason) noexcept;
    // Record why the snapshot could not be read.
    void reject(const PlayerSnapshotReader::Problem& problem) noexcept;
    // Record why no plan could be made. snapshot supplies the file's name.
    void reject(const rots::storage_fs::PlayerImportRefusal& refusal,
        const std::vector<rots::storage_fs::SnapshotFile>& snapshot) noexcept;
    // Keep the plan's totals and the names of its held and rescued files.
    void describe(const rots::storage_fs::PlayerImportPlan& plan,
        const std::vector<rots::storage_fs::SnapshotFile>& snapshot);
    // Number of failures, printed or not. Held characters are not failures.
    [[nodiscard]] std::size_t errors() const noexcept { return observed; }
    // Print the details to err and one summary line to out. A broken stream changes nothing.
    void print(int code, std::ostream& out, std::ostream& err) const noexcept;

    // publish_once clears this when an exception cuts the check short. print() has no use for it:
    // the exception is one of the failures it lists.
    bool complete = true;

private:
    // One failure.
    struct Failure {
        Phase phase = Phase::SOURCE; // Step that observed it.
        std::string_view reason; // Fixed label.
        InputName input; // Snapshot file, empty when it is not about one.
        std::string_view action; // Filesystem operation, empty for none.
        int system = 0; // Platform error number, 0 for none.
    };

    // One held or rescued file.
    struct Notice {
        InputName input; // Snapshot file.
        std::string_view detail; // Reason, or the first section lost.
        InputName character; // Name of the held character, empty for a file or a rescue.
    };

    // Keep a failure while there is room, and count it always.
    void append(const Failure& failure) noexcept;

    Phase current = Phase::SOURCE; // Active step.
    std::array<Failure, 20> failures { }; // First failures, in order.
    std::size_t used = 0; // Entries of failures in use.
    std::size_t observed = 0; // All failures.
    std::vector<Notice> held; // Held characters and files to print, in snapshot order.
    std::vector<Notice> rescued; // Rescued object files to print, in snapshot order.
    rots::storage_fs::PlayerImportCounts counts; // Totals of the plan.
    std::size_t files = 0; // Files the plan publishes.
    bool planned = false; // True once describe() ran, so the totals mean something.
};

} // namespace rotstool

#endif
