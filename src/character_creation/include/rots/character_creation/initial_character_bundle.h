#ifndef ROTS_CHARACTER_CREATION_INITIAL_CHARACTER_BUNDLE_H
#define ROTS_CHARACTER_CREATION_INITIAL_CHARACTER_BUNDLE_H

#include "rots/persistence_dto/character_record.h"
#include "rots/persistence_dto/exploit_history.h"
#include "rots/persistence_dto/inventory_bundle_record.h"

namespace rots::character_creation {

// The records saved together when a character is created.
struct InitialCharacterBundle {
    persistence_dto::CharacterRecord character; // The level 1 character.
    persistence_dto::InventoryBundleRecord inventory; // An empty inventory.
    persistence_dto::ExploitHistory exploits; // One entry, the character's birth.
};

} // namespace rots::character_creation

#endif
