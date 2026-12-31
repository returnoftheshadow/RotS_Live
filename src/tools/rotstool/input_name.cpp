#include "input_name.h"
#include <cstdint>
#include <ostream>
#include <sstream>
#include <string_view>
#include <type_traits>

namespace rotstool {
using rots::storage_fs::EntryName;
namespace {
    // Writes one code unit as \xHH, or as \uHHHH above 0xFF.
    void write_escape(std::uint32_t code, std::ostream& out)
    {
        constexpr std::string_view DIGITS = "0123456789abcdef";
        int digits = 2;
        char marker = 'x';
        if (code > 0xFF) {
            digits = 4;
            marker = 'u';
        }
        out << '\\' << marker;
        for (int shift = (digits - 1) * 4; shift >= 0; shift -= 4) {
            out << DIGITS[(code >> shift) & 0xF];
        }
    }

    // Writes one code unit, escaping a backslash and anything outside printable ASCII.
    void write_printable(std::uint32_t code, std::ostream& out)
    {
        if (code >= ' ' && code <= '~' && code != '\\') {
            out << static_cast<char>(code);
        } else {
            write_escape(code, out);
        }
    }
} // namespace

void InputName::push(std::filesystem::path::value_type unit) noexcept
{
    if (length == units.size()) {
        truncated = true;
        return;
    }
    units[length++] = unit;
}

void InputName::assign(const std::filesystem::path& relative) noexcept
{
    length = 0;
    truncated = false;
    const EntryName native = relative.native();
    for (const std::filesystem::path::value_type unit : native) {
        if (unit == std::filesystem::path::preferred_separator) {
            push('/');
        } else {
            push(unit);
        }
    }
}

void InputName::assign_key(std::string_view key) noexcept
{
    length = 0;
    truncated = false;
    for (const char character : key) {
        // Through unsigned char, so a byte above 0x7F keeps its value where units are wider.
        const auto octet = static_cast<unsigned char>(character);
        push(static_cast<std::filesystem::path::value_type>(octet));
    }
}

void InputName::append(EntryName child) noexcept
{
    if (!empty()) {
        push('/');
    }

    for (const std::filesystem::path::value_type unit : child) {
        push(unit);
    }
}

void InputName::print(std::ostream& out) const
{
    using Unit = std::make_unsigned_t<std::filesystem::path::value_type>;
    for (std::size_t index = 0; index < length; ++index) {
        const auto code = static_cast<std::uint32_t>(static_cast<Unit>(units[index]));
        if (code == ' ') {
            write_escape(code, out);
        } else {
            write_printable(code, out);
        }
    }

    if (truncated) {
        out << "...";
    }
}

std::string printable(std::string_view text)
{
    std::ostringstream out;
    for (const char character : text) {
        const auto octet = static_cast<unsigned char>(character);
        write_printable(octet, out);
    }
    return out.str();
}

} // namespace rotstool
