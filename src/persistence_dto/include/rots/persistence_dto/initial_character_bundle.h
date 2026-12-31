#ifndef ROTS_PERSISTENCE_DTO_INITIAL_CHARACTER_BUNDLE_H
#define ROTS_PERSISTENCE_DTO_INITIAL_CHARACTER_BUNDLE_H

#include "rots/persistence_dto/character_record.h"
#include "rots/persistence_dto/exploit_history.h"
#include "rots/persistence_dto/inventory_bundle_record.h"

namespace rots::persistence_dto {

// The records saved together when a character is created.
struct InitialCharacterBundle {
    CharacterRecord character; // The level 1 character.
    InventoryBundleRecord inventory; // An empty inventory.
    ExploitHistory exploits; // One entry, the character's birth.
};

} // namespace rots::persistence_dto

#endif
