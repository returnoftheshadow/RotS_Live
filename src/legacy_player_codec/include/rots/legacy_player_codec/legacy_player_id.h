#ifndef ROTS_LEGACY_PLAYER_CODEC_LEGACY_PLAYER_ID_H
#define ROTS_LEGACY_PLAYER_CODEC_LEGACY_PLAYER_ID_H

#include <cstdint>
#include <string_view>

namespace rots::legacy_player_codec {

// What a search of a legacy player file for its player ID found.
enum class LegacyIdStatus {
    FOUND, // The first idnum line holds a number.
    MISSING, // No idnum line comes before the end of the record.
    DAMAGED // The first idnum line holds no number that fits.
};

// The player ID written in a legacy player file.
struct LegacyPlayerId {
    LegacyIdStatus status = LegacyIdStatus::MISSING; // Whether id was read.
    std::int64_t id = 0; // The number as written, which may be 0 or negative. 0 unless FOUND.
};

// Finds the player ID in the text of a legacy player file. Reads files the full decoder refuses,
// so an ID can be reserved even when its character cannot be converted.
[[nodiscard]] LegacyPlayerId find_legacy_player_id(std::string_view player_text);

} // namespace rots::legacy_player_codec

#endif
