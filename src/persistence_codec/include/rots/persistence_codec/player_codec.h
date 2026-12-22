#ifndef ROTS_PERSISTENCE_CODEC_PLAYER_CODEC_H
#define ROTS_PERSISTENCE_CODEC_PLAYER_CODEC_H

#include "rots/persistence_codec/codec_result.h"
#include "rots/persistence_dto/account_record.h"
#include "rots/persistence_dto/bank_vault_record.h"
#include "rots/persistence_dto/character_record.h"
#include "rots/persistence_dto/claim_record.h"
#include "rots/persistence_dto/exploit_history.h"
#include "rots/persistence_dto/inventory_bundle_record.h"
#include <string>
#include <string_view>

namespace rots::persistence_codec {

// Each decode_ function reads one complete JSON document and keeps the input in the record's
// source_json. Fails with MALFORMED when the input is not one supported JSON object, and with
// INVALID_RECORD when a field is missing, out of range or of the wrong type.
//
// Each encode_ function returns the JSON for a record. Output on success always decodes cleanly
// through its matching decode_ function. A record with source_json keeps that document's unknown
// fields, and an unchanged record returns its exact bytes. Fails with INVALID_RECORD when a value
// is out of range or the edit cannot keep an unknown field.

// Account identity, roster and shared preferences.
[[nodiscard]] Result<persistence_dto::AccountRecord> decode_account(std::string_view input);
[[nodiscard]] Result<std::string> encode_account(const persistence_dto::AccountRecord& record);

// One character.
[[nodiscard]] Result<persistence_dto::CharacterRecord> decode_character(std::string_view input);
[[nodiscard]] Result<std::string> encode_character(const persistence_dto::CharacterRecord& record);

// One character's object save.
[[nodiscard]] Result<persistence_dto::InventoryBundleRecord> decode_inventory(
    std::string_view input);
[[nodiscard]] Result<std::string> encode_inventory(
    const persistence_dto::InventoryBundleRecord& record);

// One account vault.
[[nodiscard]] Result<persistence_dto::BankVaultRecord> decode_vault(std::string_view input);
[[nodiscard]] Result<std::string> encode_vault(const persistence_dto::BankVaultRecord& record);

// One character's exploit log.
[[nodiscard]] Result<persistence_dto::ExploitHistory> decode_exploits(std::string_view input);
[[nodiscard]] Result<std::string> encode_exploits(const persistence_dto::ExploitHistory& record);

// One unowned character's claim. A password claim needs a $6$ verifier, a staff claim none.
[[nodiscard]] Result<persistence_dto::ClaimRecord> decode_claim(std::string_view input);
[[nodiscard]] Result<std::string> encode_claim(const persistence_dto::ClaimRecord& record);

} // namespace rots::persistence_codec

#endif
