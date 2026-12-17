#ifndef ROTS_PERSISTENCE_CODEC_KILL_CODEC_H
#define ROTS_PERSISTENCE_CODEC_KILL_CODEC_H

#include "rots/persistence_codec/codec_result.h"
#include "rots/persistence_codec/decode_issues.h"
#include "rots/persistence_dto/operational_records.h"
#include <string>
#include <string_view>

namespace rots::persistence_codec {

// Complete history, oldest first with ties in input order, including expired kills.
using KillRecords = persistence_dto::OperationalRecords<persistence_dto::PkillRecord>;

// Decode a confirmed little-endian 32-bit kill file. Borrow a fresh optional collector
// for this call. Truncated rows are MALFORMED. Nonpositive IDs and excess counts are
// INVALID_RECORD. No player lookup or ranking is performed.
[[nodiscard]] Result<KillRecords> decode_legacy_kills(
    std::string_view bytes, DecodeIssues* issues = nullptr);

// Decode a complete v1 document to owned, ordered history. Reject levels outside 0–255.
[[nodiscard]] Result<KillRecords> decode_kills(std::string_view bytes);

// Write canonical ordered v1 JSON without changing the input. Invalid records and
// output exceeding max_bytes or the format ceiling return INVALID_RECORD.
[[nodiscard]] Result<std::string> encode_kills(const KillRecords& records, std::size_t max_bytes);

// Return the exact encoded size under the same validation and limits as encode_kills.
[[nodiscard]] Result<std::size_t> measure_kills(const KillRecords& records, std::size_t max_bytes);

} // namespace rots::persistence_codec

#endif
