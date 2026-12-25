#ifndef ROTS_PERSISTENCE_DTO_CLAIM_RECORD_H
#define ROTS_PERSISTENCE_DTO_CLAIM_RECORD_H

#include "rots/domain_ids/domain_ids.h"
#include <cstdint>
#include <string>

namespace rots::persistence_dto {

// Proof a player must give to claim one saved character that no account owns.
struct ClaimRecord {
    // How the character may be claimed.
    enum class Method {
        LEGACY_PASSWORD, // The player types the character's old password.
        STAFF_ONLY // No usable password was saved, so an immortal must link the character.
    };

    std::uint32_t schema_version = 1; // Claim JSON revision.
    domain_ids::PersistentId persistent_id { 0u }; // Player ID of the character it belongs to.
    Method method = Method::STAFF_ONLY; // Claim workflow for this character; defaults to STAFF_ONLY.
    std::string password_hash; // Salted $6$ verifier; empty exactly when STAFF_ONLY.
    std::string source_json; // The whole document as read; empty for a new record.
};

} // namespace rots::persistence_dto

#endif
