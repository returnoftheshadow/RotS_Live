#include "rots/storage_fs/game_player_paths.h"
#include <array>
#include <cstddef>

namespace rots::storage_fs {

std::string game_bucket(std::string_view normalized_name)
{
    if (normalized_name.empty() || normalized_name.front() < 'a' || normalized_name.front() > 'z') {
        return "ZZZ";
    }

    // Five letters to a folder; the last one also takes z.
    constexpr std::array<std::string_view, 6> FOLDERS {
        "A-E", "F-J", "K-O", "P-T", "U-Z", "U-Z"
    };
    const auto letter = static_cast<std::size_t>(normalized_name.front() - 'a');
    return std::string(FOLDERS[letter / 5]);
}

std::string game_account_folder(std::string_view normalized_email)
{
    return "accounts/" + game_bucket(normalized_email) + "/" + std::string(normalized_email) + "/";
}

std::string unclaimed_file(std::string_view normalized_name, std::string_view extension)
{
    std::string path = "unclaimed/" + game_bucket(normalized_name) + "/";
    path += normalized_name;
    path += extension;
    return path;
}

} // namespace rots::storage_fs
