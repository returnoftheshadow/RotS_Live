#ifndef ROTS_PERSISTENCE_DTO_PLAYER_REFERENCE_H
#define ROTS_PERSISTENCE_DTO_PLAYER_REFERENCE_H

#include "rots/domain_ids/domain_ids.h"
#include <cstdint>
#include <variant>

namespace rots::persistence_dto {

// A saved player number: a persistent ID, or the negative code an old file held in its place.
using PlayerReference = std::variant<domain_ids::PersistentId, std::int64_t>;

// Converts a 32-bit player field: negative values stay codes, all others become persistent IDs.
[[nodiscard]] inline PlayerReference legacy_reference(std::int32_t value)
{
    if (value < 0) {
        return static_cast<std::int64_t>(value);
    }

    return domain_ids::PersistentId { static_cast<std::uint32_t>(value) };
}

// Returns the persistent ID in reference, or 0 when it holds a negative code.
[[nodiscard]] inline std::uint64_t referenced_id(const PlayerReference& reference)
{
    const auto* identity = std::get_if<domain_ids::PersistentId>(&reference);
    if (identity == nullptr) {
        return 0;
    }

    return identity->value();
}

} // namespace rots::persistence_dto

#endif
