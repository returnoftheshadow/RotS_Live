#include "rots/persistence_codec/board_codec.h"
#include "rots/persistence_codec/operational_limits.h"
#include <cstdint>
#include <gtest/gtest.h>
#include <limits>
#include <string>
#include <string_view>

namespace rots::persistence_codec {
namespace {
    using namespace std::string_view_literals;

    // Two posts with gaps, decreasing times and unrelated slot and pointer bytes.
    constexpr std::string_view GENERAL = "\x02\0\0\0\x08\0\0\0"
                             "\xa1\x01\0\0\x02\0\0\0\xcd\xab\x34\x12\x11\0\0\0"
                             "\x64\0\0\0\x04\0\0\0\x0c\0\0\0"
                             "Two\0<raw>\n\r\xe9\r!\n\0"
                             "\x56\0\0\0\x05\0\0\0\x98\xba\xdc\xfe\x1f\0\0\0"
                             "\xff\xff\xff\xff\x0e\0\0\0\x01\0\0\0"
                             "Five & <more>\0\0"sv;
    constexpr std::string_view DOCUMENT = R"({"schema_version":1,"last_message":8,"entries":[)"
                              R"({"message_number":2,"posted_at":100,"heading_hex":"54776f","body_hex":"3c7261773e0a0de90d210a","level":17},)"
                              R"({"message_number":5,"posted_at":-1,"heading_hex":"466976652026203c6d6f72653e","body_hex":"","level":31}]})"sv;

    // Expects decode_legacy_board to reject GENERAL with one byte replaced at offset,
    // both with and without a diagnostics collector.
    void expect_bad_byte(std::size_t offset, char replacement, DecodeField field,
        std::size_t item, std::size_t field_offset)
    {
        SCOPED_TRACE(offset);
        std::string bytes(GENERAL);
        bytes.at(offset) = replacement;
        DecodeIssues issues;
        const Result<BoardRecord> decoded = decode_legacy_board(bytes, 500, &issues);
        ASSERT_FALSE(decoded);
        EXPECT_EQ(*decoded.error(), CodecError::INVALID_RECORD);
        EXPECT_TRUE(issues.positions.empty());
        ASSERT_FALSE(issues.details.empty());
        const DecodeIssue& first = issues.details.front();
        EXPECT_EQ(first.source.item, item);
        EXPECT_EQ(first.source.offset, field_offset);
        EXPECT_EQ(first.field, field);
        const Result<BoardRecord> silent = decode_legacy_board(bytes, 500);
        EXPECT_FALSE(silent);
    }

    // Pins MAX_EDITED_TEXT_BYTES as a literal, independently of the header.
    constexpr std::size_t LONGEST_EDITOR_TEXT = 8191;

    // Appends value to out_bytes as a little-endian 32-bit legacy word.
    void append_word(std::string& out_bytes, std::int32_t value)
    {
        auto bits = static_cast<std::uint32_t>(value);
        for (std::size_t index = 0; index < 4; ++index) {
            out_bytes.push_back(static_cast<char>(bits & 0xff));
            bits >>= 8;
        }
    }

    // Returns a one-post legacy board whose body holds length bytes, independently of the decoder.
    std::string single_post_board(std::size_t length)
    {
        std::string bytes;
        // Post count and last message number.
        append_word(bytes, 1);
        append_word(bytes, 1);
        // Slot, number, pointer, level, time, heading length and body length.
        const std::int32_t fields[] = { 0, 1, 0, 1, 0, 2, static_cast<std::int32_t>(length + 1) };
        for (const std::int32_t field : fields) {
            append_word(bytes, field);
        }
        bytes += "H"sv;
        bytes += '\0';
        bytes.append(length, 'b');
        bytes += '\0';
        return bytes;
    }
} // namespace

TEST(BoardCodec, MatchesAllLegacyBoardIdentitiesAndCapacities)
{
    constexpr BoardDefinition EXPECTED[] = {
        { 1112, "boa12", "Mobile board", 100 },
        { 1111, "boa11", "Object board", 100 },
        { 1110, "objects", "Zone assignment Board", 100 },
        { 1109, "zones", "Whitie mortal Board", 100 },
        { 1108, "mob", "Zone planning Board", 100 },
        { 1107, "shaping", "Creepy Bug Board", 100 },
        { 1106, "immort", "Immortal Board", 500 },
        { 1105, "dim", "Dim's Board", 100 },
        { 1104, "general", "News Board", 500 },
        { 1119, "boa13", "Uruk Board", 100 },
        { 1118, "boa14", "Flame Board", 100 },
        { 1117, "boa15", "New World board", 100 },
        { 1116, "boa16", "East board", 100 },
        { 1114, "boa17", "Bright ideas Board", 100 },
        { 1113, "boa18", "Prami Help Board", 100 },
        { 1127, "lightic", "Light Races IC Board", 100 },
        { 1128, "darkic", "Evil Races IC Board", 100 },
        { 1129, "seether", "Seether's Board", 100 },
        { 1130, "orcboard", "Orcish bulletin board", 100 },
        { 1131, "cheaters", "Cheater board", 100 },
        { 1132, "magiboard", "Magus bulletin board", 100 },
        { 1133, "magiic", "Magus IC bulletin board", 100 },
        { 1134, "coders", "Loman/Fingolfin Code Board", 100 },
        { 1135, "Alkar", "Alkar's board", 100 },
    };
    const std::array<BoardDefinition, 24>& catalog = board_catalog();
    ASSERT_EQ(catalog.size(), std::size(EXPECTED));
    for (std::size_t index = 0; index < catalog.size(); ++index) {
        SCOPED_TRACE(index);
        const BoardDefinition* found = find_board(EXPECTED[index].vnum);
        EXPECT_EQ(found, &catalog[index]);
        EXPECT_EQ(catalog[index].vnum, EXPECTED[index].vnum);
        EXPECT_EQ(catalog[index].short_name, EXPECTED[index].short_name);
        EXPECT_EQ(catalog[index].title, EXPECTED[index].title);
        EXPECT_EQ(catalog[index].capacity, EXPECTED[index].capacity);
    }
    EXPECT_EQ(find_board(1115), nullptr);
    EXPECT_EQ(find_board(0), nullptr);
}

TEST(BoardCodec, PreservesDisplayOrderGapsAndCounter)
{
    for (const unsigned int ignored : { 8u, 16u, 52u, 60u }) {
        std::string bytes(GENERAL);
        bytes.replace(ignored, 4, 4, '\xff');
        DecodeIssues issues;
        const Result<BoardRecord> decoded = decode_legacy_board(bytes, 500, &issues);
        ASSERT_TRUE(decoded);
        ASSERT_EQ(issues.positions.size(), 2u);
        EXPECT_EQ(issues.positions[0].item, 1u);
        EXPECT_EQ(issues.positions[0].offset, 8u);
        EXPECT_EQ(issues.positions[1].item, 2u);
        EXPECT_EQ(issues.positions[1].offset, 52u);
        const BoardRecord& board = *decoded.value();
        ASSERT_EQ(board.entries.size(), 2u);
        EXPECT_EQ(board.last_message, 8);
        EXPECT_EQ(board.entries[0].message_number, 2);
        EXPECT_EQ(board.entries[0].posted_at, 100);
        EXPECT_EQ(board.entries[0].level, 17);
        EXPECT_EQ(board.entries[0].body, "<raw>\n\r\xe9\r!\n");
        EXPECT_EQ(board.entries[1].message_number, 5);
        EXPECT_EQ(board.entries[1].level, 31);
        EXPECT_EQ(board.entries[1].posted_at, -1);
        EXPECT_EQ(board.entries[1].heading, "Five & <more>");
        EXPECT_TRUE(board.entries[1].body.empty());
        const Result<std::string> encoded = encode_board(board, DOCUMENT.size(), 500);
        ASSERT_TRUE(encoded);
        EXPECT_EQ(*encoded.value(), DOCUMENT);
        const Result<std::size_t> measured = measure_board(board, DOCUMENT.size(), 500);
        ASSERT_TRUE(measured);
        EXPECT_EQ(*measured.value(), DOCUMENT.size());
        const std::size_t short_limit = DOCUMENT.size() - 1;
        const Result<std::string> too_short_encoded = encode_board(board, short_limit, 500);
        EXPECT_FALSE(too_short_encoded);
        const Result<std::size_t> too_short_measured = measure_board(board, short_limit, 500);
        EXPECT_FALSE(too_short_measured);
    }
}

TEST(BoardCodec, RefusesEveryTruncationAndTrailingBytes)
{
    for (std::size_t length = 0; length < GENERAL.size(); ++length) {
        SCOPED_TRACE(length);
        DecodeIssues issues;
        const std::string_view truncated = GENERAL.substr(0, length);
        const Result<BoardRecord> decoded = decode_legacy_board(truncated, 500, &issues);
        ASSERT_FALSE(decoded);
        EXPECT_EQ(*decoded.error(), CodecError::MALFORMED);
        EXPECT_FALSE(issues.complete);
        EXPECT_TRUE(issues.positions.empty());
        ASSERT_EQ(issues.details.size(), 1u);
        EXPECT_EQ(issues.details.front().reason, DecodeReason::TRUNCATED);
    }

    const std::string with_extra = std::string(GENERAL) + "x";
    const Result<BoardRecord> extra = decode_legacy_board(with_extra, 500);
    ASSERT_FALSE(extra);
    EXPECT_EQ(*extra.error(), CodecError::MALFORMED);
}

TEST(BoardCodec, RejectsInvalidNumbersAndUnrepresentableTexts)
{
    expect_bad_byte(12, 0, DecodeField::BOARD_NUMBER, 1, 12);
    expect_bad_byte(56, 2, DecodeField::BOARD_NUMBER, 2, 56);
    expect_bad_byte(4, 4, DecodeField::BOARD_NUMBER, 2, 56);
    expect_bad_byte(28, 0, DecodeField::BOARD_HEADING, 1, 28);
    expect_bad_byte(35, '\x7f', DecodeField::BOARD_BODY, 1, 32);
    expect_bad_byte(31, '\xff', DecodeField::BOARD_HEADING, 1, 28);
    expect_bad_byte(37, 0, DecodeField::BOARD_HEADING, 1, 36);
    expect_bad_byte(39, '!', DecodeField::BOARD_HEADING, 1, 36);
    expect_bad_byte(47, 0, DecodeField::BOARD_BODY, 1, 40);
    expect_bad_byte(94, '!', DecodeField::BOARD_BODY, 2, 94);
    EXPECT_FALSE(decode_legacy_board("\0\0\0\0\xff\xff\xff\xff"sv, 500));
    EXPECT_FALSE(decode_legacy_board("\xff\xff\xff\xff\0\0\0\0"sv, 500));
    EXPECT_FALSE(decode_legacy_board("\xf5\x01\0\0\0\0\0\0"sv, 500));
    std::string duplicate(DOCUMENT);
    const std::size_t number_position = duplicate.find("number\":5");
    duplicate.replace(number_position, 9, "number\":2");
    const Result<BoardRecord> duplicate_decoded = decode_board(duplicate, 500);
    EXPECT_FALSE(duplicate_decoded);
}

TEST(BoardCodec, DecodesAnAbandonedDraftAsAnEmptyBody)
{
    // Zero the second post's body length and drop its terminator.
    std::string last_draft(GENERAL);
    last_draft[76] = '\0';
    last_draft.pop_back();
    // Zero the first post's body length and drop its 12 body bytes.
    std::string first_draft(GENERAL);
    first_draft[32] = '\0';
    first_draft.erase(40, 12);
    for (const std::string& bytes : { last_draft, first_draft }) {
        SCOPED_TRACE(bytes.size());
        DecodeIssues issues(0);
        const Result<BoardRecord> decoded = decode_legacy_board(bytes, 500, &issues);
        ASSERT_TRUE(decoded);
        EXPECT_EQ(issues.observed, 0u);
        ASSERT_EQ(issues.drafts.size(), 1u);
        ASSERT_EQ(issues.positions.size(), 2u);
        if (bytes == first_draft) {
            EXPECT_EQ(issues.drafts.front().post, 1u);
            EXPECT_EQ(issues.drafts.front().message_number, 2);
            EXPECT_EQ(issues.positions[1].offset, 40u);
        } else {
            EXPECT_EQ(issues.drafts.front().post, 2u);
            EXPECT_EQ(issues.drafts.front().message_number, 5);
            EXPECT_EQ(issues.positions[1].offset, 52u);
        }

        const BoardRecord& board = *decoded.value();
        ASSERT_EQ(board.entries.size(), 2u);
        EXPECT_EQ(board.entries[0].heading, "Two");
        EXPECT_EQ(board.entries[1].heading, "Five & <more>");
        EXPECT_TRUE(board.entries[1].body.empty());
        EXPECT_TRUE(encode_board(board, MAX_JSON_BYTES, 500));
    }

    const Result<BoardRecord> last = decode_legacy_board(last_draft, 500);
    ASSERT_TRUE(last);
    const BoardRecord& last_board = *last.value();
    const Result<std::string> encoded = encode_board(last_board, MAX_JSON_BYTES, 500);
    ASSERT_TRUE(encoded);
    EXPECT_EQ(*encoded.value(), DOCUMENT);
    const Result<BoardRecord> first = decode_legacy_board(first_draft, 500);
    ASSERT_TRUE(first);
    EXPECT_TRUE(first.value()->entries[0].body.empty());
}

TEST(BoardCodec, RefusesTrailingDraftBytesAndNegativeBodyLengths)
{
    std::string bytes(GENERAL);
    constexpr std::size_t SECOND_BODY_LENGTH = 76;
    bytes[SECOND_BODY_LENGTH] = '\0';
    DecodeIssues trailing_issues;
    const Result<BoardRecord> trailing = decode_legacy_board(bytes, 500, &trailing_issues);
    ASSERT_FALSE(trailing);
    EXPECT_EQ(*trailing.error(), CodecError::MALFORMED);
    EXPECT_TRUE(trailing_issues.drafts.empty());

    bytes.pop_back();
    bytes.replace(SECOND_BODY_LENGTH, 4, 4, '\xff');
    DecodeIssues issues;
    const Result<BoardRecord> negative = decode_legacy_board(bytes, 500, &issues);
    ASSERT_FALSE(negative);
    EXPECT_EQ(*negative.error(), CodecError::INVALID_RECORD);
    ASSERT_EQ(issues.details.size(), 1u);
    EXPECT_EQ(issues.details.front().field, DecodeField::BOARD_BODY);
    EXPECT_EQ(issues.details.front().source.offset, SECOND_BODY_LENGTH);
    EXPECT_EQ(issues.details.front().reason, DecodeReason::INVALID_VALUE);
}

TEST(BoardCodec, AcceptsLegacyBodiesUpToTheEditorsLongestText)
{
    const std::string longest_board = single_post_board(LONGEST_EDITOR_TEXT);
    const Result<BoardRecord> accepted = decode_legacy_board(longest_board, 100);
    ASSERT_TRUE(accepted);
    const BoardRecord& accepted_board = *accepted.value();
    ASSERT_EQ(accepted_board.entries.size(), 1u);
    EXPECT_EQ(accepted_board.entries.front().body, std::string(LONGEST_EDITOR_TEXT, 'b'));
    const Result<std::string> encoded = encode_board(accepted_board, MAX_JSON_BYTES, 100);
    EXPECT_TRUE(encoded);

    DecodeIssues issues;
    const std::string oversized_board = single_post_board(LONGEST_EDITOR_TEXT + 1);
    const Result<BoardRecord> refused = decode_legacy_board(oversized_board, 100, &issues);
    ASSERT_FALSE(refused);
    EXPECT_EQ(*refused.error(), CodecError::INVALID_RECORD);
    ASSERT_EQ(issues.details.size(), 1u);
    EXPECT_EQ(issues.details.front().field, DecodeField::BOARD_BODY);
    EXPECT_EQ(issues.details.front().reason, DecodeReason::LIMIT);
    EXPECT_EQ(issues.details.front().source.offset, 32u) << "body length word of the only post";
}

TEST(BoardCodec, BoundsPostCountsAndFieldBytesInBothDirections)
{
    for (const std::size_t capacity : { 100u, 500u }) {
        BoardRecord board;
        board.last_message = std::numeric_limits<std::int32_t>::max();
        for (std::size_t index = 0; index < capacity; ++index) {
            const auto number = static_cast<std::int32_t>(capacity - index);
            board.entries.push_back({ number, 0, "", "", 0 });
        }

        persistence_dto::BoardPost& first = board.entries.front();
        first.heading.assign(512, 'h');
        first.body.assign(MAX_BOARD_BODY_BYTES, '\n');
        const Result<std::string> encoded = encode_board(board, MAX_JSON_BYTES, capacity);
        ASSERT_TRUE(encoded);
        const Result<BoardRecord> loaded = decode_board(*encoded.value(), capacity);
        ASSERT_TRUE(loaded);
        ASSERT_EQ(loaded.value()->entries.size(), capacity);
        EXPECT_EQ(loaded.value()->last_message, board.last_message);
        EXPECT_EQ(loaded.value()->entries.front().message_number, static_cast<std::int32_t>(capacity));
        first.heading += 'x';
        EXPECT_FALSE(encode_board(board, MAX_JSON_BYTES, capacity));
        first.heading.pop_back();
        first.body += 'x';
        EXPECT_FALSE(measure_board(board, MAX_JSON_BYTES, capacity));
        first.body.pop_back();
        board.entries.push_back({ board.last_message, 0, "", "", 0 });
        EXPECT_FALSE(encode_board(board, MAX_JSON_BYTES, capacity));
        EXPECT_FALSE(measure_board(board, MAX_JSON_BYTES, capacity));
    }
}

TEST(BoardExport, ExpandsEveryNewlineInTheLongestHistoricalPostWithinTheExactBudget)
{
    const BoardDefinition* general = find_board(1104);
    ASSERT_NE(general, nullptr);
    BoardRecord board;
    board.last_message = 1;
    board.entries.push_back({ 1, 0, "H", std::string(LONGEST_EDITOR_TEXT, '\n'), 0 });
    std::string expected = "<HTML>\n\r<BODY>\n\r<head>\n\r<title>News Board</title></head><br>\n\r"
                           "<dt>News Board</dt><br><hr><br>"
                           "<b><u><A NAME=\"Message1\">Message   1, H</A></u></b><BR>";
    for (std::size_t line = 0; line < LONGEST_EDITOR_TEXT; ++line) {
        expected += "<br>";
    }
    expected += "<br><br>";

    const std::size_t expected_size = expected.size();
    const Result<BoardExportSizes> sizes = measure_board_exports(*general, board, expected_size);
    ASSERT_TRUE(sizes);
    EXPECT_EQ(sizes.value()->html, expected_size);
    const Result<BoardExports> rendered = render_board(*general, board, expected_size);
    ASSERT_TRUE(rendered);
    EXPECT_EQ(rendered.value()->html, expected);
    const std::size_t short_limit = expected_size - 1;
    const Result<BoardExportSizes> too_short_sizes = measure_board_exports(*general, board, short_limit);
    EXPECT_FALSE(too_short_sizes);
    const Result<BoardExports> too_short_rendered = render_board(*general, board, short_limit);
    EXPECT_FALSE(too_short_rendered);
}

TEST(BoardExport, ReplacesBothDocumentsWhenLastPostIsRemoved)
{
    const BoardDefinition* general = find_board(1104);
    ASSERT_NE(general, nullptr);
    const Result<BoardRecord> decoded = decode_board(DOCUMENT, general->capacity);
    ASSERT_TRUE(decoded);
    const BoardRecord& board = *decoded.value();
    const Result<BoardExports> rendered = render_board(*general, board, MAX_JSON_BYTES);
    ASSERT_TRUE(rendered);
    const BoardExports& files = *rendered.value();
    EXPECT_EQ(files.index, "<HTML>\n\r<BODY>\n\r<head>\n\r<title>News Board</title></head><br>\n\r"
                           "<A HREF=\"general.html#Message2\">Message   2, Two</a><br>\n\r"
                           "<A HREF=\"general.html#Message5\">Message   5, Five & <more></a><br>\n\r");
    EXPECT_EQ(files.html, "<HTML>\n\r<BODY>\n\r<head>\n\r<title>News Board</title></head><br>\n\r"
                          "<dt>News Board</dt><br><hr><br>"
                          "<b><u><A NAME=\"Message2\">Message   2, Two</A></u></b><BR>"
                          "<raw><br>\xe9!<br><br><br>"
                          "<b><u><A NAME=\"Message5\">Message   5, Five & <more></A></u></b><BR><br><br>");
    const std::size_t html_size = files.html.size();
    const Result<BoardExportSizes> sizes = measure_board_exports(*general, board, html_size);
    ASSERT_TRUE(sizes);
    EXPECT_EQ(sizes.value()->index, files.index.size());
    EXPECT_EQ(sizes.value()->html, html_size);
    const std::size_t short_limit = html_size - 1;
    const Result<BoardExports> too_short_rendered = render_board(*general, board, short_limit);
    EXPECT_FALSE(too_short_rendered);
    const Result<BoardExportSizes> too_short_sizes = measure_board_exports(*general, board, short_limit);
    EXPECT_FALSE(too_short_sizes);

    const Result<BoardRecord> cleared = decode_legacy_board("\0\0\0\0\x08\0\0\0"sv, general->capacity);
    ASSERT_TRUE(cleared);
    const BoardRecord& cleared_board = *cleared.value();
    const Result<std::string> canonical = encode_board(cleared_board, MAX_JSON_BYTES, general->capacity);
    ASSERT_TRUE(canonical);
    EXPECT_EQ(*canonical.value(), R"({"schema_version":1,"last_message":8,"entries":[]})");
    const Result<BoardExports> empty = render_board(*general, cleared_board, MAX_JSON_BYTES);
    ASSERT_TRUE(empty);
    EXPECT_EQ(empty.value()->index, "<HTML>\n\r<BODY>\n\r<head>\n\r<title>News Board</title></head><br>\n\r");
    EXPECT_EQ(empty.value()->html, "<HTML>\n\r<BODY>\n\r<head>\n\r<title>News Board</title></head><br>\n\r<dt>News Board</dt><br><hr><br>");
}

TEST(BoardExport, RequiresCaseSensitiveCatalogMetadataAndCompletePosts)
{
    const BoardDefinition* alkar = find_board(1135);
    ASSERT_NE(alkar, nullptr);
    BoardRecord board;
    board.last_message = 1234;
    board.entries.push_back({ 1234, 5, "", "", 0 });
    const Result<BoardExports> files = render_board(*alkar, board, MAX_JSON_BYTES);
    ASSERT_TRUE(files);
    const std::string& index_html = files.value()->index;
    const std::size_t link_position = index_html.find("Alkar.html#Message1234\">Message 1234, ");
    EXPECT_NE(link_position, std::string::npos);
    BoardDefinition mismatched = *alkar;
    mismatched.short_name = "alkar";
    EXPECT_FALSE(render_board(mismatched, board, MAX_JSON_BYTES));
    board.entries.front().body.assign("a\0b", 3);
    EXPECT_FALSE(render_board(*alkar, board, MAX_JSON_BYTES));
}
} // namespace rots::persistence_codec
