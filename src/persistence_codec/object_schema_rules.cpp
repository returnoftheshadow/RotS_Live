#include "object_schema_rules.h"
#include "value_rules.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>

namespace rots::persistence_codec::detail {

bool validate_object_common(const persistence_dto::ObjectRecord& item) noexcept
{
    if (item.affects.size() != OBJECT_AFFECT_COUNT || item.enchants.size() > MAX_ENCHANTMENTS) {
        return false;
    }

    if (!valid_player_reference(item.loaded_by)) {
        return false;
    }

    for (const persistence_dto::ObjectRecord::Affect& affect : item.affects) {
        if (affect.location < 0 || affect.location > MAX_OBJECT_AFFECT_LOCATION) {
            return false;
        }
    }

    for (const persistence_dto::ObjectRecord::Enchantment& enchantment : item.enchants) {
        if (!fits_short(enchantment.amount) || enchantment.type != ENCHANT_TYPE_OB
            || enchantment.alignment < 0
            || static_cast<std::size_t>(enchantment.alignment) >= std::size(ENCHANT_ALIGNMENTS)) {
            return false;
        }
    }

    return true;
}

bool validate_inventory_object(const persistence_dto::ObjectRecord& item) noexcept
{
    if (!validate_object_common(item)) {
        return false;
    }

    if (item.prototype.value() == END_RECORD) {
        return false;
    }

    if (!fits_short(item.wear_position)) {
        return false;
    }

    return std::all_of(item.values.begin(), item.values.end(), fits_short);
}

bool validate_inventory(const persistence_dto::InventoryBundleRecord& record) noexcept
{
    const bool valid_version = record.schema_version == FIRST_INVENTORY_SCHEMA_VERSION
        || record.schema_version == ENCHANTED_INVENTORY_SCHEMA_VERSION;
    if (!valid_version || record.board_points.size() != BOARD_POINT_COUNT) {
        return false;
    }

    if (!fits_int32(record.saved_at)) {
        return false;
    }

    for (const std::int32_t board_point : record.board_points) {
        if (!fits_short(board_point)) {
            return false;
        }
    }

    for (std::size_t index = 0; index < SPARE_SHORT_COUNT; ++index) {
        if (!fits_short(record.spare[index])) {
            return false;
        }
    }

    for (const persistence_dto::ObjectRecord& item : record.objects) {
        if (!validate_inventory_object(item)) {
            return false;
        }
    }

    for (const persistence_dto::InventoryBundleRecord::Alias& alias : record.aliases) {
        if (alias.keyword.empty() || alias.keyword.size() > MAX_ALIAS_KEYWORD_LENGTH) {
            return false;
        }

        if (alias.command.empty() || alias.command.size() >= static_cast<std::size_t>(INT32_MAX)) {
            return false;
        }

        if (!has_no_null_byte(alias.keyword)) {
            return false;
        }

        if (!has_no_null_byte(alias.command)) {
            return false;
        }
    }

    for (const persistence_dto::InventoryBundleRecord::Follower& follower : record.followers) {
        if (follower.prototype.value() == END_RECORD) {
            return false;
        }

        for (const persistence_dto::ObjectRecord& item : follower.objects) {
            if (!validate_inventory_object(item)) {
                return false;
            }
        }
    }

    return true;
}

} // namespace rots::persistence_codec::detail
