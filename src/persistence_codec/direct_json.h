#ifndef ROTS_PERSISTENCE_CODEC_DIRECT_JSON_H
#define ROTS_PERSISTENCE_CODEC_DIRECT_JSON_H
#include "rots/persistence_dto/bank_vault_record.h"
#include "rots/persistence_dto/character_record.h"
#include "rots/persistence_dto/exploit_history.h"
#include "rots/persistence_dto/inventory_bundle_record.h"
#include <string>
#include <string_view>

namespace rots::persistence_codec::detail {

// Validates record and writes canonical compact JSON (sorted keys, trailing '\n') directly to out
// without building a DOM tree. Returns false if record violates any schema constraint.
[[nodiscard]] bool direct_encode(const persistence_dto::CharacterRecord& record, std::string& out);
[[nodiscard]] bool direct_encode(
    const persistence_dto::InventoryBundleRecord& record, std::string& out);
[[nodiscard]] bool direct_encode(const persistence_dto::BankVaultRecord& record, std::string& out);
[[nodiscard]] bool direct_encode(const persistence_dto::ExploitHistory& record, std::string& out);

// True when source and canonical are byte-for-byte identical everywhere except for canonical
// signed-32-bit decimal integers inside safe mutable numeric fields (so unknown fields, custom
// formatting, trailing newline presence, and structural rules are guaranteed identical).
// Precondition: source came from an already-validated stored document; every listed mutable key
// accepts the full signed int32_t range in schema().
[[nodiscard]] bool same_canonical_with_int_edits(
    std::string_view source, std::string_view canonical) noexcept;

// Fast zero-DOM streaming decoders. Return true only when input is a valid document containing
// solely known schema fields with no duplicate keys or legacy aliases, leaving exact
// source_element tokens intact. Return false on any surprise so callers fall back to
// parse_document() + read_schema().
[[nodiscard]] bool try_direct_decode(
    std::string_view input, persistence_dto::CharacterRecord& out_record);
[[nodiscard]] bool try_direct_decode(
    std::string_view input, persistence_dto::InventoryBundleRecord& out_record);

} // namespace rots::persistence_codec::detail

#endif
