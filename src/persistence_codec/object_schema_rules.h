#ifndef ROTS_PERSISTENCE_CODEC_OBJECT_SCHEMA_RULES_H
#define ROTS_PERSISTENCE_CODEC_OBJECT_SCHEMA_RULES_H

#include "document.h"
#include "rots/bit_flags/bit_flags.h"
#include "rots/persistence_dto/inventory_bundle_record.h"
#include "rots/persistence_dto/object_record.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace rots::persistence_codec::detail {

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
// Total rent spare fields stored in an inventory bundle.
inline constexpr std::size_t SPARE_TOTAL_COUNT = 8;
// Maximum bytes allowed in a saved alias keyword.
inline constexpr std::size_t MAX_ALIAS_KEYWORD_LENGTH = 19;
// Maximum object affect location code (unsigned byte).
inline constexpr std::int32_t MAX_OBJECT_AFFECT_LOCATION = 255;
// Supported enchantment type code ("ob").
inline constexpr std::int32_t ENCHANT_TYPE_OB = 1;
// Serialized names indexed by ObjectRecord::Enchantment::alignment.
inline constexpr std::string_view ENCHANT_ALIGNMENTS[] = { "neutral", "good", "evil" };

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

// True when item satisfies value invariants common to inventory and bank vault objects.
[[nodiscard]] inline bool validate_object_common(
    const persistence_dto::ObjectRecord& item) noexcept
{
    if (item.affects.size() != OBJECT_AFFECT_COUNT || item.enchants.size() > MAX_ENCHANTMENTS) {
        return false;
    }

    if (const auto* historical = std::get_if<std::int64_t>(&item.loaded_by)) {
        if (*historical >= 0 || !fits_int32(*historical)) {
            return false;
        }
    }

    for (const auto& affect : item.affects) {
        if (affect.location < 0 || affect.location > MAX_OBJECT_AFFECT_LOCATION) {
            return false;
        }
    }

    for (const auto& enchantment : item.enchants) {
        if (!fits_short(enchantment.amount) || enchantment.type != ENCHANT_TYPE_OB
            || enchantment.alignment < 0
            || static_cast<std::size_t>(enchantment.alignment) >= std::size(ENCHANT_ALIGNMENTS)) {
            return false;
        }
    }

    return true;
}

// True when item satisfies both common object rules and carried/follower inventory limits.
[[nodiscard]] inline bool validate_inventory_object(
    const persistence_dto::ObjectRecord& item) noexcept
{
    if (!validate_object_common(item) || item.prototype.value() == END_RECORD
        || !fits_short(item.wear_position)) {
        return false;
    }

    return std::all_of(item.values.begin(), item.values.end(), fits_short);
}

// True when record satisfies every value invariant representable in the saved inventory format.
// Shared single source of truth for schema(), direct_encode(), and try_direct_decode().
[[nodiscard]] inline bool validate_inventory(
    const persistence_dto::InventoryBundleRecord& record) noexcept
{
    if ((record.schema_version != 1 && record.schema_version != 2)
        || record.board_points.size() != BOARD_POINT_COUNT || !fits_int32(record.saved_at)) {
        return false;
    }

    for (std::int32_t board_point : record.board_points) {
        if (!fits_short(board_point)) {
            return false;
        }
    }

    for (std::size_t index = 0; index < SPARE_SHORT_COUNT; ++index) {
        if (!fits_short(record.spare[index])) {
            return false;
        }
    }

    for (const auto& item : record.objects) {
        if (!validate_inventory_object(item)) {
            return false;
        }
    }

    for (const auto& alias : record.aliases) {
        if (alias.keyword.empty() || alias.keyword.size() > MAX_ALIAS_KEYWORD_LENGTH
            || alias.command.empty() || alias.command.size() >= static_cast<std::size_t>(INT32_MAX)
            || !has_no_null_byte(alias.keyword) || !has_no_null_byte(alias.command)) {
            return false;
        }
    }

    for (const auto& follower : record.followers) {
        if (follower.prototype.value() == END_RECORD) {
            return false;
        }

        for (const auto& item : follower.objects) {
            if (!validate_inventory_object(item)) {
                return false;
            }
        }
    }

    return true;
}

} // namespace rots::persistence_codec::detail

#endif
