#pragma once

#include <cstdint>
#include <string>

namespace rots::bit_flags {

// The low 32 bits represented by legacy flag fields.
using BitFlags = std::uint32_t;

// Format set bits using a newline-sentinel name table. Mode 0 is a compact list,
// 1 is a multiline description and 2 joins wear locations with "and".
[[nodiscard]] std::string format_bitflags(BitFlags bits, const char* const* names, int mode);

} // namespace rots::bit_flags
