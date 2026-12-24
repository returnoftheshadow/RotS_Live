#include "rots/persistence_codec/board_codec.h"
#include "legacy_word.h"
#include "operational_json.h"
#include "rots/persistence_codec/operational_limits.h"
#include <algorithm>
#include <charconv>
#include <initializer_list>
#include <limits>
#include <set>
#include <utility>
#include <vector>

namespace rots::persistence_codec {
namespace {
    using persistence_dto::BoardPost;
    constexpr std::size_t STANDARD_CAPACITY = 100;
    constexpr std::size_t LARGE_CAPACITY = 500;

    constexpr std::array<BoardDefinition, 24> CATALOG { {
        { 1112, "boa12", "Mobile board", STANDARD_CAPACITY },
        { 1111, "boa11", "Object board", STANDARD_CAPACITY },
        { 1110, "objects", "Zone assignment Board", STANDARD_CAPACITY },
        { 1109, "zones", "Whitie mortal Board", STANDARD_CAPACITY },
        { 1108, "mob", "Zone planning Board", STANDARD_CAPACITY },
        { 1107, "shaping", "Creepy Bug Board", STANDARD_CAPACITY },
        { 1106, "immort", "Immortal Board", LARGE_CAPACITY },
        { 1105, "dim", "Dim's Board", STANDARD_CAPACITY },
        { 1104, "general", "News Board", LARGE_CAPACITY },
        { 1119, "boa13", "Uruk Board", STANDARD_CAPACITY },
        { 1118, "boa14", "Flame Board", STANDARD_CAPACITY },
        { 1117, "boa15", "New World board", STANDARD_CAPACITY },
        { 1116, "boa16", "East board", STANDARD_CAPACITY },
        { 1114, "boa17", "Bright ideas Board", STANDARD_CAPACITY },
        { 1113, "boa18", "Prami Help Board", STANDARD_CAPACITY },
        { 1127, "lightic", "Light Races IC Board", STANDARD_CAPACITY },
        { 1128, "darkic", "Evil Races IC Board", STANDARD_CAPACITY },
        { 1129, "seether", "Seether's Board", STANDARD_CAPACITY },
        { 1130, "orcboard", "Orcish bulletin board", STANDARD_CAPACITY },
        { 1131, "cheaters", "Cheater board", STANDARD_CAPACITY },
        { 1132, "magiboard", "Magus bulletin board", STANDARD_CAPACITY },
        { 1133, "magiic", "Magus IC bulletin board", STANDARD_CAPACITY },
        { 1134, "coders", "Loman/Fingolfin Code Board", STANDARD_CAPACITY },
        { 1135, "Alkar", "Alkar's board", STANDARD_CAPACITY },
    } };

    constexpr operational_json::Field<BoardPost> FIELDS[] = {
        { "message_number", &BoardPost::message_number },
        { "posted_at", &BoardPost::posted_at },
        { "heading_hex", &BoardPost::heading, MAX_BOARD_HEADING_BYTES },
        { "body_hex", &BoardPost::body, MAX_BOARD_BODY_BYTES },
        { "level", &BoardPost::level },
    };

    // True when capacity matches one of the two supported catalog board sizes.
    [[nodiscard]] bool valid_capacity(std::size_t capacity)
    {
        return capacity == STANDARD_CAPACITY || capacity == LARGE_CAPACITY;
    }

    // True when board satisfies schema version, capacity, unique post numbering, and text limits.
    [[nodiscard]] bool valid_board(const BoardRecord& board, std::size_t capacity)
    {
        if (!valid_capacity(capacity)) {
            return false;
        }

        if (board.schema_version != 1 || board.last_message < 0 || board.entries.size() > capacity) {
            return false;
        }

        std::set<std::int32_t> numbers;
        for (const BoardPost& post : board.entries) {
            if (post.message_number <= 0 || post.message_number > board.last_message) {
                return false;
            }

            const bool unique = numbers.insert(post.message_number).second;
            if (!unique) {
                return false;
            }

            if (post.heading.size() > MAX_BOARD_HEADING_BYTES || post.body.size() > MAX_BOARD_BODY_BYTES) {
                return false;
            }

            if (post.heading.find('\0') != std::string::npos || post.body.find('\0') != std::string::npos) {
                return false;
            }
        }

        return true;
    }

    // Reads posts in physical order. Lost framing stops this board, while complete
    // fields with invalid text or numbers still leave following posts inspectable.
    class LegacyBoardReader {
    public:
        // Both bytes and in_out_issues must remain alive until read returns.
        LegacyBoardReader(std::string_view bytes, DecodeIssues& in_out_issues)
            : input(bytes)
            , report(in_out_issues)
        {
        }

        // Decodes the board header and all posts up to capacity.
        [[nodiscard]] Result<BoardRecord> read(std::size_t capacity)
        {
            constexpr std::size_t HEADER_BYTES = 8;
            constexpr std::size_t COUNTER_OFFSET = 4;
            if (input.size() > MAX_LEGACY_BYTES) {
                return stop({ }, DecodeField::FILE_SIZE, DecodeReason::LIMIT);
            }

            if (input.size() < HEADER_BYTES) {
                return stop({ { }, input.size() }, DecodeField::RECORD, DecodeReason::TRUNCATED);
            }

            const std::optional<std::int32_t> count_word = legacy_word(input, 0);
            const std::int32_t count = *count_word;
            if (count < 0 || !valid_capacity(capacity)) {
                return stop({ { }, 0 }, DecodeField::BOARD_COUNT, DecodeReason::INVALID_VALUE);
            }

            const auto size = static_cast<std::size_t>(count);
            if (size > capacity) {
                return stop({ { }, 0 }, DecodeField::BOARD_COUNT, DecodeReason::LIMIT);
            }

            BoardRecord board;
            const std::optional<std::int32_t> counter_word = legacy_word(input, COUNTER_OFFSET);
            board.last_message = *counter_word;
            if (board.last_message < 0) {
                return stop({ { }, COUNTER_OFFSET }, DecodeField::BOARD_COUNTER, DecodeReason::INVALID_VALUE);
            }

            board.entries.reserve(size);
            cursor = HEADER_BYTES;
            std::vector<SourcePosition> positions;
            positions.reserve(size);
            for (std::size_t item = 1; item <= size; ++item) {
                positions.push_back({ item, cursor });
                BoardPost post;
                if (!read_post(item, board.last_message, post)) {
                    return Result<BoardRecord>::failure(error);
                }

                board.entries.push_back(std::move(post));
            }

            if (cursor != input.size()) {
                report.report({ { }, cursor }, DecodeField::RECORD, DecodeReason::INVALID_VALUE);
                report.complete = false;
                return Result<BoardRecord>::failure(CodecError::MALFORMED);
            }

            if (report.observed != 0) {
                return Result<BoardRecord>::failure(CodecError::INVALID_RECORD);
            }

            report.positions = std::move(positions);
            report.drafts = std::move(drafts);
            return Result<BoardRecord>::success(std::move(board));
        }

    private:
        // Records a fatal scan error and returns the resulting failure outcome.
        [[nodiscard]] Result<BoardRecord> stop(
            SourcePosition position, DecodeField field, DecodeReason reason)
        {
            stop_scan(position, field, reason);
            return Result<BoardRecord>::failure(error);
        }

        // Marks the scan incomplete and upgrades error to MALFORMED on truncation.
        void stop_scan(SourcePosition position, DecodeField field, DecodeReason reason)
        {
            report.report(position, field, reason);
            report.complete = false;
            if (reason == DecodeReason::TRUNCATED) {
                error = CodecError::MALFORMED;
            }
        }

        // Each nonzero length includes its terminator; both follow the process-local slot and pointer.
        [[nodiscard]] bool read_post(std::size_t item, std::int32_t last_message, BoardPost& out_post)
        {
            constexpr std::size_t POST_BYTES = 28;
            constexpr std::size_t NUMBER_OFFSET = 4;
            constexpr std::size_t LEVEL_OFFSET = 12;
            constexpr std::size_t DATE_OFFSET = 16;
            constexpr std::size_t HEADING_LENGTH = 20;
            constexpr std::size_t BODY_LENGTH = 24;
            if (input.size() - cursor < POST_BYTES) {
                stop_scan({ item, cursor }, DecodeField::RECORD, DecodeReason::TRUNCATED);
                return false;
            }

            const std::size_t header = cursor;
            cursor += POST_BYTES;
            const std::optional<std::int32_t> number_word = legacy_word(input, header + NUMBER_OFFSET);
            const std::optional<std::int32_t> level_word = legacy_word(input, header + LEVEL_OFFSET);
            const std::optional<std::int32_t> date_word = legacy_word(input, header + DATE_OFFSET);
            out_post.message_number = *number_word;
            out_post.level = *level_word;
            out_post.posted_at = *date_word;
            const bool valid_number = out_post.message_number > 0
                && out_post.message_number <= last_message;
            if (!valid_number || !numbers.insert(out_post.message_number).second) {
                report.report({ item, header + NUMBER_OFFSET }, DecodeField::BOARD_NUMBER, DecodeReason::INVALID_VALUE);
            }

            if (!read_text(item, header + HEADING_LENGTH, DecodeField::BOARD_HEADING, MAX_BOARD_HEADING_BYTES, out_post.heading)) {
                return false;
            }

            // save_board stores a zero length and no bytes for a post whose text is unfinished.
            const std::optional<std::int32_t> body_length = legacy_word(input, header + BODY_LENGTH);
            if (*body_length == 0) {
                drafts.push_back({ item, out_post.message_number });
                return true;
            }

            return read_text(item, header + BODY_LENGTH, DecodeField::BOARD_BODY, MAX_BOARD_BODY_BYTES, out_post.body);
        }

        // Reads one length-prefixed NUL-terminated string field at cursor into out_text.
        [[nodiscard]] bool read_text(std::size_t item, std::size_t length_offset, DecodeField field,
            std::size_t limit, std::string& out_text)
        {
            const std::optional<std::int32_t> length_word = legacy_word(input, length_offset);
            const std::int32_t length = *length_word;
            if (length <= 0) {
                stop_scan({ item, length_offset }, field, DecodeReason::INVALID_VALUE);
                return false;
            }

            const auto width = static_cast<std::size_t>(length);
            if (width - 1 > limit) {
                stop_scan({ item, length_offset }, field, DecodeReason::LIMIT);
                return false;
            }

            if (width > input.size() - cursor) {
                stop_scan({ item, cursor }, field, DecodeReason::TRUNCATED);
                return false;
            }

            const std::string_view text = input.substr(cursor, width);
            if (text.find('\0') != width - 1) {
                report.report({ item, cursor }, field, DecodeReason::INVALID_VALUE);
            } else {
                out_text.assign(text.data(), width - 1);
            }

            cursor += width;
            return true;
        }

        std::string_view input; // Borrowed legacy bytes.
        DecodeIssues& report; // Bounded caller diagnostics or local counter.
        std::size_t cursor = 0; // First unread byte of the next field.
        std::set<std::int32_t> numbers; // Post numbers seen in this board.
        std::vector<BoardDraft> drafts; // Abandoned draft posts collected during read and moved to report.drafts on success.
        CodecError error = CodecError::INVALID_RECORD; // Truncation changes the category to MALFORMED.
    };

    // Counts one projection and optionally appends the same fragments to a caller-owned buffer.
    class Projection {
    public:
        // Binds a byte limit and optional destination buffer to append to (null when measuring only).
        Projection(std::size_t max_bytes, std::string* out_destination)
            : limit(std::min(max_bytes, MAX_JSON_BYTES))
            , output(out_destination)
        {
        }

        // Appends fragments within the byte ceiling; returns false if the limit would be exceeded.
        [[nodiscard]] bool append(std::initializer_list<std::string_view> fragments)
        {
            for (const std::string_view fragment : fragments) {
                if (fragment.size() > limit - used) {
                    return false;
                }

                used += fragment.size();
                if (output != nullptr) {
                    output->append(fragment);
                }
            }

            return true;
        }

        // Legacy bodies preserve raw bytes except for CR removal and LF expansion.
        [[nodiscard]] bool body(std::string_view text)
        {
            while (!text.empty()) {
                const std::size_t line = text.find_first_of("\r\n");
                const std::string_view segment = text.substr(0, line);
                if (!append({ segment })) {
                    return false;
                }

                if (line == std::string_view::npos) {
                    break;
                }

                if (text[line] == '\n') {
                    if (!append({ "<br>" })) {
                        return false;
                    }
                }

                text.remove_prefix(line + 1);
            }

            return true;
        }

        // Total bytes emitted or measured so far.
        [[nodiscard]] std::size_t size() const noexcept { return used; }

    private:
        std::size_t limit; // Per-file byte ceiling.
        std::string* output; // Borrowed during rendering and absent when only measuring.
        std::size_t used = 0; // Bytes emitted or measured so far.
    };

    // Match the legacy decimal anchor and minimum width of three in visible labels.
    [[nodiscard]] bool append_post(
        Projection& in_out_index, Projection& in_out_html, std::string_view name, const BoardPost& post)
    {
        char digits[std::numeric_limits<std::int32_t>::digits10 + 1];
        const std::to_chars_result converted = std::to_chars(digits, digits + sizeof(digits), post.message_number);
        if (converted.ec != std::errc { }) {
            return false;
        }

        const auto digit_count = static_cast<std::size_t>(converted.ptr - digits);
        const std::string_view number(digits, digit_count);
        constexpr std::string_view SPACES = "   ";
        const std::size_t pad_offset = std::min(number.size(), SPACES.size());
        const std::string_view padding = SPACES.substr(pad_offset);
        if (!in_out_index.append({ "<A HREF=\"", name, ".html#Message", number, "\">Message ", padding,
                number, ", ", post.heading, "</a><br>\n\r" })) {
            return false;
        }

        if (!in_out_html.append({ "<b><u><A NAME=\"Message", number, "\">Message ", padding,
                number, ", ", post.heading, "</A></u></b><BR>" })) {
            return false;
        }

        if (!in_out_html.body(post.body)) {
            return false;
        }

        return in_out_html.append({ "<br><br>" });
    }

    // Validates board and record against the catalog, then writes or measures both HTML documents.
    [[nodiscard]] Result<BoardExportSizes> project(const BoardDefinition& board,
        const BoardRecord& record, Projection& in_out_index, Projection& in_out_html)
    {
        const BoardDefinition* known = find_board(board.vnum);
        if (known == nullptr || known->title != board.title || known->short_name != board.short_name
            || known->capacity != board.capacity) {
            return Result<BoardExportSizes>::failure(CodecError::INVALID_RECORD);
        }

        if (!valid_board(record, board.capacity)) {
            return Result<BoardExportSizes>::failure(CodecError::INVALID_RECORD);
        }

        const auto append_header = [&](Projection& in_out_target) -> bool {
            return in_out_target.append({ "<HTML>\n\r<BODY>\n\r<head>\n\r<title>", board.title,
                "</title></head><br>\n\r" });
        };
        if (!append_header(in_out_index)) {
            return Result<BoardExportSizes>::failure(CodecError::INVALID_RECORD);
        }

        if (!append_header(in_out_html)) {
            return Result<BoardExportSizes>::failure(CodecError::INVALID_RECORD);
        }

        if (!in_out_html.append({ "<dt>", board.title, "</dt><br><hr><br>" })) {
            return Result<BoardExportSizes>::failure(CodecError::INVALID_RECORD);
        }

        for (const BoardPost& post : record.entries) {
            if (!append_post(in_out_index, in_out_html, board.short_name, post)) {
                return Result<BoardExportSizes>::failure(CodecError::INVALID_RECORD);
            }
        }

        const std::size_t index_bytes = in_out_index.size();
        const std::size_t html_bytes = in_out_html.size();
        return Result<BoardExportSizes>::success({ index_bytes, html_bytes });
    }
} // namespace

const std::array<BoardDefinition, 24>& board_catalog() noexcept
{
    return CATALOG;
}

const BoardDefinition* find_board(std::int32_t vnum) noexcept
{
    for (const BoardDefinition& board : CATALOG) {
        if (board.vnum == vnum) {
            return &board;
        }
    }

    return nullptr;
}

Result<BoardRecord> decode_legacy_board(
    std::string_view bytes, std::size_t capacity, DecodeIssues* out_issues)
{
    DecodeIssues local(0);
    DecodeIssues* target = out_issues;
    if (target == nullptr) {
        target = &local;
    }

    LegacyBoardReader reader(bytes, *target);
    return reader.read(capacity);
}

Result<BoardRecord> decode_board(std::string_view bytes, std::size_t capacity)
{
    if (!valid_capacity(capacity)) {
        return Result<BoardRecord>::failure(CodecError::INVALID_RECORD);
    }

    Result<BoardRecord> decoded = operational_json::decode<BoardRecord>(bytes, FIELDS, capacity);
    if (!decoded) {
        return decoded;
    }

    const BoardRecord& board = *decoded.value();
    if (!valid_board(board, capacity)) {
        return Result<BoardRecord>::failure(CodecError::INVALID_RECORD);
    }

    return decoded;
}

Result<std::string> encode_board(const BoardRecord& record, std::size_t max_bytes, std::size_t capacity)
{
    if (!valid_board(record, capacity)) {
        return Result<std::string>::failure(CodecError::INVALID_RECORD);
    }

    return operational_json::encode(record, FIELDS, max_bytes, capacity);
}

Result<std::size_t> measure_board(const BoardRecord& record, std::size_t max_bytes, std::size_t capacity)
{
    if (!valid_board(record, capacity)) {
        return Result<std::size_t>::failure(CodecError::INVALID_RECORD);
    }

    return operational_json::measure(record, FIELDS, max_bytes, capacity);
}

Result<BoardExports> render_board(const BoardDefinition& board, const BoardRecord& record,
    std::size_t max_bytes)
{
    BoardExports files;
    Projection index(max_bytes, &files.index);
    Projection html(max_bytes, &files.html);
    const Result<BoardExportSizes> written = project(board, record, index, html);
    if (!written) {
        const CodecError error = *written.error();
        return Result<BoardExports>::failure(error);
    }

    return Result<BoardExports>::success(std::move(files));
}

Result<BoardExportSizes> measure_board_exports(const BoardDefinition& board, const BoardRecord& record,
    std::size_t max_bytes)
{
    Projection index(max_bytes, nullptr);
    Projection html(max_bytes, nullptr);
    return project(board, record, index, html);
}
} // namespace rots::persistence_codec
