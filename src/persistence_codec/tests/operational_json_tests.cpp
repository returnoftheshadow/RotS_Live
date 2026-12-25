#include "../operational_json.h"
#include "rots/persistence_dto/ban_record.h"
#include "rots/persistence_dto/board_record.h"
#include "rots/persistence_dto/mail_message.h"
#include "rots/persistence_dto/operational_records.h"
#include "rots/persistence_dto/pkill_record.h"
#include <gtest/gtest.h>
#include <limits>
#include <string>
#include <string_view>

namespace rots::persistence_codec::operational_json {
namespace {

    using namespace persistence_dto;
    using Letters = OperationalRecords<MailMessage>;
    using Kills = OperationalRecords<PkillRecord>;

    constexpr Field<MailMessage> MAIL[] = {
        { "sender", &MailMessage::sender },
        { "recipient", &MailMessage::recipient },
        { "sender_name_hex", &MailMessage::sender_name, 15 },
        { "recipient_name_hex", &MailMessage::recipient_name, 15 },
        { "sent_at", &MailMessage::sent_at },
        { "body_hex", &MailMessage::body, 5 }
    };

    constexpr Field<PkillRecord> KILL[] = {
        { "killer", &PkillRecord::killer },
        { "victim", &PkillRecord::victim },
        { "occurred_at", &PkillRecord::occurred_at },
        { "killer_level", &PkillRecord::killer_level },
        { "victim_level", &PkillRecord::victim_level },
        { "killer_points", &PkillRecord::killer_points },
        { "victim_points", &PkillRecord::victim_points }
    };

    // A one-field schema isolates scalar and envelope rules from format validation.
    constexpr Field<BoardPost> POST[] = { { "heading_hex", &BoardPost::heading, 2 } };

    constexpr std::string_view EMPTY = R"({"schema_version":1,"entries":[]})";

    // Expects result to carry no value and report the expected CodecError.
    template <class Value>
    void expect_failure(const Result<Value>& result, CodecError expected)
    {
        ASSERT_EQ(result.value(), nullptr);
        ASSERT_NE(result.error(), nullptr);
        EXPECT_EQ(*result.error(), expected);
    }

    TEST(OperationalJson, OwnsDecodedBytesAndEmitsCanonicalFieldsWithAbsentIdsOmitted)
    {
        constexpr std::string_view INPUT = R"(  {
    "entries" : [
      {"sent_at":2147483648, "recipient":4294967297, "sender":1,
       "body_hex":"0d0a225c\u0066f","recipient_name_hex":"426f62","sender_name_hex":"41"},
      {"body_hex":"42","sender_name_hex":"43","recipient_name_hex":"44","sent_at":-9223372036854775808}
    ], "\u0073chema_version" : 1 } )";
        constexpr std::string_view OUTPUT = R"({"schema_version":1,"entries":[{"sender":1,"recipient":4294967297,"sender_name_hex":"41","recipient_name_hex":"426f62","sent_at":2147483648,"body_hex":"0d0a225cff"},{"sender_name_hex":"43","recipient_name_hex":"44","sent_at":-9223372036854775808,"body_hex":"42"}]})";
        const Result<Letters> result = decode<Letters>(std::string(INPUT), MAIL);
        const Letters* letters = result.value();
        ASSERT_NE(letters, nullptr);
        ASSERT_EQ(letters->entries.size(), 2u);
        const MailMessage& first = letters->entries.front();
        EXPECT_EQ(first.body, "\r\n\"\\\xff");
        EXPECT_EQ(first.recipient_name, "Bob");
        EXPECT_EQ(first.sender_name, "A");
        EXPECT_EQ(first.sent_at, 2147483648LL);
        EXPECT_EQ(first.sender, domain_ids::PersistentId { 1u });
        EXPECT_EQ(first.recipient, domain_ids::PersistentId { 4294967297ULL });
        const MailMessage& last = letters->entries.back();
        EXPECT_FALSE(last.sender);
        EXPECT_FALSE(last.recipient);
        EXPECT_EQ(last.sent_at, std::numeric_limits<std::int64_t>::min());
        const Result<std::string> encoded = encode(*letters, MAIL, OUTPUT.size());
        ASSERT_NE(encoded.value(), nullptr);
        EXPECT_EQ(*encoded.value(), OUTPUT);
        const Result<std::size_t> measured = measure(*letters, MAIL, OUTPUT.size());
        ASSERT_NE(measured.value(), nullptr);
        EXPECT_EQ(*measured.value(), OUTPUT.size());
        constexpr std::size_t LIMITS[] = { OUTPUT.size() - 1, OUTPUT.find("0d0a") + 9, 0 };
        for (const std::size_t limit : LIMITS) {
            SCOPED_TRACE(limit);
            const Result<std::string> encoded_limited = encode(*letters, MAIL, limit);
            expect_failure(encoded_limited, CodecError::INVALID_RECORD);
            const Result<std::size_t> measured_limited = measure(*letters, MAIL, limit);
            expect_failure(measured_limited, CodecError::INVALID_RECORD);
        }
    }

    TEST(OperationalJson, PreservesFullWidthIdsAndSignedLimits)
    {
        constexpr std::string_view INPUT = R"({"schema_version":1,"entries":[{"killer":18446744073709551615,"victim":4294967297,"occurred_at":9223372036854775807,"killer_level":255,"victim_level":1,"killer_points":2147483647,"victim_points":-2147483648}]})";
        const Result<Kills> decoded = decode<Kills>(INPUT, KILL);
        const Kills* records = decoded.value();
        ASSERT_NE(records, nullptr);
        ASSERT_EQ(records->entries.size(), 1u);
        const PkillRecord& record = records->entries.front();
        EXPECT_EQ(record.killer, domain_ids::PersistentId { std::numeric_limits<std::uint64_t>::max() });
        EXPECT_EQ(record.victim, domain_ids::PersistentId { 4294967297ULL });
        EXPECT_EQ(record.occurred_at, std::numeric_limits<std::int64_t>::max());
        EXPECT_EQ(record.killer_points, std::numeric_limits<std::int32_t>::max());
        EXPECT_EQ(record.victim_points, std::numeric_limits<std::int32_t>::min());
        const Result<std::string> encoded = encode(*records, KILL, INPUT.size());
        ASSERT_NE(encoded.value(), nullptr);
        EXPECT_EQ(*encoded.value(), INPUT);
    }

    TEST(OperationalJson, RejectsInvalidNumericFieldsAndEscapedDuplicates)
    {
        constexpr std::string_view FIELDS[] = {
            R"("killer":0)", R"("killer":-1)", R"("killer":18446744073709551616)",
            R"("killer":100000000000000000000)", R"("occurred_at":9223372036854775808)",
            R"("occurred_at":-9223372036854775809)", R"("killer_points":2147483648)",
            R"("victim_points":-2147483649)", R"("killer":1,"k\u0069ller":1)",
            R"("victim":1,"\u0076ictim":1)", R"("victim":null)", R"("killer":"1")"
        };
        constexpr std::string_view INPUT = R"({"schema_version":1,"entries":[{"killer":1,"victim":1,"occurred_at":1,"killer_level":1,"victim_level":1,"killer_points":1,"victim_points":1}]})";
        ASSERT_TRUE(decode<Kills>(INPUT, KILL));
        for (const std::string_view replacement : FIELDS) {
            SCOPED_TRACE(replacement);
            const std::size_t separator = replacement.find(':');
            const std::string_view key = replacement.substr(0, separator + 1);
            std::string input(INPUT);
            const std::size_t offset = input.find(key);
            input.replace(offset, key.size() + 1, replacement);
            const Result<Kills> decoded = decode<Kills>(input, KILL);
            expect_failure(decoded, CodecError::INVALID_RECORD);
        }
    }

    TEST(OperationalJson, DistinguishesMalformedSyntaxFromUnsupportedShape)
    {
        constexpr std::string_view MALFORMED[] = {
            "", "{", R"({"schema_version":1,"entries":[])", R"({"schema_version":1,"entries":[]}x)",
            R"({"schema_version":1,"entries":[],})", R"({"schema_version":1,"entries":[,]})",
            R"({"schema_version":1,"entries":[]}\t)", R"({"\u00fg":1})",
            R"({"schema_version":1true,"entries":[]})", R"({"schema_version":1.,"entries":[]})",
            R"({"schema_version":1e-,"entries":[]})", R"({"schema_version":01,"entries":[]})",
            R"({"schema_version":+1,"entries":[]})", R"({"schema_version":-,"entries":[]})",
            "{\v\"schema_version\":1,\"entries\":[]}", "{\"schema_version\":\f1,\"entries\":[]}",
            "{\"schema_version\":1\v,\"entries\":[]}", "{\"schema_version\":1,\"entries\":[]}\f"
        };
        for (const std::string_view input : MALFORMED) {
            SCOPED_TRACE(input);
            const Result<Kills> decoded = decode<Kills>(input, KILL);
            expect_failure(decoded, CodecError::MALFORMED);
        }
        constexpr std::string_view INVALID[] = {
            "[]", "{}", R"({"entries":[]})", R"({"schema_version":1})",
            R"({"schema_version":2,"entries":[]})", R"({"schema_version":1.0,"entries":[]})",
            R"({"schema_version":1e0,"entries":[]})", R"({"schema_version":1,"entries":null})",
            R"({"schema_version":1,"entries":[],"entr\u0069es":[]})",
            R"({"schema_version":1,"\u0073chema_version":1,"entries":[]})",
            R"({"schema_version":1,"entries":[],"last_message":0})",
            R"({"schema_version":1,"entries":[{}]})", R"({"schema_version":1,"entries":[{"victim":1}]})",
            R"({"schema_version":1,"entries":[{"killer":[[[[[[[1]]]]]]]}]})"
        };
        for (const std::string_view input : INVALID) {
            SCOPED_TRACE(input);
            const Result<Kills> decoded = decode<Kills>(input, KILL);
            expect_failure(decoded, CodecError::INVALID_RECORD);
        }
    }

    TEST(OperationalJson, ChecksDecodedHexAndBoardCounterBeforeReturningAnyPosts)
    {
        constexpr std::string_view PREFIX = R"({"last_message":8,"schema_version":1,"entries":[{"heading_hex":""},{"heading_hex":")";
        const auto with_heading = [](std::string_view prefix, std::string_view heading) -> std::string {
            std::string input(prefix);
            input.append(heading);
            input.append(R"("}]})");
            return input;
        };
        const std::string valid = with_heading(PREFIX, R"(\u0034\u0031\u0036\u0032)");
        const Result<BoardRecord> decoded = decode<BoardRecord>(valid, POST, 2);
        const BoardRecord* board = decoded.value();
        ASSERT_NE(board, nullptr);
        ASSERT_EQ(board->entries.size(), 2u);
        EXPECT_EQ(board->entries[0].heading, "");
        EXPECT_EQ(board->entries[1].heading, "Ab");
        EXPECT_EQ(board->last_message, 8);
        const Result<std::string> encoded = encode(*board, POST, MAX_JSON_BYTES, 2);
        ASSERT_NE(encoded.value(), nullptr);
        EXPECT_EQ(*encoded.value(), R"({"schema_version":1,"last_message":8,"entries":[{"heading_hex":""},{"heading_hex":"4162"}]})");
        const Result<BoardRecord> over_limit_decoded = decode<BoardRecord>(valid, POST, 1);
        expect_failure(over_limit_decoded, CodecError::INVALID_RECORD);
        const Result<std::string> over_limit_encoded = encode(*board, POST, MAX_JSON_BYTES, 1);
        expect_failure(over_limit_encoded, CodecError::INVALID_RECORD);
        for (const char* const heading : { "0", "00", "AB", "GG", "616263", R"(\u0041b)", R"(\u0000b)", R"(\u0080b)", R"(\u0034\u0031\u0036\u00321)" }) {
            SCOPED_TRACE(heading);
            const std::string input = with_heading(PREFIX, heading);
            const Result<BoardRecord> bad_heading = decode<BoardRecord>(input, POST);
            expect_failure(bad_heading, CodecError::INVALID_RECORD);
        }
        const Result<BoardRecord> missing_counter = decode<BoardRecord>(EMPTY, POST);
        expect_failure(missing_counter, CodecError::INVALID_RECORD);
    }

    TEST(OperationalJson, AppliesDocumentAndCollectionCeilingsOnBothPaths)
    {
        std::string padded(EMPTY);
        padded.resize(MAX_JSON_BYTES, '\r');
        ASSERT_TRUE(decode<Kills>(padded, KILL));
        padded.push_back('\n');
        const Result<Kills> oversized_document = decode<Kills>(padded, KILL);
        expect_failure(oversized_document, CodecError::INVALID_RECORD);
        BoardRecord board;
        board.entries.resize(MAX_ENTRIES);
        const Result<std::string> full = encode(board, POST, MAX_JSON_BYTES);
        ASSERT_NE(full.value(), nullptr);
        const std::string& full_json = *full.value();
        const Result<BoardRecord> decoded_full = decode<BoardRecord>(full_json, POST);
        ASSERT_TRUE(decoded_full);
        board.entries.emplace_back();
        const Result<std::string> excess_encoded = encode(board, POST, MAX_JSON_BYTES, MAX_ENTRIES + 1);
        expect_failure(excess_encoded, CodecError::INVALID_RECORD);
        std::string excess = full_json;
        excess.insert(excess.size() - 2, R"(,{"heading_hex":""})");
        const Result<BoardRecord> excess_decoded = decode<BoardRecord>(excess, POST, MAX_ENTRIES + 1);
        expect_failure(excess_decoded, CodecError::INVALID_RECORD);
    }

    TEST(OperationalJson, EnforcesDecodedKeyLengthBeforeReadingItsValue)
    {
        constexpr Field<BoardPost> LONG_KEY[] = { { "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", &BoardPost::message_number } };
        std::string input = R"({"schema_version":1,"last_message":1,"entries":[{")";
        for (std::size_t index = 0; index < 32; ++index) {
            input.append(R"(\u0061)");
        }
        const std::string valid = input + R"(":1}]})";
        ASSERT_TRUE(decode<BoardRecord>(valid, LONG_KEY));
        // No closing quote. Hitting the key budget should win before the truncation.
        input.append(R"(\u0061)");
        const Result<BoardRecord> over_key_limit = decode<BoardRecord>(input, LONG_KEY);
        expect_failure(over_key_limit, CodecError::INVALID_RECORD);
    }

    TEST(OperationalJson, RejectsOneByteBeyondTheHardOutputLimitEvenWithALargerCallerBudget)
    {
        constexpr Field<MailMessage> BODY[] = {
            { "body_hex", &MailMessage::body, 4000 }, { "sent_at", &MailMessage::sent_at }
        };
        // 58,860 framing bytes and 8,359,178 bytes expanded to hex fill 16 MiB.
        Letters letters;
        letters.entries.resize(2101);
        for (MailMessage& letter : letters.entries) {
            letter.body.assign(3978, 'a');
            letter.sent_at = 9;
        }

        for (std::size_t index = 0; index < 1400; ++index) {
            letters.entries[index].body.push_back('b');
        }
        const Result<std::string> full = encode(letters, BODY, MAX_JSON_BYTES);
        ASSERT_NE(full.value(), nullptr);
        EXPECT_EQ(full.value()->size(), MAX_JSON_BYTES);
        const Result<std::size_t> measured = measure(letters, BODY, MAX_JSON_BYTES);
        ASSERT_NE(measured.value(), nullptr);
        EXPECT_EQ(*measured.value(), MAX_JSON_BYTES);
        letters.entries.back().sent_at = 10;
        const Result<std::string> over_hard_encoded = encode(letters, BODY, MAX_JSON_BYTES + 1);
        expect_failure(over_hard_encoded, CodecError::INVALID_RECORD);
        const Result<std::size_t> over_hard_measured = measure(letters, BODY, MAX_JSON_BYTES + 1);
        expect_failure(over_hard_measured, CodecError::INVALID_RECORD);
    }

    TEST(OperationalJson, RejectsInvalidValuesBeforeWriting)
    {
        Letters letters;
        MailMessage& letter = letters.entries.emplace_back();
        letter.body = "123456";
        const Result<std::string> oversized_body = encode(letters, MAIL, MAX_JSON_BYTES);
        expect_failure(oversized_body, CodecError::INVALID_RECORD);
        letter.body.assign(1, '\0');
        const Result<std::string> nul_body = encode(letters, MAIL, MAX_JSON_BYTES);
        expect_failure(nul_body, CodecError::INVALID_RECORD);
        letter.body = "a";
        letter.sender.emplace(0u);
        const Result<std::string> zero_sender = encode(letters, MAIL, MAX_JSON_BYTES);
        expect_failure(zero_sender, CodecError::INVALID_RECORD);
        letter.sender.reset();
        letters.schema_version = 2;
        const Result<std::string> bad_version = encode(letters, MAIL, MAX_JSON_BYTES);
        expect_failure(bad_version, CodecError::INVALID_RECORD);
        Kills kills;
        PkillRecord& kill = kills.entries.emplace_back();
        kill.killer.emplace(0u);
        const Result<std::string> zero_killer = encode(kills, KILL, MAX_JSON_BYTES);
        expect_failure(zero_killer, CodecError::INVALID_RECORD);
        kill.killer.reset();
        kill.victim.emplace(0u);
        const Result<std::string> zero_victim = encode(kills, KILL, MAX_JSON_BYTES);
        expect_failure(zero_victim, CodecError::INVALID_RECORD);
    }
} // namespace
} // namespace rots::persistence_codec::operational_json
