#include "rots/storage_keys/portable_name.h"

#include "rots/text_formatting/ascii.h"

#include <algorithm>
#include <array>

namespace rots::storage_keys {
namespace {
    // Names Windows gives to devices in every folder.
    constexpr std::array<std::string_view, 26> DEVICES {
        "con", "prn", "aux", "nul", "conin$", "conout$",
        "com0", "com1", "com2", "com3", "com4", "com5", "com6", "com7", "com8", "com9",
        "lpt0", "lpt1", "lpt2", "lpt3", "lpt4", "lpt5", "lpt6", "lpt7", "lpt8", "lpt9"
    };

    // Printable characters that Windows refuses, or that select a drive, stream or short name.
    constexpr std::string_view REFUSED_CHARACTERS = "<>:\"/\\|?*~";

    // Returns true when character is printable ASCII permitted in portable filenames.
    bool is_portable_character(char character)
    {
        return character >= ' ' && character <= '~'
            && REFUSED_CHARACTERS.find(character) == REFUSED_CHARACTERS.npos;
    }
} // namespace

std::optional<std::string_view> reserved_device_name(std::string_view file_name)
{
    const std::size_t first_dot = file_name.find('.');
    std::string_view stem = file_name.substr(0, first_dot);
    while (!stem.empty() && stem.back() == ' ') {
        stem.remove_suffix(1);
    }

    for (const std::string_view device : DEVICES) {
        if (ascii::equals_ignoring_case(stem, device)) {
            return device;
        }
    }

    return std::nullopt;
}

bool is_portable_name(std::string_view file_name)
{
    if (file_name.empty() || file_name.back() == '.' || file_name.back() == ' ') {
        return false;
    }

    const bool all_portable = std::all_of(file_name.begin(), file_name.end(), is_portable_character);
    if (!all_portable) {
        return false;
    }

    const std::optional<std::string_view> device = reserved_device_name(file_name);
    return !device.has_value();
}

} // namespace rots::storage_keys
