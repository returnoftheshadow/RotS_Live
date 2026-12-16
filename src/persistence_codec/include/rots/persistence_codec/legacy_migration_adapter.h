#ifndef ROTS_PERSISTENCE_CODEC_LEGACY_MIGRATION_ADAPTER_H
#define ROTS_PERSISTENCE_CODEC_LEGACY_MIGRATION_ADAPTER_H
#include "rots/persistence_codec/player_codec.h"
#include <string_view>

namespace rots::persistence_codec {
// Converts the server's legacy player, object and exploit saves to portable records.
class LegacyMigrationAdapter {
public:
    // Parses a version 1 text save. Host and password lines are skipped. Fails with MALFORMED on
    // bad framing or a bad description, and with INVALID_RECORD on any other unsupported, repeated
    // or out-of-range field.
    [[nodiscard]] static Result<persistence_dto::CharacterRecord> player(std::string_view text);
    // Converts a little-endian ILP32 .obj save to a schema 1 record. The follower section may be
    // absent. Fails with MALFORMED on truncated or inconsistent data.
    [[nodiscard]] static Result<persistence_dto::InventoryBundleRecord> inventory(
        std::string_view bytes);
    // Converts a file of 80-byte exploit records. A negative victim ID is kept as a historical
    // code. Fails with MALFORMED on a partial record.
    [[nodiscard]] static Result<persistence_dto::ExploitHistory> exploits(std::string_view bytes);
};
} // namespace rots::persistence_codec

#endif
