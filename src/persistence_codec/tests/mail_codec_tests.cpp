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
        const auto recipient_length = recipient.size();
        block.replace(24, recipient_length, recipient);
        block[24 + recipient_length] = '\0';
        put_word(block, 40, time);
        const auto body_length = body.size();
        block.replace(44, body_length, body);
        block[44 + body_length] = '\0';
        return block;
    }

    // One 100-byte continuation block holding body and linking to next (-2 ends the letter).
    std::string continuation(std::string_view body, std::int32_t next = -2)
    {
        std::string block(100, '?');
        put_word(block, 0, next);
        const auto body_length = body.size();
        block.replace(4, body_length, body);
        block[4 + body_length] = '\0';
        return block;
    }

    // Pins MAX_EDITED_TEXT_BYTES as a literal, independently of the header.
    constexpr std::size_t LONGEST_EDITOR_TEXT = 8191;

    // Header points to the first continuation, with each subsequent block adjacent.
    std::string chain(std::string_view body)
    {
        const auto first = body.substr(0, 55);
        std::string bytes = header(first);
        const auto first_length = first.size();
        body.remove_prefix(first_length);
        std::size_t link = 4;
        while (!body.empty()) {
            const auto offset = bytes.size();
            put_word(bytes, link, static_cast<std::int32_t>(offset));
            link = offset;
            const auto chunk = body.substr(0, 95);
            const auto block = continuation(chunk);
            bytes += block;
            const auto chunk_length = chunk.size();
            body.remove_prefix(chunk_length);
        }
        return bytes;
    }

    // Expect a refusal with category and one detail naming the owning header and failing block offsets.
    // The same bytes must also be refused without an issues collector.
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
            const auto letter = chain(body);
            const auto result = decode_legacy_mail(letter);
            const auto* groups = result.value();
            ASSERT_NE(groups, nullptr);
            ASSERT_EQ(groups->size(), 1u);
            const auto& entries = groups->front().second.entries;
            ASSERT_EQ(entries.size(), 1u);
            const auto& entry = entries.front();
            EXPECT_EQ(entry.body, body);
            EXPECT_EQ(entry.sender_name, "Ada");
            EXPECT_FALSE(entry.sender);
            EXPECT_FALSE(entry.recipient);
        }
        const auto empty_letter = header("");
        expect_invalid(empty_letter, DecodeField::MAIL_BODY, DecodeReason::INVALID_VALUE, 0, 0);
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
        const auto tail = continuation("!");
        const auto bytes = tail + newer + other + older + deleted;
        DecodeIssues issues;
        const auto result = decode_legacy_mail(bytes, &issues);
        const auto* groups = result.value();
        ASSERT_NE(groups, nullptr);
        ASSERT_EQ(groups->size(), 2u);
        const auto& bob_group = groups->front();
        const auto& eve_group = groups->back();
        EXPECT_EQ(bob_group.first, "bob");
        EXPECT_EQ(eve_group.first, "eve");
        const auto& eve = eve_group.second;
        ASSERT_EQ(eve.entries.size(), 1u);
        EXPECT_EQ(eve.entries.front().body, "E");
        const auto& bob = bob_group.second;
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
        const auto earlier_in_file = header("C");
        const auto later_in_file = header("B");
        const auto tied_bytes = earlier_in_file + later_in_file;
        const auto tied = decode_legacy_mail(tied_bytes);
        const auto* tied_groups = tied.value();
        ASSERT_NE(tied_groups, nullptr);
        ASSERT_EQ(tied_groups->size(), 1u);
        const auto& entries = tied_groups->front().second.entries;
        ASSERT_EQ(entries.size(), 2u);
        EXPECT_EQ(entries[0].body, "C");
        EXPECT_EQ(entries[1].body, "B");
        const auto deleted_only = deleted + deleted;
        const auto empty = decode_legacy_mail(deleted_only);
        const auto* empty_groups = empty.value();
        ASSERT_NE(empty_groups, nullptr);
        EXPECT_TRUE(empty_groups->empty());
        const auto empty_file = decode_legacy_mail("");
        ASSERT_TRUE(empty_file);
    }

    TEST(MailCodec, RejectsUnsafeLinksWithOriginalByteOffsets)
    {
        constexpr auto LINK = DecodeField::MAIL_LINK;
        constexpr auto INVALID = DecodeReason::INVALID_VALUE;
        const auto first = header("A", 1, "Bob", 100);
        expect_invalid(first, LINK, INVALID, 0, 0);
        const auto misaligned_header = header("A", 1, "Bob", 101);
        const auto misaligned_target = continuation("b");
        const auto misaligned = misaligned_header + misaligned_target;
        expect_invalid(misaligned, LINK, INVALID, 0, 0);
        const auto negative_link = header("A", 1, "Bob", -4);
        expect_invalid(negative_link, LINK, INVALID, 0, 0);
        const auto self_link = continuation("B", 100);
        const auto self_loop = first + self_link;
        expect_invalid(self_loop, LINK, DecodeReason::MAIL_OWNED, 0, 100);
        const auto forward_link = continuation("B", 200);
        const auto backward_link = continuation("C", 100);
        const auto cycle = first + forward_link + backward_link;
        expect_invalid(cycle, LINK, DecodeReason::MAIL_OWNED, 0, 100);
        const auto last = continuation("B");
        const auto shared_tail = first + last + first;
        expect_invalid(shared_tail, LINK, DecodeReason::MAIL_OWNED, 200, 100);
        const auto second_header = header("B");
        const auto into_header = first + second_header;
        expect_invalid(into_header, LINK, INVALID, 0, 100);
        const auto deleted_link = continuation("B", -3);
        const auto into_deleted = first + deleted_link;
        expect_invalid(into_deleted, LINK, INVALID, 0, 100);
        const auto distant_link = continuation("B", 9999);
        const auto past_end = first + distant_link;
        expect_invalid(past_end, LINK, INVALID, 0, 100);
        const auto orphan = continuation("orphan");
        expect_invalid(orphan, DecodeField::MAIL_BLOCK, DecodeReason::MAIL_ORPHAN, { }, 0);
        const auto whole_header = header("A");
        const auto truncated = whole_header + "x";
        expect_invalid(truncated, DecodeField::FILE_SIZE, DecodeReason::TRUNCATED, { }, 100, CodecError::MALFORMED);
        DecodeIssues issues(0);
        const auto refused = decode_legacy_mail(first, &issues);
        EXPECT_FALSE(refused);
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
        const auto letter = header("A");
        const auto unknown = continuation("unknown", -4);
        const auto bytes = relic + letter + unknown;
        DecodeIssues issues;
        const auto result = decode_legacy_mail(bytes, &issues);
        const auto* groups = result.value();
        ASSERT_NE(groups, nullptr);
        ASSERT_EQ(groups->size(), 1u);
        const auto& entries = groups->front().second.entries;
        ASSERT_EQ(entries.size(), 1u);
        EXPECT_EQ(entries.front().body, "A");
        EXPECT_EQ(issues.observed, 0u);
        EXPECT_TRUE(issues.complete);
        ASSERT_EQ(issues.positions.size(), 1u);
        EXPECT_EQ(issues.positions.front().offset, 100u);
        const std::vector<std::size_t> expected { 0, 200 };
        EXPECT_EQ(issues.ignored_blocks, expected);
        const auto relic_only = decode_legacy_mail(relic);
        ASSERT_TRUE(relic_only);
    }

    TEST(MailCodec, RefusesAnyLinkToAnUnknownBlock)
    {
        constexpr auto LINK = DecodeField::MAIL_LINK;
        constexpr auto INVALID = DecodeReason::INVALID_VALUE;
        const auto relic = big_endian_relic();
        const auto linking_header = header("A", 1, "Bob", 100);
        const auto from_header = linking_header + relic;
        expect_invalid(from_header, LINK, INVALID, 0, 100);
        const auto linking_continuation = continuation("B", 200);
        const auto from_chain = linking_header + linking_continuation + relic;
        expect_invalid(from_chain, LINK, INVALID, 0, 200);
        const auto backward_header = header("A", 1, "Bob", 0);
        const auto backward = relic + backward_header;
        expect_invalid(backward, LINK, INVALID, 100, 0);
        const auto orphan = continuation("orphan");
        const auto orphan_bytes = orphan + relic;
        DecodeIssues issues;
        const auto refused = decode_legacy_mail(orphan_bytes, &issues);
        EXPECT_FALSE(refused);
        ASSERT_EQ(issues.details.size(), 1u);
        EXPECT_EQ(issues.details.front().reason, DecodeReason::MAIL_ORPHAN);
        EXPECT_TRUE(issues.ignored_blocks.empty());
    }

    TEST(MailCodec, ListsNoSkippedBlocksWhenAFieldErrorRefusesTheFile)
    {
        const auto relic = big_endian_relic();
        const auto empty_body = header("");
        const auto bytes = relic + empty_body;
        DecodeIssues issues;
        const auto refused = decode_legacy_mail(bytes, &issues);
        EXPECT_FALSE(refused);
        EXPECT_TRUE(issues.complete);
        ASSERT_EQ(issues.details.size(), 1u);
        EXPECT_EQ(issues.details.front().field, DecodeField::MAIL_BODY);
        EXPECT_TRUE(issues.ignored_blocks.empty());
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
        const auto empty_recipient = header("a", 1, "");
        expect_invalid(empty_recipient, DecodeField::MAIL_RECIPIENT, INVALID, 0, 0);
        const auto non_ascii_recipient = header("a", 1, "\xff");
        expect_invalid(non_ascii_recipient, DecodeField::MAIL_RECIPIENT, INVALID, 0, 0);
        bytes = header("a");
        bytes.replace(44, 56, 56, 'a');
        expect_invalid(bytes, DecodeField::MAIL_BODY, DecodeReason::TRUNCATED, 0, 0);
        const auto chained_header = header("a", 1, "Bob", 100);
        const auto chained_continuation = continuation("b");
        bytes = chained_header + chained_continuation;
        bytes.replace(104, 96, 96, 'a');
        expect_invalid(bytes, DecodeField::MAIL_BODY, DecodeReason::TRUNCATED, 0, 100);
        const std::string_view embedded_nul("A\0B", 3);
        const auto nul_name = folded_name(embedded_nul);
        EXPECT_FALSE(nul_name);
        const auto long_name = folded_name("1234567890abcdef");
        EXPECT_FALSE(long_name);
        const auto folded = folded_name("Az-0123456789aB");
        ASSERT_NE(folded.value(), nullptr);
        EXPECT_EQ(*folded.value(), "az-0123456789ab");
    }

    // Build the expected JSON from independently supplied body bytes in hex.
    std::string letter_json(std::string_view hex, int time)
    {
        std::string result = R"({"sender_name_hex":"416461","recipient_name_hex":"426f62","sent_at":)";
        const auto time_text = std::to_string(time);
        result += time_text;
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
        const auto* groups = imported.value();
        ASSERT_EQ(groups->size(), 1u);
        auto records = groups->front().second;
        ASSERT_EQ(records.entries.size(), 1u);

        const std::string prefix = R"({"schema_version":1,"entries":[)";
        const std::string hex(2 * LONGEST_EDITOR_TEXT, '7');
        const auto letter = letter_json(hex, 10);
        const auto expected = prefix + letter + "]}";
        const auto expected_size = expected.size();
        const auto size = measure_mailbox(records, expected_size);
        ASSERT_TRUE(size);
        EXPECT_EQ(*size.value(), expected_size);
        const auto encoded = encode_mailbox(records, expected_size);
        ASSERT_TRUE(encoded);
        const auto& encoded_text = *encoded.value();
        EXPECT_EQ(encoded_text, expected);
        const auto decoded = decode_mailbox(encoded_text);
        ASSERT_TRUE(decoded);
        const auto& decoded_entries = decoded.value()->entries;
        ASSERT_EQ(decoded_entries.size(), 1u);
        EXPECT_EQ(decoded_entries.front().body, body);

        // Allow enough output space so only the field limit can reject this letter.
        records.entries.front().body += 'w';
        const auto longer_hex = hex + "77";
        const auto longer_letter = letter_json(longer_hex, 10);
        const auto oversized = prefix + longer_letter + "]}";
        const auto oversized_size = oversized.size();
        const auto measured = measure_mailbox(records, oversized_size);
        EXPECT_FALSE(measured);
        const auto written = encode_mailbox(records, oversized_size);
        EXPECT_FALSE(written);
        const auto refused = decode_mailbox(oversized);
        ASSERT_FALSE(refused);
        EXPECT_EQ(*refused.error(), CodecError::INVALID_RECORD);
    }

    TEST(MailCodec, ImportsReadsAndWritesStableChronologicalOrderWithoutMutatingTheCaller)
    {
        const auto alpha_header = header("A", 30);
        const auto bravo_header = header("B", 10);
        const auto charlie_header = header("C", 20);
        const auto delta_header = header("D", 20);
        const auto legacy = alpha_header + bravo_header + charlie_header + delta_header + alpha_header;
        const auto imported = decode_legacy_mail(legacy);
        const auto* imported_groups = imported.value();
        ASSERT_NE(imported_groups, nullptr);
        ASSERT_EQ(imported_groups->size(), 1u);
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
        const auto& group = imported_groups->front().second;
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
        const auto foxtrot = letter_json("46", 1);
        const auto golf = letter_json("47", 30);
        const auto prefix_size = prefix.size();
        const auto sorted_size = sorted.size();
        const auto sorted_entries = sorted.substr(prefix_size, sorted_size - prefix_size - 2);
        const auto expected = prefix + foxtrot + "," + sorted_entries + "," + golf + "]}";
        const auto expected_size = expected.size();
        const auto length = measure_mailbox(changed, expected_size);
        ASSERT_NE(length.value(), nullptr);
        EXPECT_EQ(*length.value(), expected_size);
        for (int repeat = 0; repeat < 2; ++repeat) {
            const auto output = encode_mailbox(changed, expected_size);
            ASSERT_NE(output.value(), nullptr);
            EXPECT_EQ(*output.value(), expected);
        }
        EXPECT_EQ(changed.entries.front().body, "B");
        EXPECT_EQ(changed.entries[5].body, "F");
        const auto too_small = encode_mailbox(changed, expected_size - 1);
        EXPECT_FALSE(too_small);
    }

    TEST(MailCodec, CountsIndependentFieldErrorsDespiteDiagnosticTruncation)
    {
        const auto empty_body = header("");
        const auto valid = header("valid");
        const auto empty_body_and_recipient = header("", 0, "");
        const auto bytes = empty_body + valid + empty_body_and_recipient;
        DecodeIssues issues(2);
        const auto refused = decode_legacy_mail(bytes, &issues);
        EXPECT_FALSE(refused);
        EXPECT_TRUE(issues.complete);
        EXPECT_TRUE(issues.positions.empty());
        EXPECT_EQ(issues.observed, 3u);
        ASSERT_EQ(issues.details.size(), 2u);
        const auto& first_detail = issues.details.front();
        const auto& last_detail = issues.details.back();
        EXPECT_EQ(first_detail.field, DecodeField::MAIL_BODY);
        EXPECT_EQ(first_detail.source.offset, 0u);
        EXPECT_EQ(last_detail.field, DecodeField::MAIL_RECIPIENT);
        EXPECT_EQ(last_detail.source.offset, 200u);
    }

    TEST(MailCodec, BoundsDistinctRecipientsAndLettersBeforeCollectingOutput)
    {
        std::string groups;
        for (int index = 0; index < 1024; ++index) {
            const auto name = std::to_string(index);
            const auto recipient_letter = header("A", 1, name);
            groups += recipient_letter;
        }
        const auto repeat_recipient = header("B", 1, "0");
        groups += repeat_recipient;
        const auto groups_at_limit = decode_legacy_mail(groups);
        ASSERT_TRUE(groups_at_limit);
        const auto new_recipient = header("C", 1, "bob");
        groups += new_recipient;
        expect_invalid(groups, DecodeField::MAIL_GROUP, DecodeReason::LIMIT, 102500, 102500);
        std::string letters;
        const auto letter = header("A");
        letters.reserve(3276900);
        for (int index = 0; index < 32768; ++index) {
            letters += letter;
        }
        const auto letters_at_limit = decode_legacy_mail(letters);
        ASSERT_TRUE(letters_at_limit);
        letters += letter;
        expect_invalid(letters, DecodeField::RECORD, DecodeReason::LIMIT, 3276800, 3276800);
        const std::string oversized(8 * 1024 * 1024 + 1, 'x');
        expect_invalid(oversized, DecodeField::FILE_SIZE, DecodeReason::LIMIT, { }, { });
    }

    TEST(MailCodec, RejectsInvalidPortableFieldsBeforeSorting)
    {
        constexpr auto LARGEST_ID = std::numeric_limits<std::uint64_t>::max();
        MailRecords records;
        auto& message = records.entries.emplace_back();
        message.sender_name = "Ada";
        message.recipient_name = "Bob";
        message.body = "Hi";
        message.sender.emplace(1u);
        message.recipient.emplace(LARGEST_ID);
        const auto output = encode_mailbox(records, 512);
        ASSERT_NE(output.value(), nullptr);
        EXPECT_EQ(*output.value(), R"({"schema_version":1,"entries":[{"sender":1,"recipient":18446744073709551615,"sender_name_hex":"416461","recipient_name_hex":"426f62","sent_at":0,"body_hex":"4869"}]})");
        message.sender_name.clear();
        const auto no_sender = encode_mailbox(records, 512);
        EXPECT_FALSE(no_sender);
        message.sender_name = "Ada";
        message.recipient_name = "\xff";
        const auto non_ascii_recipient = encode_mailbox(records, 512);
        EXPECT_FALSE(non_ascii_recipient);
        message.recipient_name = "Bob";
        message.body.clear();
        const auto empty_body = measure_mailbox(records, 512);
        EXPECT_FALSE(empty_body);
        constexpr std::string_view BAD_BODY = R"({"schema_version":1,"entries":[{"sender_name_hex":"416461","recipient_name_hex":"426f62","sent_at":42,"body_hex":""}]})";
        const auto invalid = decode_mailbox(BAD_BODY);
        ASSERT_NE(invalid.error(), nullptr);
        EXPECT_EQ(*invalid.error(), CodecError::INVALID_RECORD);
    }
} // namespace
} // namespace rots::persistence_codec
