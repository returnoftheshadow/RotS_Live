#ifndef ROTS_PERSISTENCE_CODEC_OPERATIONAL_LIMITS_H
#define ROTS_PERSISTENCE_CODEC_OPERATIONAL_LIMITS_H

#include <cstddef>

namespace rots::persistence_codec {

// Bound a single legacy input before decoding any records.
inline constexpr std::size_t MAX_LEGACY_BYTES = 8 * 1024 * 1024;
// A portable file can grow beyond its binary source through hex encoding.
inline constexpr std::size_t MAX_JSON_BYTES = 16 * 1024 * 1024;
// Maximum complete records in one file, subject to smaller format limits.
inline constexpr std::size_t MAX_ENTRIES = 32'768;

// Decoded legacy string lengths exclude the terminator. Post and letter bodies allow the
// MAX_STRING_LENGTH - 1 bytes the game's text editor has kept.
inline constexpr std::size_t MAX_BOARD_HEADING_BYTES = 512;
inline constexpr std::size_t MAX_EDITED_TEXT_BYTES = 8191;
inline constexpr std::size_t MAX_BOARD_BODY_BYTES = MAX_EDITED_TEXT_BYTES;
inline constexpr std::size_t MAX_MAIL_BODY_BYTES = MAX_EDITED_TEXT_BYTES;
// Bound the number of distinct folded recipient keys in one legacy import.
inline constexpr std::size_t MAX_MAIL_GROUPS = 1024;
// Site, issuer and signed creation time token lengths in legacy ban groups.
inline constexpr std::size_t MAX_BAN_SITE_BYTES = 50;
inline constexpr std::size_t MAX_BAN_ACTOR_BYTES = 12;
inline constexpr std::size_t MAX_BAN_DATE_BYTES = 11;

} // namespace rots::persistence_codec

#endif
