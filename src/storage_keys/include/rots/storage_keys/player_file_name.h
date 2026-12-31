#ifndef ROTS_STORAGE_KEYS_PLAYER_FILE_NAME_H
#define ROTS_STORAGE_KEYS_PLAYER_FILE_NAME_H

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace rots::storage_keys {

// What follows the character's name in the name of a legacy player file.
enum class PlayerFileFields {
    NONE, // Nothing: the file is named after the character alone.
    NUMBERS, // Five numbers, as the game writes them.
    NUMBERS_WITH_GAPS, // Five fields holding digits or nothing, with at least one empty.
    OTHER // Five fields, at least one of them holding something other than digits.
};

// Parsed components of a legacy player file name: <name>, or
// <name>.<level>.<race>.<id>.<login time>.<flags>.
struct LegacyPlayerFileName {
    std::string name; // Text before the first dot, as written.
    PlayerFileFields fields = PlayerFileFields::NONE; // What follows the name.
    // The third field, or 0 when it is missing, not a whole number or too large.
    std::uint64_t indexed_id = 0;
    bool id_overflowed = false; // The third field starts with a number too large for indexed_id.
    // The fourth field (Unix save time), or 0 when it is missing, not all digits or too large.
    std::int64_t saved_at = 0;
};

// Parses file_name into its legacy player file components, or returns std::nullopt when it has
// neither form; accepts any non-empty name prefix before the first dot.
[[nodiscard]] std::optional<LegacyPlayerFileName> parse_player_file_name(
    std::string_view file_name);

// Returns true when file_name is a versioned save of name (five dot-separated numeric fields,
// allowing empty fields except the last).
[[nodiscard]] bool is_saved_version(std::string_view file_name, std::string_view name);

} // namespace rots::storage_keys

#endif
