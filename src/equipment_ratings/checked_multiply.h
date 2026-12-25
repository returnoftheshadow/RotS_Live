#ifndef ROTS_EQUIPMENT_RATINGS_CHECKED_MULTIPLY_H
#define ROTS_EQUIPMENT_RATINGS_CHECKED_MULTIPLY_H

#include <cstdint>
#include <limits>

namespace rots::equipment_ratings {

// Sets out_product to left times right and returns true, or returns false if the product overflows.
[[nodiscard]] inline bool checked_multiply(
    std::int64_t left, std::int64_t right, std::int64_t& out_product)
{
    constexpr std::int64_t HIGHEST = std::numeric_limits<std::int64_t>::max();
    constexpr std::int64_t LOWEST = std::numeric_limits<std::int64_t>::min();
    bool fits = true;
    if (left > 0) {
        if (right >= 0) {
            fits = right <= HIGHEST / left;
        } else {
            fits = right >= LOWEST / left;
        }
    } else if (left < 0) {
        if (right >= 0) {
            // LOWEST / -1 would itself overflow.
            fits = left == -1 || right <= LOWEST / left;
        } else {
            fits = right >= HIGHEST / left;
        }
    }

    if (fits) {
        out_product = left * right;
    }
    return fits;
}

} // namespace rots::equipment_ratings

#endif
