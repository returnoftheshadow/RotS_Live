#include "rots/bit_flags/bit_flags.h"

namespace rots::bit_flags {
std::string format_bitflags(BitFlags bits, const char* const* names, int mode)
{
    if (bits == 0u) {
        if (mode == 0) {
            return "<NONE>";
        }
        return "has no additional attributes. ";
    }

    std::string result;
    for (; bits != 0u; bits >>= 1) {
        if ((bits & 1u) != 0) {
            if (mode == 0) {
                result += " ";
            } else if (result.empty()) {
                if (mode == 2) {
                    result += " ";
                } else {
                    result += "has the following attributes:\r\n";
                }
            } else if (mode == 2) {
                result += " and ";
            } else {
                result += "\r\n";
            }

            if (**names == '\n') {
                result += "UNDEFINE";
            } else {
                result += *names;
            }
        }

        if (**names != '\n') {
            ++names;
        }
    }

    if (mode != 1) {
        result += ".";
    }
    return result;
}
} // namespace rots::bit_flags
