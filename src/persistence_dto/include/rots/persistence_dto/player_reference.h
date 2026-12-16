#pragma once
#include "rots/domain_ids/domain_ids.h"
#include <variant>
namespace rots::persistence_dto {
// Negative historical codes cannot be reconstructed as positive persistent identities.
using PlayerReference = std::variant<domain_ids::PersistentId, std::int64_t>;

// Preserve a negative legacy field and widen every nonnegative value without sign extension.
inline PlayerReference legacy_reference(std::int32_t value)
{
    if (value < 0) {
        return static_cast<std::int64_t>(value);
    }
    return domain_ids::PersistentId { static_cast<std::uint32_t>(value) };
}

// Return zero for historical codes that do not participate in allocation.
inline std::uint64_t referenced_id(const PlayerReference& reference)
{
    const auto* identity = std::get_if<domain_ids::PersistentId>(&reference);
    return identity ? identity->value() : 0;
}
} // namespace rots::persistence_dto
