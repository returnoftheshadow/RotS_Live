#ifndef ROTS_ROTSTOOL_IMPORT_ROOTS_H
#define ROTS_ROTSTOOL_IMPORT_ROOTS_H

#include <filesystem>

namespace rotstool {

// True when neither existing directory is the other or lies inside it. False when that cannot
// be established.
[[nodiscard]] bool are_separate_trees(
    const std::filesystem::path& first, const std::filesystem::path& second);

// True when existing directory child is neither ancestor nor inside it. False when that cannot be
// established. Compares physical identities, so an alias or a different letter case is caught.
[[nodiscard]] bool is_outside(
    const std::filesystem::path& child, const std::filesystem::path& ancestor);

// True when the path is itself a directory, not a symlink to one, that only the owner can use.
// Always false on Windows, whose access lists std::filesystem cannot read.
[[nodiscard]] bool is_private_directory(const std::filesystem::path& directory);

} // namespace rotstool

#endif
