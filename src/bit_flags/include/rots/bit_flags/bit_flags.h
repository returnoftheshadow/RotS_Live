#ifndef ROTS_BIT_FLAGS_BIT_FLAGS_H
#define ROTS_BIT_FLAGS_BIT_FLAGS_H

#include <cstdint>
#include <string>

namespace rots::bit_flags {

// The low 32 bits represented by legacy flag fields.
using BitFlags = std::uint32_t;

// Layout used by format_bitflags() to format set flag names.
enum class FormatMode : unsigned char {
    INLINE, // Space-separated names ending with a period, or "<NONE>" when no bits are set.
    HEADING_LIST, // One name per line under a heading, or an empty-attributes sentence.
    WEAR_LIST // Names joined with "and" ending with a period, or an empty-attributes sentence.
};

// Names the set bits of bits, lowest first. names holds one entry per bit and ends with an entry
// starting with '\n'; a set bit at or past that entry is named "UNDEFINE".
// Formats the output according to mode (see FormatMode).
[[nodiscard]] std::string format_bitflags(BitFlags bits, const char* const* names, FormatMode mode);

} // namespace rots::bit_flags

#endif
