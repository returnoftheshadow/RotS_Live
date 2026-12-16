#ifndef ROTS_WORLD_CATALOG_PROTOTYPE_CATALOG_H
#define ROTS_WORLD_CATALOG_PROTOTYPE_CATALOG_H

#include "rots/persistence_dto/world_document.h"

namespace rots::world_catalog {

// Read-only lookups for saved gear, followers and room references. Results
// borrow the catalog and missing entries return null or a room index of -1.
class PrototypeCatalog {
public:
    virtual ~PrototypeCatalog() = default;
    // Returns the final post-skin prototype.
    [[nodiscard]] virtual const persistence_dto::WorldObjDef* find_object(
        domain_ids::ObjVnum number) const = 0;
    // Returns the mobile with bound program and options.
    [[nodiscard]] virtual const persistence_dto::WorldMobDef* find_mobile(
        domain_ids::MobVnum number) const = 0;
    // Returns the index of the room with this vnum. The extension head resolves to one past the
    // last stored room, which must not be dereferenced.
    [[nodiscard]] virtual domain_ids::RoomRnum resolve_load_room(
        domain_ids::RoomVnum number) const = 0;
};

} // namespace rots::world_catalog

#endif
