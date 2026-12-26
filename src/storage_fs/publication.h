#ifndef ROTS_STORAGE_FS_PUBLICATION_H
#define ROTS_STORAGE_FS_PUBLICATION_H

#include "rots/storage_fs/atomic_file_store.h"
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace rots::storage_fs::detail {

// One staged change: new bytes for a key, or its removal. Owns its data until commit or discard.
struct Replacement {
    std::filesystem::path key; // Relative destination.
    std::optional<std::string> bytes; // Absent for erase, distinct from an empty file.
    WriteOptions options { }; // Access and creation policy for replacements.
};

// Renames and removes files for commit_files. Virtual so tests can inject failures.
class FileOperations {
public:
    virtual ~FileOperations() = default;
    // Atomically rename from onto destination, replacing any file there. Returns the platform
    // error, empty on success.
    [[nodiscard]] virtual std::error_code rename(
        const std::filesystem::path& from, const std::filesystem::path& destination) const noexcept;
    // Remove one file or empty directory. A missing entry is not an error. Returns the platform
    // error, empty on success.
    [[nodiscard]] virtual std::error_code remove(const std::filesystem::path& file) const noexcept;
};

// Publish changes in order under root, undoing them all if one fails. StoreError says what
// each failure leaves behind. Text and typed observers are independently optional.
[[nodiscard]] storage_ports::StoreStatus commit_files(const std::filesystem::path& root,
    const std::vector<Replacement>& changes, const FileOperations& operations,
    diagnostic_log::DiagnosticLogger* logger = nullptr, FileIssueSink* issues = nullptr,
    KeyRules rules = KeyRules::PORTABLE);

} // namespace rots::storage_fs::detail

#endif
