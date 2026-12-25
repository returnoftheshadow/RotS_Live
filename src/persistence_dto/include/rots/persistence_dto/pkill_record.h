#ifndef ROTS_PERSISTENCE_DTO_PKILL_RECORD_H
#define ROTS_PERSISTENCE_DTO_PKILL_RECORD_H

#include "rots/domain_ids/domain_ids.h"
#include <cstdint>
#include <optional>

namespace rots::persistence_dto {

// One player kill in chronological history.
struct PkillRecord {
    std::optional<domain_ids::PersistentId> killer; // Credited character. Absent when an orc follower made the kill.
    domain_ids::PersistentId victim { 0u }; // Defeated character.
    std::int64_t occurred_at = 0; // Unix seconds.

    std::int32_t killer_level = 0; // Killer's effective level at the kill; used for expiration.
    std::int32_t victim_level = 0; // Victim's effective level at the kill; used for expiration.

    std::int32_t killer_points = 0; // Warpoints awarded to the killer.
    std::int32_t victim_points = 0; // Warpoint change for the victim, negative for a loss.
};

} // namespace rots::persistence_dto

#endif
