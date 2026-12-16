#pragma once

#include "rots/outcome/outcome.h"
#include "rots/persistence_dto/account_record.h"
#include "rots/persistence_dto/bank_vault_record.h"
#include "rots/persistence_dto/character_record.h"
#include "rots/persistence_dto/exploit_history.h"
#include "rots/persistence_dto/inventory_bundle_record.h"
#include <string_view>

namespace rots::persistence_codec {

// No input bytes, credentials or filenames are included in a failure.
enum class CodecError {
    Malformed, // Invalid syntax or truncated record.
    InvalidRecord, // Unsupported schema, field value or shape.
    Ambiguous // Legacy keys or identities would overwrite each other.
};

template <class Value>
using Result = outcome::Outcome<Value, CodecError>;

// Decode a complete account document and retain its source for localized edits.
[[nodiscard]] Result<persistence_dto::AccountRecord> decode_account(std::string_view input);
// Validate and encode account data, preserving original bytes on an unchanged record.
[[nodiscard]] Result<std::string> encode_account(const persistence_dto::AccountRecord& record);

// Decode a complete character document and retain its source for localized edits.
[[nodiscard]] Result<persistence_dto::CharacterRecord> decode_character(std::string_view input);
// Validate and encode character data, preserving original bytes on an unchanged record.
[[nodiscard]] Result<std::string> encode_character(const persistence_dto::CharacterRecord& record);

// Decode a complete inventory document and retain its source for localized edits.
[[nodiscard]] Result<persistence_dto::InventoryBundleRecord> decode_inventory(std::string_view input);
// Validate and encode inventory data, preserving original bytes on an unchanged record.
[[nodiscard]] Result<std::string> encode_inventory(const persistence_dto::InventoryBundleRecord& record);

// Decode a complete vault document and retain its source for localized edits.
[[nodiscard]] Result<persistence_dto::BankVaultRecord> decode_vault(std::string_view input);
// Validate and encode vault data, preserving original bytes on an unchanged record.
[[nodiscard]] Result<std::string> encode_vault(const persistence_dto::BankVaultRecord& record);

// Decode a complete exploits document and retain its source for localized edits.
[[nodiscard]] Result<persistence_dto::ExploitHistory> decode_exploits(std::string_view input);
// Validate and encode exploits data, preserving original bytes on an unchanged record.
[[nodiscard]] Result<std::string> encode_exploits(const persistence_dto::ExploitHistory& record);

} // namespace rots::persistence_codec
