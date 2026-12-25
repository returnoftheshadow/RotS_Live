#include "rots/storage_fs/game_player_paths.h"
#include "rots/storage_keys/player_paths.h"
#include <cstddef>

namespace rots::storage_fs {

std::string filed_path(std::string_view root, std::string_view name, std::string_view extension)
{
    std::string path(root);
    path += '/';
    path += storage_keys::player_folder(name);
    path += '/';
    path += name;
    path += extension;
    return path;
}

std::string game_account_folder(std::string_view normalized_email)
{
    return filed_path("accounts", normalized_email, "/");
}

std::string unclaimed_file(std::string_view normalized_name, std::string_view extension)
{
    return filed_path("unclaimed", normalized_name, extension);
}

bool owned_asset_path(std::string_view path, std::string_view file)
{
    std::size_t slash = path.find('/');
    while (slash != path.npos) {
        const std::string_view folder = path.substr(0, slash);
        if (folder.empty() || folder == "." || folder == ".."
            || folder.find_first_of("\\:") != folder.npos) {
            return false;
        }
        path.remove_prefix(slash + 1);
        slash = path.find('/');
    }
    return path == file;
}

} // namespace rots::storage_fs
