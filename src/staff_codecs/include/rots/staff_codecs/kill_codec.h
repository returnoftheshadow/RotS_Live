#ifndef ROTS_STAFF_CODECS_KILL_CODEC_H
#define ROTS_STAFF_CODECS_KILL_CODEC_H

#include "rots/persistence_dto/codec_result.h"
#include "rots/persistence_dto/operational_records.h"
#include "rots/persistence_dto/pkill_record.h"
#include "rots/staff_codecs/decode_issues.h"
#include <string>
#include <string_view>

namespace rots::staff_codecs {

using persistence_dto::CodecError;
using persistence_dto::Result;

// Complete history, oldest first with ties in input order, including expired kills.
using KillRecords = persistence_dto::OperationalRecords<persistence_dto::PkillRecord>;

// Decodes a confirmed little-endian 32-bit kill file into chronological history. An ID of 0
// decodes as an absent killer or victim (see PkillRecord). Returns MALFORMED on truncated rows and
// INVALID_RECORD on negative IDs, blank rows or exceeded limits. A row is blank when it names neither
// player and its victim level is 0. Records diagnostics and output-order positions in out_issues
// when supplied (see DecodeIssues).
[[nodiscard]] Result<KillRecords> decode_legacy_kills(
    std::string_view bytes, DecodeIssues* out_issues = nullptr);

// Decodes a complete v1 kill document into owned chronological history. Returns
// INVALID_RECORD on levels outside 0-255 and on blank records, as decode_legacy_kills does.
[[nodiscard]] Result<KillRecords> decode_kills(std::string_view bytes);

// Emits canonical ordered v1 JSON. Returns INVALID_RECORD on invalid records or output exceeding
// max_bytes or MAX_JSON_BYTES.
[[nodiscard]] Result<std::string> encode_kills(const KillRecords& records, std::size_t max_bytes);

// Returns the exact encoded size under the same validation and limits as encode_kills.
[[nodiscard]] Result<std::size_t> measure_kills(const KillRecords& records, std::size_t max_bytes);

} // namespace rots::staff_codecs

#endif
