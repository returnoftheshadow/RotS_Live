#ifndef ROTS_PERSISTENCE_CODEC_MAIL_CODEC_H
#define ROTS_PERSISTENCE_CODEC_MAIL_CODEC_H

#include "rots/persistence_codec/codec_result.h"
#include "rots/persistence_codec/decode_issues.h"
#include "rots/persistence_dto/operational_records.h"
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rots::persistence_codec {

// Complete delivery history in one mailbox.
using MailRecords = persistence_dto::OperationalRecords<persistence_dto::MailMessage>;
// Owned delivery names and their mailboxes in ascending folded name order.
using LegacyMail = std::vector<std::pair<std::string, MailRecords>>;

// Fold only ASCII capitals. Reject empty names, NUL, non-ASCII and names over 15 bytes.
[[nodiscard]] Result<std::string> folded_name(std::string_view name);

// Decode an entire confirmed 32-bit little-endian snapshot without resolving player IDs.
// On success, the optional fresh collector has source offsets in group then delivery order.
// A partial block is MALFORMED. Invalid fields, chains and limit violations are INVALID_RECORD.
// As the server's boot scan does, skip a block with an unknown tag when no chain links to it.
// On success its byte offset goes to ignored_blocks; a link to it is INVALID_RECORD.
// Borrow inputs only for this call. Equal timestamps keep ascending header offset order.
[[nodiscard]] Result<LegacyMail> decode_legacy_mail(std::string_view bytes, DecodeIssues* issues = nullptr);

// Decode one complete v1 collection. Order by ascending time, keeping ties in array order.
// Reject malformed JSON with MALFORMED and unsupported records with INVALID_RECORD.
// The store checks membership against the caller's key.
[[nodiscard]] Result<MailRecords> decode_mailbox(std::string_view bytes);

// Return canonical v1 JSON in stable chronological order without mutating records.
// Reject invalid records and output beyond max_bytes or the file limit with INVALID_RECORD.
[[nodiscard]] Result<std::string> encode_mailbox(const MailRecords& records, std::size_t max_bytes);

// Count the canonical bytes under the same constraints without building the document.
[[nodiscard]] Result<std::size_t> measure_mailbox(const MailRecords& records, std::size_t max_bytes);

} // namespace rots::persistence_codec

#endif
