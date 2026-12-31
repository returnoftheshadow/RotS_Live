#ifndef ROTS_ROTSTOOL_INPUT_NAME_H
#define ROTS_ROTSTOOL_INPUT_NAME_H

#include "rots/storage_fs/file_issue_sink.h"
#include <array>
#include <cstddef>
#include <filesystem>
#include <iosfwd>
#include <string>
#include <string_view>

namespace rotstool {

// Returns text that is safe inside one terminal line or tab-separated field. A backslash and every
// byte outside printable ASCII become \xHH, as InputName::print writes them; spaces stay.
[[nodiscard]] std::string printable(std::string_view text);

// One input path relative to the snapshot root, in fixed storage that never allocates. A path
// longer than the storage keeps its leading code units.
class InputName {
public:
    // Replace the stored path with relative.
    void assign(const std::filesystem::path& relative) noexcept;
    // Replace the stored path with a relative key that already uses '/' separators.
    void assign_key(std::string_view key) noexcept;
    // Add child as one more component of the stored path.
    void append(rots::storage_fs::EntryName child) noexcept;
    // True when no path is stored.
    [[nodiscard]] bool empty() const noexcept { return length == 0; }
    // Write the path with '/' separators. Space, backslash and every code unit outside
    // printable ASCII are written as \xHH (\uHHHH for a wide unit above 0xFF), so a hostile
    // name cannot split a field, start a line or send a terminal control sequence. A truncated
    // path ends in "...".
    void print(std::ostream& out) const;

private:
    // Append one unit, or mark the path truncated when the storage is full.
    void push(std::filesystem::path::value_type unit) noexcept;

    // "boards/" and one name of at most 255 units. Every path the game itself writes fits.
    static constexpr std::size_t CAPACITY = 262;

    std::array<std::filesystem::path::value_type, CAPACITY> units { }; // Unescaped native path.
    std::size_t length = 0; // Units in use.
    bool truncated = false; // Units were dropped; see print().
};

} // namespace rotstool

#endif
