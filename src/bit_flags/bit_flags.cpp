#include "rots/bit_flags/bit_flags.h"

namespace rots::bit_flags {
std::string format_bitflags(BitFlags bits, const char* const* names, int mode)
{
    if (!bits) {
        if (mode == 0) {
            return "<NONE>";
        }
        return "has no additional attributes. ";
    }

    std::string result;
    for (; bits; bits >>= 1) {
        if ((bits & 1u) != 0) {
            if (mode == 0) {
                result += " ";
            } else if (mode == 2) {
                result += result.empty() ? " " : " and ";
            } else {
                result += result.empty() ? "has the following attributes:\r\n" : "\r\n";
            }
            result += **names == '\n' ? "UNDEFINE" : *names;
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
