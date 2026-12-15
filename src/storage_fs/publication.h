#pragma once

#include "rots/storage_ports/store_result.h"
#include <filesystem>
#include <string>
#include <vector>

namespace rots::storage_fs::detail {

// Owned until the batch is committed or discarded.
struct Replacement {
    std::filesystem::path key; // Relative destination.
    std::string bytes; // Complete replacement payload.
};

// Mutations of directory entries during publication, compensation and cleanup.
class FileOperations {
public:
    virtual ~FileOperations() = default;
    // Atomically publish a prepared file or restore a previous copy.
    [[nodiscard]] virtual std::error_code rename(const std::filesystem::path& from, const std::filesystem::path& destination) const noexcept;
    // Remove a single file or empty directory.
    [[nodiscard]] virtual std::error_code remove(const std::filesystem::path& file) const noexcept;
};

// Prepare the entire batch before changing the first destination.
[[nodiscard]] storage_ports::StoreStatus commit_files(const std::filesystem::path& root,
    const std::vector<Replacement>& changes, const FileOperations& operations);

} // namespace rots::storage_fs::detail
