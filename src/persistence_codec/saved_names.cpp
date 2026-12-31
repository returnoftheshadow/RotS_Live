#include "rots/persistence_codec/saved_names.h"
#include "character_names.h"
#include <iterator>

namespace rots::persistence_codec {

std::vector<std::string> player_flag_names(std::uint32_t bits)
{
    return detail::names(bits, detail::PLAYER_FLAGS);
}

std::vector<std::string> preference_flag_names(std::uint32_t bits)
{
    return detail::names(bits, detail::PREFERENCE_FLAGS);
}

std::vector<std::string> affected_flag_names(std::uint32_t bits)
{
    return detail::names(bits, detail::AFFECTED_FLAGS);
}

std::uint32_t supported_affects() noexcept
{
    std::uint32_t mask = 0;
    for (const detail::Flag& entry : detail::AFFECTED_FLAGS) {
        mask |= entry.mask;
    }

    return mask;
}

std::string_view color_slot_name(std::size_t slot) noexcept
{
    if (slot >= std::size(detail::COLOR_KEYS)) {
        return { };
    }

    return detail::COLOR_KEYS[slot];
}

} // namespace rots::persistence_codec
