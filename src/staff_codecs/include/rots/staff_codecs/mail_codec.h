#ifndef ROTS_STAFF_CODECS_MAIL_CODEC_H
#define ROTS_STAFF_CODECS_MAIL_CODEC_H

#include "rots/persistence_dto/codec_result.h"
#include "rots/persistence_dto/mail_message.h"
#include "rots/persistence_dto/operational_records.h"
#include "rots/staff_codecs/decode_issues.h"
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rots::staff_codecs {

using persistence_dto::CodecError;
using persistence_dto::Result;

// Complete delivery history in one mailbox.
using MailRecords = persistence_dto::OperationalRecords<persistence_dto::MailMessage>;
// Owned delivery names and their mailboxes in ascending folded name order.
using LegacyMail = std::vector<std::pair<std::string, MailRecords>>;

// Folds ASCII capitals to lowercase. Returns INVALID_RECORD for empty, NUL-containing, non-ASCII,
// or >15-byte names.
[[nodiscard]] Result<std::string> folded_name(std::string_view name);

// Decodes a confirmed 32-bit little-endian mail snapshot grouped by ascending folded recipient name,
// with equal timestamps keeping ascending header offset order. Returns MALFORMED on a partial block
// and INVALID_RECORD on invalid fields, broken chains, or limit violations. Unreferenced unknown-tag
// blocks are skipped; a link to one is INVALID_RECORD. When supplied, records diagnostics, positions
// in group then delivery order, and skipped offsets in out_issues (see DecodeIssues).
[[nodiscard]] Result<LegacyMail> decode_legacy_mail(
    std::string_view bytes, DecodeIssues* out_issues = nullptr);

// Decodes one complete v1 mailbox in ascending timestamp order (ties keep array order). Returns
// MALFORMED on invalid JSON and INVALID_RECORD on unsupported records or limits.
[[nodiscard]] Result<MailRecords> decode_mailbox(std::string_view bytes);

// Emits canonical v1 JSON in stable chronological order. Returns INVALID_RECORD on invalid records
// or output exceeding max_bytes or MAX_JSON_BYTES.
[[nodiscard]] Result<std::string> encode_mailbox(const MailRecords& records, std::size_t max_bytes);

// Returns the exact canonical byte count under the same validation and limits as encode_mailbox.
[[nodiscard]] Result<std::size_t> measure_mailbox(const MailRecords& records, std::size_t max_bytes);

} // namespace rots::staff_codecs

#endif
