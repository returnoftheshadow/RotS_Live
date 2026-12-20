#ifndef ROTS_PERSISTENCE_CODEC_OBJECT_SCHEMA_RULES_H
#define ROTS_PERSISTENCE_CODEC_OBJECT_SCHEMA_RULES_H

// Limits and validators for the saved inventory and bank vault object records. schema() and the
// direct inventory codec run these after mapping a record and before writing one.

#include "rots/bit_flags/bit_flags.h"
#include "rots/persistence_dto/inventory_bundle_record.h"
#include "rots/persistence_dto/object_record.h"
#include "value_rules.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string_view>

namespace rots::persistence_codec::detail {

// First inventory revision.
inline constexpr std::uint32_t FIRST_INVENTORY_SCHEMA_VERSION = 1;
// Inventory revision that saves explicit enchantments.
inline constexpr std::uint32_t ENCHANTED_INVENTORY_SCHEMA_VERSION = 2;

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

    if (!valid_player_reference(item.loaded_by)) {
        return false;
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
[[nodiscard]] bool validate_inventory(
    const persistence_dto::InventoryBundleRecord& record) noexcept;

} // namespace rots::persistence_codec::detail

#endif
