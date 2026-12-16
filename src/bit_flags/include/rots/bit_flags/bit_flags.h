#ifndef ROTS_BIT_FLAGS_BIT_FLAGS_H
#define ROTS_BIT_FLAGS_BIT_FLAGS_H

#include <cstdint>
#include <string>

namespace rots::bit_flags {

// The low 32 bits represented by legacy flag fields.
using BitFlags = std::uint32_t;

// Names the set bits of bits, lowest first. names holds one entry per bit and ends with an entry
// starting with '\n'; a set bit at or past that entry is named "UNDEFINE".
// Mode 0 lists the names separated by spaces, 1 puts one name a line under a heading and 2 joins
// wear locations with "and". With no bits set, mode 0 gives "<NONE>" and the others a sentence.
[[nodiscard]] std::string format_bitflags(BitFlags bits, const char* const* names, int mode);

} // namespace rots::bit_flags

#endif
