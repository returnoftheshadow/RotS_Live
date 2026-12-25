#ifndef ROTS_LEGACY_PLAYER_CODEC_LEGACY_PASSWORD_H
#define ROTS_LEGACY_PLAYER_CODEC_LEGACY_PASSWORD_H

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace rots::legacy_player_codec {

// Bytes of a password that a legacy player file stores and the server's check compares.
inline constexpr std::size_t LEGACY_PASSWORD_LENGTH = 10;

// Returns the password saved in a player file that LegacyMigrationAdapter::player accepts, or
// nullopt when no player could type it: a missing, short, damaged or blank one, or the
// placeholder saved for characters without a password of their own. The result is a secret.
[[nodiscard]] std::optional<std::string> recover_legacy_password(std::string_view player_text);

// Returns the part of a typed password that the legacy check compares. Verify this part, not
// the whole input, so a player who types a longer password is still accepted.
[[nodiscard]] std::string_view significant_legacy_password(std::string_view typed);

} // namespace rots::legacy_player_codec

#endif
