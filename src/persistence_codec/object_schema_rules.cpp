#include "object_schema_rules.h"
#include <cstddef>
#include <cstdint>

namespace rots::persistence_codec::detail {

bool validate_inventory(const persistence_dto::InventoryBundleRecord& record) noexcept
{
    if ((record.schema_version != FIRST_INVENTORY_SCHEMA_VERSION
            && record.schema_version != ENCHANTED_INVENTORY_SCHEMA_VERSION)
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
