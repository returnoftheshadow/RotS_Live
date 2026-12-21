#ifndef ROTS_ROTSTOOL_IMPORT_ROOTS_H
#define ROTS_ROTSTOOL_IMPORT_ROOTS_H

#include <filesystem>

namespace rotstool {

// True when neither existing directory is the other or lies inside it. False when that cannot
// be established.
[[nodiscard]] bool are_separate_trees(
    const std::filesystem::path& first, const std::filesystem::path& second);

// True when only the owner can use the directory. Always false on Windows, whose access lists
// std::filesystem cannot read.
[[nodiscard]] bool is_private_directory(const std::filesystem::path& directory);

} // namespace rotstool

#endif
