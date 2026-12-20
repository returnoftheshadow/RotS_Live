#include "rots/persistence_codec/mail_codec.h"
#include <algorithm>
#include <cstdint>
#include <gtest/gtest.h>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace rots::persistence_codec {
namespace {

    // Write little-endian fields into a synthetic Jammy snapshot, independently of the decoder.
    void put_word(std::string& out_bytes, std::size_t offset, std::int32_t value)
    {
        auto bits = static_cast<std::uint32_t>(value);
        for (std::size_t index = 0; index < 4; ++index) {
            out_bytes[offset + index] = static_cast<char>(bits & 0xff);
            bits >>= 8;
        }
    }

    // Fill the fixed slots in a single 100-byte header. Keep nonzero padding after each NUL.
    std::string header(std::string_view body, std::int32_t time = 10, std::string_view recipient = "Bob", std::int32_t link = -2)
    {
        std::string block(100, '?');
        put_word(block, 0, -1);
        put_word(block, 4, link);
        block.replace(8, 4, "Ada\0", 4);
        block.replace(24, recipient.size(), recipient);
        block[24 + recipient.size()] = '\0';
        put_word(block, 40, time);
        block.replace(44, body.size(), body);
        block[44 + body.size()] = '\0';
        return block;
    }

    std::string continuation(std::string_view body, std::int32_t next = -2)
    {
        std::string block(100, '?');
        put_word(block, 0, next);
        block.replace(4, body.size(), body);
        block[4 + body.size()] = '\0';
        return block;
    }

    // Pins MAX_EDITED_TEXT_BYTES as a literal, independently of the header.
    constexpr std::size_t LONGEST_EDITOR_TEXT = 8191;

    // Header points to the first continuation, with each subsequent block adjacent.
    std::string chain(std::string_view body)
    {
        const auto first = body.substr(0, 55);
        std::string bytes = header(first);
        body.remove_prefix(first.size());
        std::size_t link = 4;
        while (!body.empty()) {
            const auto offset = bytes.size();
            put_word(bytes, link, static_cast<std::int32_t>(offset));
            link = offset;
            const auto chunk = body.substr(0, 95);
            bytes += continuation(chunk);
            body.remove_prefix(chunk.size());
        }
        return bytes;
    }

    void expect_invalid(std::string_view bytes, DecodeField field, DecodeReason reason, std::optional<std::size_t> owner, std::optional<std::size_t> block, CodecError category = CodecError::INVALID_RECORD)
    {
        DecodeIssues issues;
        const auto result = decode_legacy_mail(bytes, &issues);
        ASSERT_EQ(result.value(), nullptr);
        ASSERT_NE(result.error(), nullptr);
        EXPECT_EQ(*result.error(), category);
        EXPECT_TRUE(issues.positions.empty());
        ASSERT_FALSE(issues.details.empty());
        const auto& failure = issues.details.front();
        EXPECT_EQ(failure.source.offset, owner);
        EXPECT_EQ(failure.source.block, block);
        EXPECT_EQ(failure.field, field);
        EXPECT_EQ(failure.reason, reason);
        const auto silent = decode_legacy_mail(bytes);
        ASSERT_NE(silent.error(), nullptr);
        EXPECT_EQ(*silent.error(), category);
    }

    TEST(MailCodec, ReassemblesEachOwnedBlockExactlyOnce)
    {
        const std::size_t lengths[] = { 1, 55, 56, 150, 151, 4000, LONGEST_EDITOR_TEXT };
        for (const auto length : lengths) {
            SCOPED_TRACE(length);
            std::string body(length, 'A');
            for (std::size_t index = 0; index < length; ++index) {
                body[index] = static_cast<char>('a' + index % 26);
            }
            body.back() = '\xff';
            const auto result = decode_legacy_mail(chain(body));
            const auto* groups = result.value();
            ASSERT_NE(groups, nullptr);
            ASSERT_EQ(groups->size(), 1u);
            const auto& entries = groups->front().second.entries;
            ASSERT_EQ(entries.size(), 1u);
            EXPECT_EQ(entries.front().body, body);
            EXPECT_EQ(entries.front().sender_name, "Ada");
            EXPECT_FALSE(entries.front().sender);
            EXPECT_FALSE(entries.front().recipient);
        }
        expect_invalid(header(""), DecodeField::MAIL_BODY, DecodeReason::INVALID_VALUE, 0, 0);
        // The header holds 55 bytes and each continuation 95, so the 86th continuation overflows.
        const std::string over_limit_body(LONGEST_EDITOR_TEXT + 1, 'a');
        const auto over_limit_letter = chain(over_limit_body);
        expect_invalid(over_limit_letter, DecodeField::MAIL_BODY, DecodeReason::LIMIT, 0, 8600);
    }

    TEST(MailCodec, KeepsHeaderOrderOnlyOnTies)
    {
        const auto deleted = continuation("UNREAD_MARKER", -3);
        const auto older = header("B", -5, "Bob", 0);
        const auto newer = header("C", 30, "bOB");
        const auto other = header("E", 0, "Eve");
        const auto bytes = continuation("!") + newer + other + older + deleted;
        DecodeIssues issues;
        const auto result = decode_legacy_mail(bytes, &issues);
        const auto* groups = result.value();
        ASSERT_NE(groups, nullptr);
        ASSERT_EQ(groups->size(), 2u);
        EXPECT_EQ(groups->front().first, "bob");
        EXPECT_EQ(groups->back().first, "eve");
        ASSERT_EQ(groups->back().second.entries.size(), 1u);
        EXPECT_EQ(groups->back().second.entries.front().body, "E");
        const auto& bob = groups->front().second;
        ASSERT_EQ(bob.entries.size(), 2u);
        EXPECT_EQ(bob.entries[0].body, "B!");
        EXPECT_EQ(bob.entries[0].sent_at, -5);
        EXPECT_EQ(bob.entries[0].recipient_name, "Bob");
        EXPECT_EQ(bob.entries[1].body, "C");
        EXPECT_EQ(bob.entries[1].recipient_name, "bOB");
        ASSERT_EQ(issues.positions.size(), 3u);
        EXPECT_EQ(issues.positions[0].offset, 300u);
        EXPECT_EQ(issues.positions[1].offset, 100u);
        EXPECT_EQ(issues.positions[2].offset, 200u);
        EXPECT_TRUE(issues.complete);
        EXPECT_EQ(issues.observed, 0u);
        const auto tied = decode_legacy_mail(header("C") + header("B"));
        ASSERT_NE(tied.value(), nullptr);
        ASSERT_EQ(tied.value()->size(), 1u);
        const auto& entries = tied.value()->front().second.entries;
        ASSERT_EQ(entries.size(), 2u);
        EXPECT_EQ(entries[0].body, "C");
        EXPECT_EQ(entries[1].body, "B");
        const auto empty = decode_legacy_mail(deleted + deleted);
        ASSERT_NE(empty.value(), nullptr);
        EXPECT_TRUE(empty.value()->empty());
        ASSERT_TRUE(decode_legacy_mail(""));
    }

    TEST(MailCodec, RejectsUnsafeLinksWithOriginalByteOffsets)
    {
        constexpr auto LINK = DecodeField::MAIL_LINK;
        constexpr auto INVALID = DecodeReason::INVALID_VALUE;
        const auto first = header("A", 1, "Bob", 100);
        expect_invalid(first, LINK, INVALID, 0, 0);
        expect_invalid(header("A", 1, "Bob", 101) + continuation("b"), LINK, INVALID, 0, 0);
        expect_invalid(header("A", 1, "Bob", -4), LINK, INVALID, 0, 0);
        expect_invalid(first + continuation("B", 100), LINK, DecodeReason::MAIL_OWNED, 0, 100);
        expect_invalid(first + continuation("B", 200) + continuation("C", 100), LINK, DecodeReason::MAIL_OWNED, 0, 100);
        expect_invalid(first + continuation("B") + first, LINK, DecodeReason::MAIL_OWNED, 200, 100);
        expect_invalid(first + header("B"), LINK, INVALID, 0, 100);
        expect_invalid(first + continuation("B", -3), LINK, INVALID, 0, 100);
        expect_invalid(first + continuation("B", 9999), LINK, INVALID, 0, 100);
        expect_invalid(continuation("orphan"), DecodeField::MAIL_BLOCK, DecodeReason::MAIL_ORPHAN, { }, 0);
        expect_invalid(header("A") + "x", DecodeField::FILE_SIZE, DecodeReason::TRUNCATED, { }, 100, CodecError::MALFORMED);
        DecodeIssues issues(0);
        EXPECT_FALSE(decode_legacy_mail(first, &issues));
        EXPECT_EQ(issues.observed, 1u);
        EXPECT_TRUE(issues.details.empty());
        EXPECT_FALSE(issues.complete);
    }

    // A deleted then last marker written big-endian, as an older host wrote it.
    std::string big_endian_relic()
    {
        std::string block(100, '?');
        block.replace(0, 8, "\xff\xff\xff\xfd\xff\xff\xff\xfe", 8);
        return block;
    }

    TEST(MailCodec, SkipsUnlinkedUnknownBlocksAsTheBootScanDoes)
    {
        const auto relic = big_endian_relic();
        const auto bytes = relic + header("A") + continuation("unknown", -4);
        DecodeIssues issues;
        const auto result = decode_legacy_mail(bytes, &issues);
        const auto* groups = result.value();
        ASSERT_NE(groups, nullptr);
        ASSERT_EQ(groups->size(), 1u);
        ASSERT_EQ(groups->front().second.entries.size(), 1u);
        EXPECT_EQ(groups->front().second.entries.front().body, "A");
        EXPECT_EQ(issues.observed, 0u);
        EXPECT_TRUE(issues.complete);
        ASSERT_EQ(issues.positions.size(), 1u);
        EXPECT_EQ(issues.positions.front().offset, 100u);
        const std::vector<std::size_t> expected { 0, 200 };
        EXPECT_EQ(issues.ignored_blocks, expected);
        ASSERT_TRUE(decode_legacy_mail(relic));
    }

    TEST(MailCodec, RefusesAnyLinkToAnUnknownBlock)
    {
        constexpr auto LINK = DecodeField::MAIL_LINK;
        constexpr auto INVALID = DecodeReason::INVALID_VALUE;
        const auto relic = big_endian_relic();
        expect_invalid(header("A", 1, "Bob", 100) + relic, LINK, INVALID, 0, 100);
        expect_invalid(header("A", 1, "Bob", 100) + continuation("B", 200) + relic, LINK, INVALID, 0, 200);
        expect_invalid(relic + header("A", 1, "Bob", 0), LINK, INVALID, 100, 0);
        DecodeIssues issues;
        EXPECT_FALSE(decode_legacy_mail(continuation("orphan") + relic, &issues));
        ASSERT_EQ(issues.details.size(), 1u);
        EXPECT_EQ(issues.details.front().reason, DecodeReason::MAIL_ORPHAN);
    }

    TEST(MailCodec, RequiresNamesAndTerminatorsInEveryLiveBlock)
    {
        constexpr auto INVALID = DecodeReason::INVALID_VALUE;
        std::string bytes = header("a");
        bytes.replace(8, 16, 16, 'a');
        expect_invalid(bytes, DecodeField::MAIL_SENDER, DecodeReason::TRUNCATED, 0, 0);
        bytes = header("a");
        bytes.replace(24, 16, 16, 'a');
        expect_invalid(bytes, DecodeField::MAIL_RECIPIENT, DecodeReason::TRUNCATED, 0, 0);
        expect_invalid(header("a", 1, ""), DecodeField::MAIL_RECIPIENT, INVALID, 0, 0);
        expect_invalid(header("a", 1, "\xff"), DecodeField::MAIL_RECIPIENT, INVALID, 0, 0);
        bytes = header("a");
        bytes.replace(44, 56, 56, 'a');
        expect_invalid(bytes, DecodeField::MAIL_BODY, DecodeReason::TRUNCATED, 0, 0);
        bytes = header("a", 1, "Bob", 100) + continuation("b");
        bytes.replace(104, 96, 96, 'a');
        expect_invalid(bytes, DecodeField::MAIL_BODY, DecodeReason::TRUNCATED, 0, 100);
        EXPECT_FALSE(folded_name(std::string_view("A\0B", 3)));
        EXPECT_FALSE(folded_name("1234567890abcdef"));
        const auto folded = folded_name("Az-0123456789aB");
        ASSERT_NE(folded.value(), nullptr);
        EXPECT_EQ(*folded.value(), "az-0123456789ab");
    }

    // Build the expected JSON from independently supplied body bytes in hex.
    std::string letter_json(std::string_view hex, int time)
    {
        std::string result = R"({"sender_name_hex":"416461","recipient_name_hex":"426f62","sent_at":)";
        result += std::to_string(time);
        result += R"(,"body_hex":")";
        result += hex;
        result += R"("})";
        return result;
    }

    TEST(MailCodec, RoundTripsTheLongestHistoricalLetterAndRefusesOneMoreByte)
    {
        // The byte 0x77 keeps the independent hex expectation simple.
        const std::string body(LONGEST_EDITOR_TEXT, 'w');
        const auto legacy = chain(body);
        const auto imported = decode_legacy_mail(legacy);
        ASSERT_TRUE(imported);
        ASSERT_EQ(imported.value()->size(), 1u);
        auto records = imported.value()->front().second;
        ASSERT_EQ(records.entries.size(), 1u);

        const std::string prefix = R"({"schema_version":1,"entries":[)";
        const std::string hex(2 * LONGEST_EDITOR_TEXT, '7');
        const auto expected = prefix + letter_json(hex, 10) + "]}";
        const auto size = measure_mailbox(records, expected.size());
        ASSERT_TRUE(size);
        EXPECT_EQ(*size.value(), expected.size());
        const auto encoded = encode_mailbox(records, expected.size());
        ASSERT_TRUE(encoded);
        EXPECT_EQ(*encoded.value(), expected);
        const auto decoded = decode_mailbox(*encoded.value());
        ASSERT_TRUE(decoded);
        ASSERT_EQ(decoded.value()->entries.size(), 1u);
        EXPECT_EQ(decoded.value()->entries.front().body, body);

        // Allow enough output space so only the field limit can reject this letter.
        records.entries.front().body += 'w';
        const auto oversized = prefix + letter_json(hex + "77", 10) + "]}";
        EXPECT_FALSE(measure_mailbox(records, oversized.size()));
        EXPECT_FALSE(encode_mailbox(records, oversized.size()));
        const auto refused = decode_mailbox(oversized);
        ASSERT_FALSE(refused);
        EXPECT_EQ(*refused.error(), CodecError::INVALID_RECORD);
    }

    TEST(MailCodec, ImportsReadsAndWritesStableChronologicalOrderWithoutMutatingTheCaller)
    {
        const auto legacy = header("A", 30) + header("B", 10) + header("C", 20) + header("D", 20) + header("A", 30);
        const auto imported = decode_legacy_mail(legacy);
        ASSERT_NE(imported.value(), nullptr);
        ASSERT_EQ(imported.value()->size(), 1u);
        const auto alpha = letter_json("41", 30);
        const auto bravo = letter_json("42", 10);
        const auto charlie = letter_json("43", 20);
        const auto delta = letter_json("44", 20);
        const std::string prefix = R"({"schema_version":1,"entries":[)";
        const auto unsorted = prefix + alpha + "," + bravo + "," + charlie + "," + delta + "," + alpha + "]}";
        const auto sorted = prefix + bravo + "," + charlie + "," + delta + "," + alpha + "," + alpha + "]}";
        const auto read = decode_mailbox(unsorted);
        ASSERT_NE(read.value(), nullptr);
        const auto& records = *read.value();
        ASSERT_EQ(records.entries.size(), 5u);
        const auto& group = imported.value()->front().second;
        ASSERT_EQ(group.entries.size(), 5u);
        constexpr std::string_view ORDER = "BCDAA";
        for (std::size_t index = 0; index < ORDER.size(); ++index) {
            const std::string expected(1, ORDER[index]);
            EXPECT_EQ(records.entries[index].body, expected);
            EXPECT_EQ(group.entries[index].body, expected);
        }
        MailRecords changed = records;
        changed.entries.push_back({ { }, { }, "Ada", "Bob", 1, "F" });
        changed.entries.push_back({ { }, { }, "Ada", "Bob", 30, "G" });
        const auto expected = prefix + letter_json("46", 1) + "," + sorted.substr(prefix.size(), sorted.size() - prefix.size() - 2) + "," + letter_json("47", 30) + "]}";
        const auto length = measure_mailbox(changed, expected.size());
        ASSERT_NE(length.value(), nullptr);
        EXPECT_EQ(*length.value(), expected.size());
        for (int repeat = 0; repeat < 2; ++repeat) {
            const auto output = encode_mailbox(changed, expected.size());
            ASSERT_NE(output.value(), nullptr);
            EXPECT_EQ(*output.value(), expected);
        }
        EXPECT_EQ(changed.entries.front().body, "B");
        EXPECT_EQ(changed.entries[5].body, "F");
        EXPECT_FALSE(encode_mailbox(changed, expected.size() - 1));
    }

    TEST(MailCodec, CountsIndependentFieldErrorsDespiteDiagnosticTruncation)
    {
        const auto bytes = header("") + header("valid") + header("", 0, "");
        DecodeIssues issues(2);
        EXPECT_FALSE(decode_legacy_mail(bytes, &issues));
        EXPECT_TRUE(issues.complete);
        EXPECT_TRUE(issues.positions.empty());
        EXPECT_EQ(issues.observed, 3u);
        ASSERT_EQ(issues.details.size(), 2u);
        EXPECT_EQ(issues.details.front().field, DecodeField::MAIL_BODY);
        EXPECT_EQ(issues.details.front().source.offset, 0u);
        EXPECT_EQ(issues.details.back().field, DecodeField::MAIL_RECIPIENT);
        EXPECT_EQ(issues.details.back().source.offset, 200u);
    }

    TEST(MailCodec, BoundsDistinctRecipientsAndLettersBeforeCollectingOutput)
    {
        std::string groups;
        for (int index = 0; index < 1024; ++index) {
            const auto name = std::to_string(index);
            groups += header("A", 1, name);
        }
        groups += header("B", 1, "0");
        ASSERT_TRUE(decode_legacy_mail(groups));
        groups += header("C", 1, "bob");
        expect_invalid(groups, DecodeField::MAIL_GROUP, DecodeReason::LIMIT, 102500, 102500);
        std::string letters;
        const auto letter = header("A");
        letters.reserve(3276900);
        for (int index = 0; index < 32768; ++index) {
            letters += letter;
        }
        ASSERT_TRUE(decode_legacy_mail(letters));
        letters += letter;
        expect_invalid(letters, DecodeField::RECORD, DecodeReason::LIMIT, 3276800, 3276800);
        const std::string oversized(8 * 1024 * 1024 + 1, 'x');
        expect_invalid(oversized, DecodeField::FILE_SIZE, DecodeReason::LIMIT, { }, { });
    }

    TEST(MailCodec, RejectsInvalidPortableFieldsBeforeSorting)
    {
        MailRecords records;
        auto& message = records.entries.emplace_back();
        message.sender_name = "Ada";
        message.recipient_name = "Bob";
        message.body = "Hi";
        message.sender.emplace(1u);
        message.recipient.emplace(std::numeric_limits<std::uint64_t>::max());
        const auto output = encode_mailbox(records, 512);
        ASSERT_NE(output.value(), nullptr);
        EXPECT_EQ(*output.value(), R"({"schema_version":1,"entries":[{"sender":1,"recipient":18446744073709551615,"sender_name_hex":"416461","recipient_name_hex":"426f62","sent_at":0,"body_hex":"4869"}]})");
        message.sender_name.clear();
        EXPECT_FALSE(encode_mailbox(records, 512));
        message.sender_name = "Ada";
        message.recipient_name = "\xff";
        EXPECT_FALSE(encode_mailbox(records, 512));
        message.recipient_name = "Bob";
        message.body.clear();
        EXPECT_FALSE(measure_mailbox(records, 512));
        constexpr std::string_view BAD_BODY = R"({"schema_version":1,"entries":[{"sender_name_hex":"416461","recipient_name_hex":"426f62","sent_at":42,"body_hex":""}]})";
        const auto invalid = decode_mailbox(BAD_BODY);
        ASSERT_NE(invalid.error(), nullptr);
        EXPECT_EQ(*invalid.error(), CodecError::INVALID_RECORD);
    }
} // namespace
} // namespace rots::persistence_codec
