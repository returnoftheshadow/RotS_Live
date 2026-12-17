#ifndef ROTS_PERSISTENCE_CODEC_BAN_CODEC_H
#define ROTS_PERSISTENCE_CODEC_BAN_CODEC_H

#include "rots/persistence_codec/codec_result.h"
#include "rots/persistence_codec/decode_issues.h"
#include "rots/persistence_dto/operational_records.h"
#include <cstddef>
#include <string>
#include <string_view>

namespace rots::persistence_codec {

// Restrictions in stable creation order, oldest first. Ties keep input order.
using BanRecords = persistence_dto::OperationalRecords<persistence_dto::BanRecord>;

// Decode a complete badsites file, preserving site and issuer spelling. An incomplete
// group is MALFORMED. Invalid values and exceeded limits are INVALID_RECORD. An optional
// fresh collector receives original token locations and is borrowed only for this call.
[[nodiscard]] Result<BanRecords> decode_legacy_bans(
    std::string_view bytes, DecodeIssues* issues = nullptr);

// Decode an entire v1 document into owned restrictions. Reject malformed JSON or invalid fields.
[[nodiscard]] Result<BanRecords> decode_bans(std::string_view bytes);

// Emit canonical v1 JSON in stable creation order without modifying the input.
// Invalid records or output exceeding max_bytes or the format ceiling return INVALID_RECORD.
[[nodiscard]] Result<std::string> encode_bans(const BanRecords& records, std::size_t max_bytes);

// Return the exact byte count under the same validation and limits as encode_bans.
[[nodiscard]] Result<std::size_t> measure_bans(const BanRecords& records, std::size_t max_bytes);

} // namespace rots::persistence_codec

#endif
