#ifndef ROTS_PERSISTENCE_CODEC_SAVED_NAMES_H
#define ROTS_PERSISTENCE_CODEC_SAVED_NAMES_H

// The names a character save gives to flag bits and color slots, for readers of other formats.

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace rots::persistence_codec {

// Each _flag_names function returns the saved names of the bits set in bits, in the order a save
// lists them. A bit without a saved name is left out.

// Names bits of CharacterRecord::player_flags.
[[nodiscard]] std::vector<std::string> player_flag_names(std::uint32_t bits);
// Names bits of CharacterRecord::preference_flags.
[[nodiscard]] std::vector<std::string> preference_flag_names(std::uint32_t bits);
// Names bits of CharacterRecord::affected_flags and of each affect's flags.
[[nodiscard]] std::vector<std::string> affected_flag_names(std::uint32_t bits);

// Returns every bit that affected_flag_names can name.
[[nodiscard]] std::uint32_t supported_affects() noexcept;

// Returns the key of a color slot in CharacterRecord::colors, or an empty view for a slot past the
// last one. The view has static lifetime.
[[nodiscard]] std::string_view color_slot_name(std::size_t slot) noexcept;

} // namespace rots::persistence_codec

#endif
