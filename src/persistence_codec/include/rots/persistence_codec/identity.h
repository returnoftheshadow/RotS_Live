#pragma once
#include <string>
#include <string_view>
namespace rots::persistence_codec {
// Trim ASCII whitespace and fold legacy login keys without locale-dependent conversions.
[[nodiscard]] std::string normalize(std::string_view input);
// Validate a normalized legacy character key (1 to 20 bytes).
[[nodiscard]] bool valid_name(std::string_view name);
// Accept mixed case in a character key without stripping whitespace.
[[nodiscard]] bool valid_character_name(std::string_view name);
// Validate a normalized account email using the legacy storage alphabet.
[[nodiscard]] bool valid_email(std::string_view email);
} // namespace rots::persistence_codec
