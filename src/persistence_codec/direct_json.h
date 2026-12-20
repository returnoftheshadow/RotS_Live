#ifndef ROTS_PERSISTENCE_CODEC_DIRECT_JSON_H
#define ROTS_PERSISTENCE_CODEC_DIRECT_JSON_H
#include "rots/persistence_dto/character_record.h"
#include "rots/persistence_dto/inventory_bundle_record.h"
#include <string>
#include <string_view>

namespace rots::persistence_codec::detail {

// Mutable signed-32-bit wire keys eligible for lockstep canonical integer diffing.
// Every key listed here accepts the full [INT32_MIN, INT32_MAX] range at every position it
// appears in CharacterRecord and InventoryBundleRecord.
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

// Validates record and writes canonical compact JSON (sorted keys, trailing '\n') to out_json,
// matching render(schema(record)) + "\n" byte for byte. Returns false when record violates a
// schema constraint or uses a valid shape deferred to the DOM path (such as unnamed high skill
// slots or unnormalized truecolor fallback values). out_json contents are unspecified on false.
[[nodiscard]] bool direct_encode(
    const persistence_dto::CharacterRecord& record, std::string& out_json);
[[nodiscard]] bool direct_encode(
    const persistence_dto::InventoryBundleRecord& record, std::string& out_json);

// True when source and canonical match byte for byte outside canonical base-10 signed-32-bit
// integer values (excluding "-0") stored under CANONICAL_INT_EDIT_KEYS.
// Precondition: source came from an already-validated stored document.
[[nodiscard]] bool same_canonical_with_int_edits(
    std::string_view source, std::string_view canonical) noexcept;

// Decodes a complete JSON document into out_record, matching parse_document() + read_schema()
// (except source_json, which the caller assigns). Returns false on invalid input or any shape
// deferred to the DOM path (unknown fields, escapes, duplicate keys, legacy aliases).
// out_record contents are unspecified on false.
[[nodiscard]] bool try_direct_decode(
    std::string_view input, persistence_dto::CharacterRecord& out_record);
[[nodiscard]] bool try_direct_decode(
    std::string_view input, persistence_dto::InventoryBundleRecord& out_record);

} // namespace rots::persistence_codec::detail

#endif
