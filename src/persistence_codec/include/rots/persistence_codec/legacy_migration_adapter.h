#pragma once
#include "rots/persistence_codec/player_codec.h"

namespace rots::persistence_codec {
// Import only. The caller retains original bytes for rollback and audit.
class LegacyMigrationAdapter {
public:
    // Parse one version 1 text save. Authentication stays with the original account.
    [[nodiscard]] static Result<persistence_dto::CharacterRecord> player(std::string_view text);
    // Convert little-endian ILP32 .obj bytes to schema 1 for first-login enchant
    // inference. Accept EOF after the alias sentinel.
    [[nodiscard]] static Result<persistence_dto::InventoryBundleRecord> inventory(std::string_view bytes);
    // Import signed historical references without reconstructing lost high bits.
    [[nodiscard]] static Result<persistence_dto::ExploitHistory> exploits(std::string_view bytes);
};
} // namespace rots::persistence_codec
