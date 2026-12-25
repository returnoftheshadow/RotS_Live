#ifndef ROTS_STAFF_CODECS_BOARD_CODEC_H
#define ROTS_STAFF_CODECS_BOARD_CODEC_H

#include "rots/persistence_dto/board_record.h"
#include "rots/persistence_dto/codec_result.h"
#include "rots/staff_codecs/decode_issues.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace rots::staff_codecs {

using persistence_dto::BoardRecord;
using persistence_dto::CodecError;
using persistence_dto::Result;

// A bulletin board's immutable identity and legacy display settings.
struct BoardDefinition {
    std::int32_t vnum; // World object number used to key the saved board.
    std::string_view short_name; // Case-sensitive basename of the board's files.
    std::string_view title; // Heading for both exported documents.
    std::size_t capacity; // Maximum saved posts.
};

// Exported legacy HTML documents; both preserve raw markup and may contain untrusted text.
struct BoardExports {
    std::string index; // Links to individual message anchors.
    std::string html; // Posts in display order.
};

// Byte counts of the legacy HTML documents produced by render_board.
struct BoardExportSizes {
    std::size_t index = 0; // Index bytes.
    std::size_t html = 0; // Complete post document bytes.
};

// All supported boards in legacy catalog order. Entries have static lifetime.
[[nodiscard]] const std::array<BoardDefinition, 24>& board_catalog() noexcept;

// Borrow the catalog entry for the world object number, or null for an unknown board.
[[nodiscard]] const BoardDefinition* find_board(std::int32_t vnum) noexcept;

// Decodes one complete legacy board file in display order within its catalog capacity; posts saved
// with an unfinished body decode as empty text. Returns MALFORMED on truncation or trailing bytes
// and INVALID_RECORD on invalid posts or counters. Records diagnostics, positions, and drafts in
// out_issues when supplied (see DecodeIssues).
[[nodiscard]] Result<BoardRecord> decode_legacy_board(std::string_view bytes,
    std::size_t capacity, DecodeIssues* out_issues = nullptr);

// Decode a complete v1 board within its catalog capacity, preserving order and counter.
[[nodiscard]] Result<BoardRecord> decode_board(std::string_view bytes, std::size_t capacity);

// Return canonical v1 JSON or INVALID_RECORD for bad data or an exceeded size or post limit.
[[nodiscard]] Result<std::string> encode_board(const BoardRecord& record,
    std::size_t max_bytes, std::size_t capacity);

// Return the exact JSON size under the same validation and limits as encode_board.
[[nodiscard]] Result<std::size_t> measure_board(const BoardRecord& record,
    std::size_t max_bytes, std::size_t capacity);

// Render both legacy documents, including titled empty listings. A catalog mismatch,
// invalid board or either file exceeding max_bytes yields INVALID_RECORD.
[[nodiscard]] Result<BoardExports> render_board(const BoardDefinition& board,
    const BoardRecord& record, std::size_t max_bytes);

// Return both byte counts under the same validation and limits as render_board.
[[nodiscard]] Result<BoardExportSizes> measure_board_exports(const BoardDefinition& board,
    const BoardRecord& record, std::size_t max_bytes);

} // namespace rots::staff_codecs

#endif
