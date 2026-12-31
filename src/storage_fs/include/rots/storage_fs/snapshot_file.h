#ifndef ROTS_STORAGE_FS_SNAPSHOT_FILE_H
#define ROTS_STORAGE_FS_SNAPSHOT_FILE_H

#include <string>

namespace rots::storage_fs {

// One file of a trusted offline export. The key is a lib-relative path with '/' separators
// and may hold names the host file system rejects.
struct SnapshotFile {
    // Original path including the account or legacy character bucket. In a snapshot for
    // plan_player_import(), a key that ends in '/' is a folder that holds nothing.
    std::string key;
    // Complete original file, potentially sensitive. Empty for a file the reader of the export
    // does not need, such as one import_reads() excludes.
    std::string bytes;
};

} // namespace rots::storage_fs

#endif
