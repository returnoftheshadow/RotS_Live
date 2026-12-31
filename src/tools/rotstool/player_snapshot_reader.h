#ifndef ROTS_ROTSTOOL_PLAYER_SNAPSHOT_READER_H
#define ROTS_ROTSTOOL_PLAYER_SNAPSHOT_READER_H

#include "rots/storage_fs/snapshot_file.h"
#include <cstddef>
#include <filesystem>
#include <set>
#include <string>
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

    // True for a folder a copy may leave out once the operator confirms it: accounts, plrobjs,
    // exploits, or one of their letter folders such as accounts/P-T. Never for players or its
    // letter folders, because a copy without characters is of no use.
    [[nodiscard]] static bool may_be_absent(std::string_view folder);

    // root must be an absolute path to a directory nobody writes to during the import. absent
    // names the folders the operator confirms the copy leaves out, each one may_be_absent().
    // A confirmed folder covers its letter folders.
    explicit PlayerSnapshotReader(std::filesystem::path root, std::set<std::string> absent = { });

    // Reads every player file and every empty folder in key order into out_files, without bytes
    // where import_reads() is false. Returns false on missing folders, confirmed-absent ones that
    // exist, any link, special or unreadable file, or past a limit; problems() then says which.
    [[nodiscard]] bool read(std::vector<rots::storage_fs::SnapshotFile>& out_files);

    // Reads the folders again and returns true when they still hold exactly files.
    [[nodiscard]] bool still_holds(const std::vector<rots::storage_fs::SnapshotFile>& files);

    // Why the last read() or still_holds() returned false: every folder that is missing or should
    // be, or else the one problem that stopped it.
    [[nodiscard]] const std::vector<Problem>& problems() const noexcept { return failures; }

private:
    // Record a problem and return false.
    bool fail(std::string_view reason, const std::filesystem::path& file = { }, int system = 0);
    // Return true when the folder can be listed. Records a problem unless its absence is accepted.
    bool check_folder(const std::string& folder);
    // Replace out_files with every player file and empty folder below the root, sorted by key and
    // without bytes.
    bool list(std::vector<rots::storage_fs::SnapshotFile>& out_files);
    // Load one listed file. Charges its size to in_out_total.
    bool load(rots::storage_fs::SnapshotFile& in_out_file, std::size_t& in_out_total);

    std::filesystem::path snapshot_root; // Absolute snapshot directory.
    std::set<std::string> absent_folders; // Folders that must not exist.
    std::vector<Problem> failures; // Added to by fail().
};

} // namespace rotstool

#endif
