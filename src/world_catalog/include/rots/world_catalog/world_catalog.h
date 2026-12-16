#ifndef ROTS_WORLD_CATALOG_WORLD_CATALOG_H
#define ROTS_WORLD_CATALOG_WORLD_CATALOG_H

#include "rots/world_catalog/prototype_catalog.h"

namespace rots::world_catalog {

// The compiled world: every definition in boot order. Returned pointers last as long as the
// catalog.
class WorldCatalog final : public PrototypeCatalog {
public:
    // One room with normalized effects and resolved exits in definition order.
    struct Room {
        persistence_dto::WorldRoomDef definition; // The room in its boot-time form.
        std::vector<domain_ids::RoomRnum> destinations; // Aligned with definition.exits.
    };

    // One zone with its reset rows resolved to table indices.
    struct Zone {
        persistence_dto::WorldZoneDef definition; // Resolved rows; disabled ones have opcode '*'.
        // One per reset row: the kind of the first vnum logged as not found (1 mobile, 2 object,
        // 3 room), or 0. A logged 0 or -1 names nothing and does not count.
        std::vector<int> bad_arguments;
        int disabled = 0; // Reset rows disabled because a required vnum did not resolve.
    };

    // One shop with its keeper, products and stock room resolved to table indices.
    struct Shop {
        persistence_dto::WorldShopDef definition; // Product slots contain real indices.
        int keeper = -1; // Position in Tables::mobiles, or -1 when unknown.
        domain_ids::RoomRnum stock { -1 }; // Stock room index, or -1 when unknown.
    };

    // Indexed tables, excluding the dummy extension room and null program.
    struct Tables {
        std::vector<Room> rooms; // A position is the room's index.
        std::vector<Zone> zones; // File order; Room::definition.zone indexes this table.
        std::vector<persistence_dto::WorldMobDef> mobiles; // Bound programs, normalized attributes.
        std::vector<persistence_dto::WorldObjDef> objects; // Skins already hold their base's stats.
        // Scripts exactly as authored, bad references included.
        std::vector<persistence_dto::WorldScriptDef> scripts;
        std::vector<persistence_dto::WorldMudlleDef> programs; // Compiled code, program one first.
        std::vector<Shop> shops; // File order.
    };

    // Returns every definition, including duplicates hidden by a number lookup.
    [[nodiscard]] const Tables& tables() const& { return data; }
    const Tables& tables() const&& = delete;
    // Returns the object's table slot, or -1 for an unknown number.
    [[nodiscard]] int object_index(domain_ids::ObjVnum number) const;
    // Returns the mobile's table slot, or -1 for an unknown number.
    [[nodiscard]] int mobile_index(domain_ids::MobVnum number) const;
    [[nodiscard]] const persistence_dto::WorldObjDef* find_object(
        domain_ids::ObjVnum number) const override;
    [[nodiscard]] const persistence_dto::WorldMobDef* find_mobile(
        domain_ids::MobVnum number) const override;
    [[nodiscard]] domain_ids::RoomRnum resolve_load_room(
        domain_ids::RoomVnum number) const override;

private:
    friend class WorldCompiler;
    WorldCatalog() = default;
    Tables data; // The tables every lookup reads.
};

} // namespace rots::world_catalog

#endif
