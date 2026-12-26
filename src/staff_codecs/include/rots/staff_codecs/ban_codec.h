#ifndef ROTS_STAFF_CODECS_BAN_CODEC_H
#define ROTS_STAFF_CODECS_BAN_CODEC_H

#include "rots/persistence_dto/ban_record.h"
#include "rots/persistence_dto/codec_result.h"
#include "rots/persistence_dto/operational_records.h"
#include "rots/staff_codecs/decode_issues.h"
#include <cstddef>
#include <string>
#include <string_view>

namespace rots::staff_codecs {

using persistence_dto::CodecError;
using persistence_dto::Result;

// Restrictions in stable creation order, oldest first. Ties keep input order.
using BanRecords = persistence_dto::OperationalRecords<persistence_dto::BanRecord>;

// Decodes a complete badsites file, preserving site and issuer spelling. Returns MALFORMED on an
// incomplete group and INVALID_RECORD on invalid values or exceeded limits. Records diagnostics
// and output-order positions in out_issues when supplied (see DecodeIssues).
[[nodiscard]] Result<BanRecords> decode_legacy_bans(
    std::string_view bytes, DecodeIssues* out_issues = nullptr);

// Decodes a complete v1 ban document in stable creation order. Returns MALFORMED on invalid JSON
// and INVALID_RECORD on unsupported fields or limits.
[[nodiscard]] Result<BanRecords> decode_bans(std::string_view bytes);

// Emits canonical v1 JSON in stable creation order. Returns INVALID_RECORD on invalid records or
// output exceeding max_bytes or MAX_JSON_BYTES.
[[nodiscard]] Result<std::string> encode_bans(const BanRecords& records, std::size_t max_bytes);

// Returns the exact byte count under the same validation and limits as encode_bans.
[[nodiscard]] Result<std::size_t> measure_bans(const BanRecords& records, std::size_t max_bytes);

} // namespace rots::staff_codecs

#endif
