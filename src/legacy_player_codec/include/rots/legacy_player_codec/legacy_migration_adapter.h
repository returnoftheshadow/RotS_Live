#ifndef ROTS_LEGACY_PLAYER_CODEC_LEGACY_MIGRATION_ADAPTER_H
#define ROTS_LEGACY_PLAYER_CODEC_LEGACY_MIGRATION_ADAPTER_H

#include "rots/persistence_dto/character_record.h"
#include "rots/persistence_dto/codec_result.h"
#include "rots/persistence_dto/exploit_history.h"
#include "rots/persistence_dto/inventory_bundle_record.h"
#include <string_view>

namespace rots::legacy_player_codec {

using persistence_dto::CodecError;
using persistence_dto::Result;

// A part of a legacy .obj save, in file order.
enum class InventorySection {
    BOARD_POINTS, // Last read position of each board.
    ALIASES, // Player-defined commands.
    FOLLOWERS // Companions and their gear.
};

// What could be read from a damaged .obj save.
struct RescuedInventory {
    persistence_dto::InventoryBundleRecord record; // Holds only sections before first_lost.
    InventorySection first_lost = InventorySection::FOLLOWERS; // First lost section; it and every later one are omitted.
};

// Converts the server's legacy player, object and exploit saves to portable records.
class LegacyMigrationAdapter {
public:
    // Parses a version 1 text save, skipping host and password lines. Fails with MALFORMED on bad
    // framing or a bad description, and with INVALID_RECORD on any other unsupported, repeated, or
    // out-of-range field.
    [[nodiscard]] static Result<persistence_dto::CharacterRecord> player(std::string_view text);

    // Converts a little-endian ILP32 .obj save to a schema 1 record; the follower section may be
    // absent. Fails with MALFORMED on truncated or inconsistent data.
    [[nodiscard]] static Result<persistence_dto::InventoryBundleRecord> inventory(
        std::string_view bytes);

    // Converts a damaged .obj save whose own objects are intact, reporting the first lost section
    // in RescuedInventory. Fails with MALFORMED when own objects are damaged and INVALID_RECORD
    // when the save is intact.
    [[nodiscard]] static Result<RescuedInventory> rescue_inventory(std::string_view bytes);

    // Converts a file of 80-byte exploit records, keeping negative victim IDs as historical codes.
    // Fails with MALFORMED on a partial record.
    [[nodiscard]] static Result<persistence_dto::ExploitHistory> exploits(std::string_view bytes);
};

} // namespace rots::legacy_player_codec

#endif
