#ifndef ROTS_PERSISTENCE_CODEC_CANONICAL_INT_DIFF_H
#define ROTS_PERSISTENCE_CODEC_CANONICAL_INT_DIFF_H

// Recognises a saved document that differs from its new text only in the integers most saves
// change.

#include <string_view>

namespace rots::persistence_codec::detail {

// Keys of the integers same_canonical_with_int_edits() lets differ. Every key listed here accepts
// the full [INT32_MIN, INT32_MAX] range at every position it appears in CharacterRecord and
// InventoryBundleRecord.
inline constexpr std::string_view CANONICAL_INT_EDIT_KEYS[] = {
    "alignment",
    "drunk",
    "duration",
    "experience",
    "full",
    "gold",
    "health_regen",
    "hit",
    "last_logon",
    "mana_regen",
    "max_mini_level",
    "mini_level",
    "move_regen",
    "net_cost_per_hour",
    "nitems",
    "played_seconds",
    "retired_on",
    "spells_to_learn",
    "spirit",
    "thirst",
    "time",
    "timer",
    "weight",
    "wimp_level",
};

// True when source and canonical match byte for byte outside canonical base-10 signed-32-bit
// integer values (excluding "-0") stored under CANONICAL_INT_EDIT_KEYS. source is then valid too.
// Precondition: canonical is the rendered text of a valid record.
[[nodiscard]] bool same_canonical_with_int_edits(
    std::string_view source, std::string_view canonical) noexcept;

} // namespace rots::persistence_codec::detail

#endif
