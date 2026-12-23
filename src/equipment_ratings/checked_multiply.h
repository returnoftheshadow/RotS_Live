#ifndef ROTS_EQUIPMENT_RATINGS_CHECKED_MULTIPLY_H
#define ROTS_EQUIPMENT_RATINGS_CHECKED_MULTIPLY_H

#include <cstdint>
#include <limits>

namespace rots::equipment_ratings {

// Sets out_product to left times right and returns true, or returns false when it does not fit.
[[nodiscard]] inline bool checked_multiply(
    std::int64_t left, std::int64_t right, std::int64_t& out_product)
{
    constexpr std::int64_t HIGHEST = std::numeric_limits<std::int64_t>::max();
    constexpr std::int64_t LOWEST = std::numeric_limits<std::int64_t>::min();
    bool fits = true;
    if (left > 0) {
        fits = right >= 0 ? right <= HIGHEST / left : right >= LOWEST / left;
    } else if (left < 0) {
        // LOWEST / -1 would itself overflow.
        fits = right >= 0 ? (left == -1 || right <= LOWEST / left) : right >= HIGHEST / left;
    }

    if (fits) {
        out_product = left * right;
    }
    return fits;
}

} // namespace rots::equipment_ratings

#endif
