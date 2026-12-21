#ifndef ROTS_PERSISTENCE_CODEC_LEGACY_MIGRATION_ADAPTER_H
#define ROTS_PERSISTENCE_CODEC_LEGACY_MIGRATION_ADAPTER_H
#include "rots/persistence_codec/player_codec.h"
#include <string_view>

namespace rots::persistence_codec {
// A part of a legacy .obj save, in file order.
enum class InventorySection {
    BOARD_POINTS, // Last read position of each board.
    ALIASES, // Player-defined commands.
    FOLLOWERS // Companions and their gear.
};

// What could be read from a damaged .obj save.
struct RescuedInventory {
    persistence_dto::InventoryBundleRecord record; // Holds nothing from the lost sections.
    InventorySection first_lost = InventorySection::FOLLOWERS; // It and every later one are lost.
};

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
    // Converts a .obj save that inventory() refuses but whose own objects are all present. Drops
    // the first damaged section and everything after it, because a reader that lost its place
    // cannot tell real data from noise. Fails with MALFORMED when the character's own objects are
    // damaged, and with INVALID_RECORD when nothing is.
    [[nodiscard]] static Result<RescuedInventory> rescue_inventory(std::string_view bytes);
    // Converts a file of 80-byte exploit records. A negative victim ID is kept as a historical
    // code. Fails with MALFORMED on a partial record.
    [[nodiscard]] static Result<persistence_dto::ExploitHistory> exploits(std::string_view bytes);
};
} // namespace rots::persistence_codec

#endif
