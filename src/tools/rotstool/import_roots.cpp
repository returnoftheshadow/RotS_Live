#include "import_roots.h"
#include <system_error>

namespace rotstool {
namespace disk = std::filesystem;

bool is_outside(const disk::path& child, const disk::path& ancestor)
{
    disk::path current = child;
    for (;;) {
        std::error_code error;
        if (disk::equivalent(current, ancestor, error) || error) {
            return false;
        }
        const disk::path parent = current.parent_path();
        if (current == parent) {
            return true;
        }
        current = parent;
    }
}

bool are_separate_trees(const disk::path& first, const disk::path& second)
{
    return is_outside(first, second) && is_outside(second, first);
}

bool is_private_directory(const disk::path& directory)
{
#ifndef _WIN32
    std::error_code error;
    const disk::file_status status = disk::symlink_status(directory, error);
    if (error || !disk::is_directory(status)) {
        return false;
    }
    constexpr disk::perms exposed = disk::perms::group_all | disk::perms::others_all;
    return (status.permissions() & exposed) == disk::perms::none;
#else
    // std::filesystem permissions do not establish Windows ACL privacy.
    static_cast<void>(directory);
    return false;
#endif
}

} // namespace rotstool
