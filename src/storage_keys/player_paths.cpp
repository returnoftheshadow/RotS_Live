#include "rots/storage_keys/player_paths.h"

#include "rots/text_formatting/ascii.h"

#include <algorithm>
#include <cstddef>

namespace rots::storage_keys {

std::string_view player_folder(std::string_view name)
{
    if (name.empty() || !ascii::is_alpha(name.front())) {
        return OTHER_FOLDER;
    }

    // Five letters to a folder; the last lettered one also takes z.
    constexpr std::size_t LETTERS_PER_FOLDER = 5;
    constexpr std::size_t LAST_LETTERED_FOLDER = 4;
    const char initial = ascii::to_lower(name.front());
    const auto letter = static_cast<std::size_t>(initial - 'a');
    const std::size_t folder = std::min(letter / LETTERS_PER_FOLDER, LAST_LETTERED_FOLDER);
    return PLAYER_FOLDERS[folder];
}

} // namespace rots::storage_keys
