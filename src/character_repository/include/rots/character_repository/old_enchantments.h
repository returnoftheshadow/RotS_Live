#ifndef ROTS_CHARACTER_REPOSITORY_OLD_ENCHANTMENTS_H
#define ROTS_CHARACTER_REPOSITORY_OLD_ENCHANTMENTS_H

#include "rots/bit_flags/bit_flags.h"
#include "rots/persistence_dto/object_record.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>

// Recognizes the enchant weapon spell on objects saved before enchantments were recorded.
namespace rots::character_repository {

// The parts of a saved object the rule looks at.
struct SavedObjectTraits {
    // One attribute slot.
    struct Affect {
        std::int32_t location = 0; // APPLY_* code; 0 for an empty slot.
        std::int32_t modifier = 0; // Amount applied to location.
    };

    std::int32_t item_number = 0; // Prototype the object was made from.
    bit_flags::BitFlags extra_flags = 0; // ITEM_* bits.
    std::array<Affect, 2> affects { }; // Slots in saved order.
    std::size_t recorded_enchantments = 0; // Enchantments the save already names.
};

// The parts of an object's prototype the rule looks at.
struct PrototypeTraits {
    std::int32_t type = 0; // ITEM_* type code.
    bit_flags::BitFlags extra_flags = 0; // ITEM_* bits.
};

// Returns the prototype with that number, or nothing when the world has none.
using PrototypeLookup = std::function<std::optional<PrototypeTraits>(std::int32_t item_number)>;

// Returns the enchantment a weapon carries without a record of it, its caster's alignment read
// from the flags the spell left, or nothing. Asks for the prototype only when the saved object
// looks enchanted.
[[nodiscard]] std::optional<persistence_dto::ObjectRecord::Enchantment> find_old_enchantment(
    const SavedObjectTraits& object, const PrototypeLookup& find_prototype);

} // namespace rots::character_repository

#endif
