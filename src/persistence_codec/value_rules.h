#ifndef ROTS_PERSISTENCE_CODEC_VALUE_RULES_H
#define ROTS_PERSISTENCE_CODEC_VALUE_RULES_H

// Value predicates for the saved player formats: integer widths, text bytes and player
// references. The record validators, the DOM mapping and the direct codec share them.

#include "rots/persistence_dto/player_reference.h"
#include <cstdint>
#include <string_view>
#include <variant>

namespace rots::persistence_codec::detail {

// True when number fits an unsigned 8-bit integer.
[[nodiscard]] inline bool byte_range(std::int32_t number) noexcept
{
    return number >= 0 && number <= UINT8_MAX;
}

// True when number fits a signed 8-bit integer.
[[nodiscard]] inline bool signed_byte(std::int32_t number) noexcept
{
    return number >= INT8_MIN && number <= INT8_MAX;
}

// True when number fits a signed 16-bit integer.
[[nodiscard]] inline bool fits_short(std::int32_t number) noexcept
{
    return number >= INT16_MIN && number <= INT16_MAX;
}

// True when number fits a signed 32-bit integer.
[[nodiscard]] inline bool fits_int32(std::int64_t number) noexcept
{
    return number >= INT32_MIN && number <= INT32_MAX;
}

// True when text contains no NUL byte.
[[nodiscard]] inline bool has_no_null_byte(std::string_view text) noexcept
{
    return text.find('\0') == std::string_view::npos;
}

// True when reference is a persistent player ID or a negative historical code. A historical code
// may be any negative 64-bit value.
[[nodiscard]] inline bool valid_player_reference(
    const persistence_dto::PlayerReference& reference) noexcept
{
    const auto* historical = std::get_if<std::int64_t>(&reference);
    return historical == nullptr || *historical < 0;
}

} // namespace rots::persistence_codec::detail

#endif
