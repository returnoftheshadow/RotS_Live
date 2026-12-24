#ifndef ROTS_STORAGE_FS_FILE_ISSUE_SINK_H
#define ROTS_STORAGE_FS_FILE_ISSUE_SINK_H

#include "rots/storage_ports/store_result.h"
#include <cstddef>
#include <filesystem>
#include <string_view>

namespace rots::storage_fs {

// Identifies which kind of store operation produced a FileIssue.
enum class FileScope {
    ROOT, // Store root, with no item.
    SINGLE, // One independent key.
    LISTING, // Child position within a directory scan.
    BATCH // Attempted write in staging order.
};

// Native code units of one directory entry's name.
using EntryName = std::basic_string_view<std::filesystem::path::value_type>;

// One failure without payload data. The caller knows the active source or destination.
struct FileIssue {
    FileScope scope; // Namespace for the position.
    std::size_t item; // One-based position, or zero when unavailable.
    std::string_view action; // Fixed label with static storage duration.
    storage_ports::StoreError reason; // Storage contract result for this step.
    int platform_error; // Numeric system code, zero when unavailable.
    // Refused entry, empty outside LISTING. Unescaped, and valid only during record().
    EntryName child = { };
};

// Synchronous observer borrowed for the store lifetime.
class FileIssueSink {
public:
    virtual ~FileIssueSink() = default;
    // Copy the issue into bounded storage without allocation, I/O, or calling back into the store.
    virtual void record(const FileIssue& issue) noexcept = 0;
};

} // namespace rots::storage_fs

#endif
