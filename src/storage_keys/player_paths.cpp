#include "rots/storage_keys/player_paths.h"

#include "rots/text_formatting/ascii.h"

#include <algorithm>
#include <cstddef>

namespace rots::storage_keys {

std::string_view player_folder(std::string_view name)
{
    if (name.empty()) {
        return OTHER_FOLDER;
    }

    const char first = name.front();
    if (!ascii::is_alpha(first)) {
        return OTHER_FOLDER;
    }

    // Five letters per bucket; the last lettered bucket also holds 'z'.
    constexpr std::size_t LETTERS_PER_FOLDER = 5;
    constexpr std::size_t LAST_LETTERED_FOLDER = 4;
    const char initial = ascii::to_lower(first);
    const auto letter = static_cast<std::size_t>(initial - 'a');
    const std::size_t folder = std::min(letter / LETTERS_PER_FOLDER, LAST_LETTERED_FOLDER);
    return PLAYER_FOLDERS[folder];
}

} // namespace rots::storage_keys
