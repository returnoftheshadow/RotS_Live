#ifndef ROTS_PERSISTENCE_CODEC_SCHEMA_H
#define ROTS_PERSISTENCE_CODEC_SCHEMA_H
#include "document.h"

namespace rots::persistence_codec::detail {
// Whose colors are mapped. Account reads accept unknown slots and modes; character reads reject
// them.
enum class ColorOwner {
    CHARACTER, // One character's saved colors.
    ACCOUNT // The colors shared by an account's characters.
};

// Maps the optional "colors" object. Returns false on an unsupported slot, mode or channel value.
[[nodiscard]] bool colors(
    Fields fields, persistence_dto::ColorSettings& in_out_settings, ColorOwner owner);

// Maps one record type to or from its document, in the direction fields holds. Returns false when
// a required field is missing or a value is outside the format's range.
[[nodiscard]] bool schema(Fields fields, persistence_dto::AccountRecord& in_out_record);
[[nodiscard]] bool schema(Fields fields, persistence_dto::CharacterRecord& in_out_record);
[[nodiscard]] bool schema(Fields fields, persistence_dto::InventoryBundleRecord& in_out_record);
[[nodiscard]] bool schema(Fields fields, persistence_dto::BankVaultRecord& in_out_record);
[[nodiscard]] bool schema(Fields fields, persistence_dto::ExploitHistory& in_out_record);
[[nodiscard]] bool schema(Fields fields, persistence_dto::ClaimRecord& in_out_record);
} // namespace rots::persistence_codec::detail

#endif
