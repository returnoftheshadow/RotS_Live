#ifndef ROTS_WORLD_CATALOG_PROTOTYPE_CATALOG_H
#define ROTS_WORLD_CATALOG_PROTOTYPE_CATALOG_H

#include "rots/persistence_dto/world_document.h"

namespace rots::world_catalog {

// Read-only lookup interface for compiled object, mobile, and room prototypes. Returned pointers
// borrow the catalog.
class PrototypeCatalog {
public:
    virtual ~PrototypeCatalog() = default;
    // Returns the compiled object prototype with skins applied, or nullptr when unknown.
    [[nodiscard]] virtual const persistence_dto::WorldObjDef* find_object(
        domain_ids::ObjVnum number) const = 0;
    // Returns the compiled mobile prototype with bound program and options, or nullptr when
    // unknown.
    [[nodiscard]] virtual const persistence_dto::WorldMobDef* find_mobile(
        domain_ids::MobVnum number) const = 0;
    // Returns the room index for number, or -1 when unknown. The extension head resolves to one
    // past the last stored room, which must not be dereferenced.
    [[nodiscard]] virtual domain_ids::RoomRnum resolve_load_room(
        domain_ids::RoomVnum number) const = 0;
};

} // namespace rots::world_catalog

#endif
