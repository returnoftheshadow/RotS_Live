#ifndef ROTS_DOMAIN_IDS_DOMAIN_IDS_H
#define ROTS_DOMAIN_IDS_DOMAIN_IDS_H

#include <cstdint>
#include <limits>
#include <optional>
#include <type_traits>

namespace rots::domain_ids {

// A record number whose type names the kind of record it identifies, so numbers of different kinds
// cannot be mixed.
template <class Kind, class Representation>
class Id {
public:
    // Wraps number. Compiles only for integer types, bool excluded, whose whole range fits
    // Representation.
    template <class Integer,
        std::enable_if_t<std::is_integral_v<Integer> && !std::is_same_v<Integer, bool>
                && (std::is_signed_v<Representation> || !std::is_signed_v<Integer>)
                && (std::numeric_limits<Integer>::digits
                    <= std::numeric_limits<Representation>::digits),
            int>
        = 0>
    explicit constexpr Id(Integer number)
        : identifier(number)
    {
    }

    // Return the full-width value for serialization or lookup.
    constexpr Representation value() const { return identifier; }

    // Converts this identifier to Integer, or returns std::nullopt if Integer cannot represent it.
    template <class Integer>
    [[nodiscard]] constexpr std::optional<Integer> to() const
    {
        static_assert(std::is_integral_v<Integer>);
        if constexpr (std::is_signed_v<Representation>) {
            if (identifier < 0) {
                if constexpr (std::is_unsigned_v<Integer>) {
                    return std::nullopt;
                } else {
                    if (identifier < std::numeric_limits<Integer>::lowest()) {
                        return std::nullopt;
                    }
                    return static_cast<Integer>(identifier);
                }
            }
        }

        constexpr auto MAXIMUM = static_cast<std::uintmax_t>(std::numeric_limits<Integer>::max());
        if (static_cast<std::uintmax_t>(identifier) > MAXIMUM) {
            return std::nullopt;
        }
        return static_cast<Integer>(identifier);
    }

    // Reports whether two identifiers from the same domain hold the same value.
    friend constexpr bool operator==(Id left, Id right)
    {
        return left.identifier == right.identifier;
    }
    // Reports whether two identifiers from the same domain hold different values.
    friend constexpr bool operator!=(Id left, Id right) { return !(left == right); }

private:
    Representation identifier; // Full-width identity, including legacy negative sentinels.
};

// A connection lifetime. Zero denotes no connection.
using ConnectionId = Id<struct Connection, std::uint64_t>;
// A character's durable ID number, independent of runtime table order.
using PersistentId = Id<struct Persistent, std::uint64_t>;
// Authored room number.
using RoomVnum = Id<struct RoomDefinition, std::int32_t>;
// Runtime room table position.
using RoomRnum = Id<struct RoomIndex, std::int32_t>;
// Authored object number.
using ObjVnum = Id<struct ObjectDefinition, std::int32_t>;
// Authored mobile number.
using MobVnum = Id<struct MobileDefinition, std::int32_t>;
// Authored zone number.
using ZoneVnum = Id<struct ZoneDefinition, std::int32_t>;

} // namespace rots::domain_ids

#endif
