#ifndef ROTS_PERSISTENCE_CODEC_OBJECT_SCHEMA_RULES_H
#define ROTS_PERSISTENCE_CODEC_OBJECT_SCHEMA_RULES_H

#include "rots/bit_flags/bit_flags.h"
#include "rots/persistence_dto/object_record.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace rots::persistence_codec::detail {

// Selects whether binary inventory constraints apply to an object record.
enum class ObjectLimits {
    BANK, // Vaults store full signed 32-bit object values and wear positions.
    INVENTORY // Carried gear and follower gear enforce legacy binary short limits and END_RECORD.
};

// Sentinel prototype ID marking the end of a legacy binary section.
inline constexpr std::int32_t END_RECORD = -17;
// Maximum enchantments allowed on one object record.
inline constexpr std::size_t MAX_ENCHANTMENTS = 4;
// Exact affect slots stored on every object record.
inline constexpr std::size_t OBJECT_AFFECT_COUNT = 2;
// Exact board point slots stored in an inventory bundle.
inline constexpr std::size_t BOARD_POINT_COUNT = 22;
// Leading rent spare fields constrained to signed 16-bit range.
inline constexpr std::size_t SPARE_SHORT_COUNT = 3;
// Maximum bytes allowed in a saved alias keyword.
inline constexpr std::size_t MAX_ALIAS_KEYWORD_LENGTH = 19;
// Serialized names indexed by ObjectRecord::Enchantment::alignment.
inline constexpr std::string_view ENCHANT_ALIGNMENTS[] = { "neutral", "good", "evil" };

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

// Converts unsigned 32-bit flags to the legacy signed 32-bit wire value (bit 31 is negative).
[[nodiscard]] inline std::int64_t to_signed_mask(bit_flags::BitFlags bits) noexcept
{
    std::int64_t signed_value = bits;
    if (signed_value > INT32_MAX) {
        // Subtracting 2^32 (4294967296LL) maps [2^31, 2^32-1] to [-2^31, -1].
        signed_value -= 4294967296LL;
    }

    return signed_value;
}

// True when item satisfies limits specific to carried/follower inventory objects.
[[nodiscard]] inline bool satisfies_object_limits(
    const persistence_dto::ObjectRecord& item, ObjectLimits limits) noexcept
{
    if (limits != ObjectLimits::INVENTORY) {
        return true;
    }

    if (item.prototype.value() == END_RECORD || !fits_short(item.wear_position)) {
        return false;
    }

    return std::all_of(item.values.begin(), item.values.end(), fits_short);
}

} // namespace rots::persistence_codec::detail

#endif
