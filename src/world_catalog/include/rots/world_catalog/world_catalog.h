#pragma once

#include "rots/world_catalog/prototype_catalog.h"

namespace rots::world_catalog {

// Own compiled definitions in boot order. All views borrow this snapshot.
class WorldCatalog final : public PrototypeCatalog {
public:
    // One room with normalized effects and resolved exits in definition order.
    struct Room {
        persistence_dto::WorldRoomDef definition; // Zone is the table position.
        std::vector<domain_ids::RoomRnum> destinations; // Aligned with definition.exits.
    };
    // Reset rows after substitution of real indices.
    struct Zone {
        persistence_dto::WorldZoneDef definition; // Includes disabled commands.
        std::vector<int> bad_arguments; // Per row, zero or the first failed reference kind.
        int disabled = 0; // Count disabled by failed required references.
    };
    // Stable shop bindings before any live stock is created.
    struct Shop {
        persistence_dto::WorldShopDef definition; // Product slots contain real indices.
        int keeper = -1; // Mobile index.
        domain_ids::RoomRnum stock { -1 }; // Resolved storage room.
    };
    // Indexed tables, excluding the dummy extension room and null program.
    struct Tables {
        std::vector<Room> rooms; // Zero-based room order.
        std::vector<Zone> zones; // Reset order.
        std::vector<persistence_dto::WorldMobDef> mobiles; // Bound programs and normalized attributes.
        std::vector<persistence_dto::WorldObjDef> objects; // Merged skins.
        std::vector<persistence_dto::WorldScriptDef> scripts; // Validated instruction lists.
        std::vector<persistence_dto::WorldMudlleDef> programs; // Compiled code, program one first.
        std::vector<Shop> shops; // Ordered keeper bindings.
    };

    // Inspect all definitions, including duplicates hidden by a number lookup.
    [[nodiscard]] const Tables& tables() const& { return data; }
    const Tables& tables() const&& = delete;
    // Resolve an object to its table slot or -1.
    [[nodiscard]] int object_index(domain_ids::ObjVnum number) const;
    // Resolve a mobile to its table slot or -1.
    [[nodiscard]] int mobile_index(domain_ids::MobVnum number) const;
    // Borrow a resolved item, or null for an unknown number.
    [[nodiscard]] const persistence_dto::WorldObjDef* find_object(domain_ids::ObjVnum number) const override;
    // Borrow a resolved mobile, or null for an unknown number.
    [[nodiscard]] const persistence_dto::WorldMobDef* find_mobile(domain_ids::MobVnum number) const override;
    // Return the legacy room index including the extension sentinel or -1.
    [[nodiscard]] domain_ids::RoomRnum resolve_load_room(domain_ids::RoomVnum number) const override;

private:
    friend class WorldCompiler;
    WorldCatalog() = default;
    Tables data; // Published only after all mandatory passes succeed.
};

} // namespace rots::world_catalog
