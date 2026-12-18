#ifndef ROTS_PERSISTENCE_CODEC_BOARD_CODEC_H
#define ROTS_PERSISTENCE_CODEC_BOARD_CODEC_H

#include "rots/persistence_codec/codec_result.h"
#include "rots/persistence_codec/decode_issues.h"
#include "rots/persistence_dto/operational_records.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace rots::persistence_codec {

using persistence_dto::BoardRecord;

// A bulletin board's immutable identity and legacy display settings.
struct BoardDefinition {
    std::int32_t vnum; // World object number used to key the saved board.
    std::string_view short_name; // Case-sensitive basename of the board's files.
    std::string_view title; // Heading for both exported documents.
    std::size_t capacity; // Maximum saved posts.
};

// Both private projections preserve raw markup and may contain untrusted text.
struct BoardExports {
    std::string index; // Links to individual message anchors.
    std::string html; // Posts in display order.
};

// Canonical sizes of the private projections before publication.
struct BoardExportSizes {
    std::size_t index = 0; // Index bytes.
    std::size_t html = 0; // Complete post document bytes.
};

// All supported boards in legacy catalog order. Entries have static lifetime.
[[nodiscard]] const std::array<BoardDefinition, 24>& board_catalog() noexcept;

// Borrow the catalog entry for the world object number, or null for an unknown board.
[[nodiscard]] const BoardDefinition* find_board(std::int32_t vnum) noexcept;

// Decode one complete legacy file in display order, ignoring process-local slots and pointers.
// A zero body length becomes empty text. On success the collector identifies each such
// draft separately from completed empty posts, which have a one-byte terminator.
// Truncation or trailing bytes are MALFORMED. Invalid posts or counters are INVALID_RECORD.
// The optional fresh collector is borrowed for this call. Supply the catalog capacity.
[[nodiscard]] Result<BoardRecord> decode_legacy_board(std::string_view bytes,
    std::size_t capacity, DecodeIssues* issues = nullptr);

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

} // namespace rots::persistence_codec

#endif
