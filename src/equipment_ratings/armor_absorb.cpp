#include "rots/equipment_ratings/armor_absorb.h"

#include "checked_multiply.h"

namespace rots::equipment_ratings {

namespace {

    // Returns how many parts armour with these wear bits spreads its weight over.
    int weight_divisor(std::uint32_t wear)
    {
        if ((wear & WEAR_BODY) != 0) {
            return 3;
        }

        if ((wear & (WEAR_ARMS | WEAR_LEGS)) != 0) {
            return 2;
        }
        return 1;
    }

} // namespace

std::optional<int> armor_absorb_percent(const ArmorStats& armor)
{
    if (armor.kind == -1) {
        return 0;
    }

    const int divisor = weight_divisor(armor.wear);
    const std::int64_t burden
        = static_cast<std::int64_t>(armor.encumbrance) * 6 + armor.weight / divisor / 20;
    std::int64_t points = armor.level + burden;
    // Light armour gains up to double, falling to nothing extra as its burden grows.
    if (burden < 30) {
        std::int64_t bonus = 0;
        if (!checked_multiply(burden, 60 - burden, bonus)) {
            return std::nullopt;
        }
        points += bonus / 90;
    }

    if (armor.encumbrance != 0) {
        points += 3;
    }

    const std::int64_t absorb = points - static_cast<std::int64_t>(armor.minimum_absorb) * 9;
    if (absorb <= 0) {
        return 0;
    }

    if (absorb > 50) {
        return static_cast<int>(100 - 2500 / absorb);
    }
    return static_cast<int>(absorb);
}

} // namespace rots::equipment_ratings
