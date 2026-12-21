#include "import_roots.h"
#include <system_error>

namespace rotstool {
namespace disk = std::filesystem;
namespace {
    // Compare physical identities to catch aliases even on case-insensitive filesystems.
    bool excludes_ancestor(disk::path child, const disk::path& ancestor)
    {
        for (;;) {
            std::error_code error;
            if (disk::equivalent(child, ancestor, error) || error) {
                return false;
            }
            const auto parent = child.parent_path();
            if (child == parent) {
                return true;
            }
            child = parent;
        }
    }
} // namespace

bool are_separate_trees(const disk::path& first, const disk::path& second)
{
    return excludes_ancestor(first, second) && excludes_ancestor(second, first);
}

bool is_private_directory(const disk::path& directory)
{
#ifndef _WIN32
    std::error_code error;
    const auto status = disk::status(directory, error);
    constexpr auto exposed = disk::perms::group_all | disk::perms::others_all;
    return !error && (status.permissions() & exposed) == disk::perms::none;
#else
    // std::filesystem permissions do not establish Windows ACL privacy.
    static_cast<void>(directory);
    return false;
#endif
}

} // namespace rotstool
