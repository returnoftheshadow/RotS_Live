#ifndef ROTS_EQUIPMENT_RATINGS_ARMOR_ABSORB_H
#define ROTS_EQUIPMENT_RATINGS_ARMOR_ABSORB_H

#include <cstdint>
#include <optional>

namespace rots::equipment_ratings {

// Wear bits that spread armour's weight over a larger part of the body.
inline constexpr std::uint32_t WEAR_BODY = 1u << 3;
inline constexpr std::uint32_t WEAR_LEGS = 1u << 5;
inline constexpr std::uint32_t WEAR_ARMS = 1u << 8;

// The numbers that decide how much of a hit a piece of armour absorbs.
struct ArmorStats {
    int kind = 0; // Object value 0; -1 marks armour that absorbs nothing.
    int minimum_absorb = 0; // Object value 1, the smallest amount absorbed; it lowers the rating.
    int encumbrance = 0; // Object value 2.
    int level = 0; // Object level.
    int weight = 0; // Hundredths of a pound.
    std::uint32_t wear = 0; // Every wear bit of the object.
};

// Returns the percentage of a hit the armour absorbs, from 0 to 100, or nothing when the numbers
// are too extreme to work it out.
[[nodiscard]] std::optional<int> armor_absorb_percent(const ArmorStats& armor);

} // namespace rots::equipment_ratings

#endif
