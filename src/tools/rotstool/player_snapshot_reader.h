#ifndef ROTS_ROTSTOOL_PLAYER_SNAPSHOT_READER_H
#define ROTS_ROTSTOOL_PLAYER_SNAPSHOT_READER_H

#include "rots/storage_fs/player_migration.h"
#include <cstddef>
#include <filesystem>
#include <string_view>
#include <vector>

namespace rotstool {

// Reads the player folders of one frozen copy of the game's lib directory. Never writes.
class PlayerSnapshotReader {
public:
    // Why a read stopped.
    struct Problem {
        std::string_view reason; // Fixed label, empty when nothing went wrong.
        std::filesystem::path file; // Path below the snapshot root; empty for the root itself.
        int system = 0; // Platform error number, 0 for none.
    };

    // Most files, and most bytes in one file or in all of them, that a snapshot may hold.
    static constexpr std::size_t MAX_FILES = 500'000;
    static constexpr std::size_t MAX_FILE_BYTES = 8 * 1024 * 1024;
    static constexpr std::size_t MAX_TOTAL_BYTES = 1024 * 1024 * 1024;

    // root must be an absolute path to a directory nobody writes to during the import.
    explicit PlayerSnapshotReader(std::filesystem::path root);

    // Reads every player file in key order into out_files. Files the import only counts, such as
    // deleted characters, keep their key but no bytes. Returns false on any link, special or
    // unreadable file, or past a limit; problem() then says which.
    [[nodiscard]] bool read(std::vector<rots::storage_fs::SnapshotFile>& out_files);

    // Reads the folders again and returns true when they still hold exactly files.
    [[nodiscard]] bool still_holds(const std::vector<rots::storage_fs::SnapshotFile>& files);

    // The first problem of the last read() or still_holds().
    [[nodiscard]] const Problem& problem() const noexcept { return failure; }

private:
    // Record a problem and return false.
    bool fail(std::string_view reason, const std::filesystem::path& file = { }, int system = 0);
    // List every player file below the root, sorted by key and without bytes.
    bool list(std::vector<rots::storage_fs::SnapshotFile>& out_files);
    // Load one listed file. Charges its size to in_out_total.
    bool load(rots::storage_fs::SnapshotFile& in_out_file, std::size_t& in_out_total);

    std::filesystem::path snapshot_root; // Absolute snapshot directory.
    Problem failure; // Set by fail().
};

} // namespace rotstool

#endif
