#pragma once

#include "rots/persistence_dto/world_document.h"

namespace rots::world_catalog {

// Read-only lookups for saved gear, followers and room references. Results
// borrow the catalog and missing entries return null or a room index of -1.
class PrototypeCatalog {
public:
    virtual ~PrototypeCatalog() = default;
    // Return the final post-skin prototype.
    [[nodiscard]] virtual const persistence_dto::WorldObjDef* find_object(domain_ids::ObjVnum number) const = 0;
    // Return the mobile with bound program and options.
    [[nodiscard]] virtual const persistence_dto::WorldMobDef* find_mobile(domain_ids::MobVnum number) const = 0;
    // Resolve the saved number without applying game-specific start-room policy.
    // The extension head resolves one past the last stored room. It is not dereferenceable.
    [[nodiscard]] virtual domain_ids::RoomRnum resolve_load_room(domain_ids::RoomVnum number) const = 0;
};

} // namespace rots::world_catalog
