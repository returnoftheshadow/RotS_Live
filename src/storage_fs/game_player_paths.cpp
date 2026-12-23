#include "rots/storage_fs/game_player_paths.h"
#include "rots/storage_keys/player_paths.h"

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

} // namespace rots::storage_fs
