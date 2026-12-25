#ifndef ROTS_PERSISTENCE_DTO_PKILL_RECORD_H
#define ROTS_PERSISTENCE_DTO_PKILL_RECORD_H

#include "rots/domain_ids/domain_ids.h"
#include <cstdint>
#include <optional>

namespace rots::persistence_dto {

// One player kill in chronological history. An absent killer is an orc follower, or a player whose
// ID an older server lost; the saved history does not say which. An absent victim is always a player
// whose ID was lost. Both point changes count either way.
struct PkillRecord {
    std::optional<domain_ids::PersistentId> killer; // Credited character, when known.
    std::optional<domain_ids::PersistentId> victim; // Defeated character, when known.
    std::int64_t occurred_at = 0; // Unix seconds.

    std::int32_t killer_level = 0; // Killer's effective level at the kill; used for expiration.
    std::int32_t victim_level = 0; // Victim's effective level at the kill; used for expiration.

    std::int32_t killer_points = 0; // Warpoints awarded to the killer.
    std::int32_t victim_points = 0; // Warpoint change for the victim, negative for a loss.
};

} // namespace rots::persistence_dto

#endif
