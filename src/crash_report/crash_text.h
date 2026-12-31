#ifndef CRASH_TEXT_H
#define CRASH_TEXT_H

#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace crash_report {

// One short line built without allocating, for a signal handler. Text that does not fit is cut.
class CrashText {
public:
    CrashText& add(std::string_view text)
    {
        for (const char character : text) {
            if (length < characters.size()) {
                characters[length] = character;
                ++length;
            }
        }
        return *this;
    }

    CrashText& add_number(std::uintptr_t number, int base)
    {
        const std::to_chars_result written
            = std::to_chars(characters.data() + length, characters.data() + characters.size(), number, base);
        length = static_cast<std::size_t>(written.ptr - characters.data());
        return *this;
    }

    [[nodiscard]] std::string_view view() const { return std::string_view(characters.data(), length); }

private:
    std::array<char, 128> characters { };
    std::size_t length = 0;
};

} // namespace crash_report

#endif /* CRASH_TEXT_H */
