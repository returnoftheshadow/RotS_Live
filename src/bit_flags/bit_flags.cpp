#include "rots/bit_flags/bit_flags.h"

namespace rots::bit_flags {
std::string format_bitflags(BitFlags bits, const char* const* names, FormatMode mode)
{
    if (bits == 0u) {
        if (mode == FormatMode::INLINE) {
            return "<NONE>";
        }
        return "has no additional attributes. ";
    }

    std::string result;
    for (; bits != 0u; bits >>= 1) {
        if ((bits & 1u) != 0) {
            if (mode == FormatMode::INLINE) {
                result += " ";
            } else if (result.empty()) {
                if (mode == FormatMode::WEAR_LIST) {
                    result += " ";
                } else {
                    result += "has the following attributes:\r\n";
                }
            } else if (mode == FormatMode::WEAR_LIST) {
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

    if (mode != FormatMode::HEADING_LIST) {
        result += ".";
    }
    return result;
}
} // namespace rots::bit_flags
