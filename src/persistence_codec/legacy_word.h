#ifndef ROTS_PERSISTENCE_CODEC_LEGACY_WORD_H
#define ROTS_PERSISTENCE_CODEC_LEGACY_WORD_H

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace rots::persistence_codec {

// Read an unaligned signed little-endian word from a confirmed 32-bit snapshot.
// A short or out-of-range field has no value.
[[nodiscard]] inline std::optional<std::int32_t> legacy_word(std::string_view bytes, std::size_t offset)
{
    constexpr std::size_t WIDTH = 4;
    if (offset > bytes.size() || bytes.size() - offset < WIDTH) {
        return std::nullopt;
    }

    std::int64_t value = 0;
    for (std::size_t index = 0; index < WIDTH; ++index) {
        const auto octet = static_cast<unsigned char>(bytes[offset + index]);
        value |= static_cast<std::int64_t>(octet) << (8 * index);
    }

    // Subtract in a wider signed type so narrowing is defined even before C++20.
    if (value >= (std::int64_t { 1 } << 31)) {
        value -= std::int64_t { 1 } << 32;
    }

    return static_cast<std::int32_t>(value);
}

} // namespace rots::persistence_codec

#endif
