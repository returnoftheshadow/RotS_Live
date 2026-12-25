#include "rots/persistence_codec/kill_codec.h"
#include "rots/persistence_codec/operational_limits.h"
#include <array>
#include <gtest/gtest.h>
#include <limits>
#include <string>
#include <utility>

namespace rots::persistence_codec {
namespace {
    using namespace std::string_literals;

    // Nonzero padding and the top two positive IDs distinguish the on-disk range
    // from the runtime's smaller range for missing players.
    const std::string WIDE = "\xff\xff\xff\xff\xfe\xff\xff\x7f\xff\xff\xff\x7f"
                      "\xff\x00\xab\xcd\x04\x03\x02\x01\xf9\xff\xff\xff"s;
    const std::string EARLY = "\xfe\xff\xff\xff\xfd\xff\xff\x7f\x01\x00\x00\x00"
                       "\x00\x01\x00\x00\x00\x00\x00\x80\xff\xff\xff\x7f"s;
    constexpr std::string_view FIRST = R"({"killer":2147483645,"victim":1,"occurred_at":-2,"killer_level":0,"victim_level":1,"killer_points":-2147483648,"victim_points":2147483647})";
    constexpr std::string_view SECOND = R"({"killer":2147483646,"victim":2147483647,"occurred_at":-1,"killer_level":255,"victim_level":0,"killer_points":16909060,"victim_points":-7})";

    TEST(KillCodec, RetainsEveryPositiveReferenceAndSignedDelta)
    {
        DecodeIssues issues;
        const Result<KillRecords> decoded = decode_legacy_kills(WIDE + EARLY, &issues);
        ASSERT_TRUE(decoded);
        EXPECT_EQ(issues.wide_references, 2u);
        EXPECT_EQ(issues.wide_rows, 1u);
        ASSERT_EQ(issues.positions.size(), 2u);
        EXPECT_EQ(issues.positions[0].item, 2u);
        EXPECT_EQ(issues.positions[0].offset, 24u);
        EXPECT_EQ(issues.positions[1].item, 1u);
        EXPECT_EQ(issues.positions[1].offset, 0u);
        const KillRecords& records = *decoded.value();
        ASSERT_EQ(records.entries.size(), 2u);
        EXPECT_EQ(records.entries[0].killer, domain_ids::PersistentId { 2147483645u });
        EXPECT_EQ(records.entries[1].killer_level, 255);
        EXPECT_EQ(records.entries[1].victim_points, -7);
        const std::string expected = R"({"schema_version":1,"entries":[)"s + std::string(FIRST) + "," + std::string(SECOND) + "]}";
        const std::size_t expected_size = expected.size();
        const Result<std::string> encoded = encode_kills(records, expected_size);
        ASSERT_TRUE(encoded);
        EXPECT_EQ(*encoded.value(), expected);
        const Result<std::size_t> measured = measure_kills(records, expected_size);
        ASSERT_TRUE(measured);
        EXPECT_EQ(*measured.value(), expected_size);
        const std::size_t short_limit = expected_size - 1;
        const Result<std::string> too_short_encoded = encode_kills(records, short_limit);
        EXPECT_FALSE(too_short_encoded);
        const Result<std::size_t> too_short_measured = measure_kills(records, short_limit);
        EXPECT_FALSE(too_short_measured);
    }

    TEST(KillCodec, KeepsEqualTimeInputPositionsAcrossAllReaders)
    {
        std::string tied = EARLY;
        tied.replace(0, 4, WIDE, 0, 4);
        const std::string bytes = WIDE + tied + EARLY;
        DecodeIssues issues;
        const Result<KillRecords> located = decode_legacy_kills(bytes, &issues);
        const Result<KillRecords> plain = decode_legacy_kills(bytes);
        ASSERT_TRUE(located);
        ASSERT_TRUE(plain);
        ASSERT_EQ(issues.positions.size(), 3u);
        EXPECT_EQ(issues.positions[0].item, 3u);
        EXPECT_EQ(issues.positions[1].item, 1u);
        EXPECT_EQ(issues.positions[2].item, 2u);
        const std::array<const KillRecords*, 2> decoded_histories = { located.value(), plain.value() };
        for (const KillRecords* records : decoded_histories) {
            ASSERT_EQ(records->entries.size(), 3u);
            EXPECT_EQ(records->entries[1].killer, domain_ids::PersistentId { 2147483646u });
            EXPECT_EQ(records->entries[2].killer, domain_ids::PersistentId { 2147483645u });
        }

        std::string first(FIRST);
        const std::size_t time_position = first.find("-2,");
        first.replace(time_position, 2, "-1");
        const std::string input = R"({"schema_version":1,"entries":[)"s + std::string(SECOND) + "," + first + "]}";
        const Result<KillRecords> portable = decode_kills(input);
        ASSERT_TRUE(portable);
        ASSERT_EQ(portable.value()->entries.size(), 2u);
        EXPECT_EQ(portable.value()->entries[0].killer, domain_ids::PersistentId { 2147483646u });
        EXPECT_EQ(portable.value()->entries[1].killer, domain_ids::PersistentId { 2147483645u });
    }

    TEST(KillCodec, KeepsAKillWithoutAPlayerKillerAndBothPointChanges)
    {
        std::string follower_kill = WIDE;
        follower_kill.replace(4, 4, 4, '\0');
        constexpr std::string_view FOLLOWER_KILL = R"({"victim":2147483647,"occurred_at":-1,"killer_level":255,"victim_level":0,"killer_points":16909060,"victim_points":-7})";
        DecodeIssues issues;
        const Result<KillRecords> decoded = decode_legacy_kills(follower_kill + EARLY, &issues);
        ASSERT_TRUE(decoded);
        EXPECT_EQ(issues.observed, 0u);
        EXPECT_EQ(issues.kills_without_player_killer, 1u);
        ASSERT_EQ(decoded.value()->entries.size(), 2u);
        EXPECT_TRUE(decoded.value()->entries[0].killer);
        const persistence_dto::PkillRecord& kill = decoded.value()->entries[1];
        EXPECT_FALSE(kill.killer);
        EXPECT_EQ(kill.victim, domain_ids::PersistentId { 2147483647u });
        EXPECT_EQ(kill.killer_points, 16909060);
        EXPECT_EQ(kill.victim_points, -7);
        const std::string expected = R"({"schema_version":1,"entries":[)"s + std::string(FIRST) + "," + std::string(FOLLOWER_KILL) + "]}";
        const Result<std::string> encoded = encode_kills(*decoded.value(), MAX_JSON_BYTES);
        ASSERT_TRUE(encoded);
        EXPECT_EQ(*encoded.value(), expected);
        const Result<KillRecords> reloaded = decode_kills(expected);
        ASSERT_TRUE(reloaded);
        const Result<std::string> repeated = encode_kills(*reloaded.value(), MAX_JSON_BYTES);
        ASSERT_TRUE(repeated);
        EXPECT_EQ(*repeated.value(), expected);

        KillRecords zero_killer = *reloaded.value();
        zero_killer.entries[1].killer.emplace(0u);
        EXPECT_FALSE(encode_kills(zero_killer, MAX_JSON_BYTES));
        EXPECT_FALSE(measure_kills(zero_killer, MAX_JSON_BYTES));
    }

    TEST(KillCodec, KeepsKillsWithoutAVictimOrWithoutEitherPlayer)
    {
        std::string no_victim = WIDE;
        no_victim.replace(8, 4, 4, '\0');
        std::string no_player = EARLY;
        no_player.replace(4, 8, 8, '\0');
        const std::string expected = R"({"schema_version":1,"entries":[)"
                                     R"({"occurred_at":-2,"killer_level":0,"victim_level":1,"killer_points":-2147483648,"victim_points":2147483647},)"
                                     R"({"killer":2147483646,"occurred_at":-1,"killer_level":255,"victim_level":0,"killer_points":16909060,"victim_points":-7}]})";
        DecodeIssues issues;
        const Result<KillRecords> decoded = decode_legacy_kills(no_victim + no_player, &issues);
        ASSERT_TRUE(decoded);
        EXPECT_EQ(issues.kills_without_player_killer, 1u);
        EXPECT_EQ(issues.kills_without_victim, 2u);
        ASSERT_EQ(issues.positions.size(), 2u);
        EXPECT_EQ(issues.positions[0].item, 2u);
        EXPECT_EQ(issues.positions[1].item, 1u);
        const Result<std::string> encoded = encode_kills(*decoded.value(), MAX_JSON_BYTES);
        ASSERT_TRUE(encoded);
        EXPECT_EQ(*encoded.value(), expected);
        const Result<KillRecords> reloaded = decode_kills(expected);
        ASSERT_TRUE(reloaded);
        const Result<std::string> repeated = encode_kills(*reloaded.value(), MAX_JSON_BYTES);
        ASSERT_TRUE(repeated);
        EXPECT_EQ(*repeated.value(), expected);

        KillRecords zero_victim = *reloaded.value();
        zero_victim.entries[1].victim.emplace(0u);
        EXPECT_FALSE(encode_kills(zero_victim, MAX_JSON_BYTES));
        EXPECT_FALSE(measure_kills(zero_victim, MAX_JSON_BYTES));
    }

    TEST(KillCodec, RefusesABlankRowInEveryForm)
    {
        const std::string blank_row(24, '\0');
        DecodeIssues issues;
        const Result<KillRecords> decoded = decode_legacy_kills(EARLY + blank_row, &issues);
        ASSERT_NE(decoded.error(), nullptr);
        EXPECT_EQ(*decoded.error(), CodecError::INVALID_RECORD);
        EXPECT_EQ(issues.kills_without_player_killer, 0u);
        EXPECT_EQ(issues.kills_without_victim, 0u);
        ASSERT_EQ(issues.details.size(), 1u);
        const DecodeIssue& issue = issues.details.front();
        EXPECT_EQ(issue.source.item, 2u);
        EXPECT_EQ(issue.source.offset, 24u);
        EXPECT_EQ(issue.field, DecodeField::RECORD);
        EXPECT_EQ(issue.reason, DecodeReason::INVALID_VALUE);

        constexpr std::string_view BLANK_JSON = R"({"schema_version":1,"entries":[{"occurred_at":0,"killer_level":0,"victim_level":0,"killer_points":0,"victim_points":0}]})";
        EXPECT_FALSE(decode_kills(BLANK_JSON));
        KillRecords records;
        records.entries.emplace_back();
        EXPECT_FALSE(encode_kills(records, MAX_JSON_BYTES));
        EXPECT_FALSE(measure_kills(records, MAX_JSON_BYTES));
    }

    TEST(KillCodec, ReportsOriginalFieldBeforeSorting)
    {
        // One ID in the third row to set to -1.
        struct BadId {
            std::size_t offset; // Byte of the ID in the file.
            DecodeField field; // Field the refusal must name.
        };
        constexpr BadId BAD_IDS[] = {
            { 52, DecodeField::KILLER },
            { 56, DecodeField::VICTIM }
        };
        for (const BadId& bad_id : BAD_IDS) {
            std::string bytes = WIDE + EARLY + EARLY;
            bytes.replace(bad_id.offset, 4, 4, '\xff');
            DecodeIssues issues;
            const Result<KillRecords> failure = decode_legacy_kills(bytes, &issues);
            ASSERT_NE(failure.error(), nullptr);
            EXPECT_EQ(*failure.error(), CodecError::INVALID_RECORD);
            EXPECT_EQ(failure.value(), nullptr);
            ASSERT_EQ(issues.details.size(), 1u);
            const DecodeIssue& issue = issues.details.front();
            EXPECT_EQ(issue.source.item, 3u);
            EXPECT_EQ(issue.source.offset, bad_id.offset);
            EXPECT_EQ(issue.field, bad_id.field);
            EXPECT_EQ(issue.reason, DecodeReason::NEGATIVE_ID);
            EXPECT_TRUE(issues.positions.empty());
            EXPECT_FALSE(decode_legacy_kills(bytes));
        }
    }

    TEST(KillCodec, ContinuesAcrossBadFieldsAndCountsSuppressedFailures)
    {
        // Killer and victim -1.
        std::string bad_row(24, '\0');
        bad_row.replace(4, 8, 8, '\xff');
        const std::string bytes = bad_row + EARLY + bad_row;
        DecodeIssues issues(3);
        EXPECT_FALSE(decode_legacy_kills(bytes, &issues));
        EXPECT_TRUE(issues.complete);
        EXPECT_EQ(issues.observed, 4u);
        ASSERT_EQ(issues.details.size(), 3u);
        EXPECT_EQ(issues.details[0].source.offset, 4u);
        EXPECT_EQ(issues.details[1].source.offset, 8u);
        EXPECT_EQ(issues.details[2].source.offset, 52u);
        DecodeIssues suppressed(0);
        EXPECT_FALSE(decode_legacy_kills(bytes, &suppressed));
        EXPECT_EQ(suppressed.observed, 4u);
        EXPECT_TRUE(suppressed.details.empty());
    }

    TEST(KillCodec, RejectsEveryPartialTailWithoutReturningAPrefix)
    {
        EXPECT_TRUE(decode_legacy_kills(""));
        for (std::size_t length = 1; length < 24; ++length) {
            DecodeIssues issues;
            const std::string partial = WIDE + EARLY.substr(0, length);
            const Result<KillRecords> truncated = decode_legacy_kills(partial, &issues);
            ASSERT_NE(truncated.error(), nullptr);
            EXPECT_EQ(*truncated.error(), CodecError::MALFORMED);
            EXPECT_FALSE(issues.complete);
            ASSERT_EQ(issues.details.size(), 1u);
            EXPECT_EQ(issues.details.front().source.item, 2u);
            EXPECT_EQ(issues.details.front().source.offset, 24u);
            EXPECT_TRUE(issues.positions.empty());
        }
    }

    TEST(KillCodec, RetainsExpiredHistoryAndOrdersTiesWithoutChangingInput)
    {
        // The legacy boot test's four rows with the reference time fixed at four days.
        const std::string recent = "\x80\x51\x01\x00\x01\x02\x00\x00\x2a\x00\x00\x00\x07\x01\x00\x00\xf4\x01\x00\x00\x9c\xff\xff\xff"s;
        const std::string expired = "\x00\x00\x00\x00\x2a\x00\x00\x00\x01\x02\x00\x00\x07\x01\x00\x00\x84\x03\x00\x00\x38\xff\xff\xff"s;
        const std::string zero_recent = "\x00\x46\x05\x00\x2a\x00\x00\x00\x01\x02\x00\x00\x00\x02\x00\x00\x2c\x01\x00\x00\x9c\xff\xff\xff"s;
        const std::string zero_expired = "\x80\xf4\x03\x00\x01\x02\x00\x00\x2a\x00\x00\x00\x00\x02\x00\x00\x2c\x01\x00\x00\x9c\xff\xff\xff"s;
        const Result<KillRecords> decoded = decode_legacy_kills(recent + expired + zero_recent + zero_expired);
        ASSERT_TRUE(decoded);
        KillRecords records = *decoded.value();
        std::vector<persistence_dto::PkillRecord>& entries = records.entries;
        ASSERT_EQ(entries.size(), 4u);
        EXPECT_EQ(entries[0].occurred_at, 0);
        EXPECT_EQ(entries[0].killer_points, 900);
        EXPECT_EQ(entries[0].victim_points, -200);
        EXPECT_EQ(entries[1].occurred_at, 86400);
        EXPECT_EQ(entries[1].killer_level, 7);
        EXPECT_EQ(entries[2].occurred_at, 259200);
        EXPECT_EQ(entries[2].killer_level, 0);
        EXPECT_EQ(entries[3].occurred_at, 345600);
        entries[0].occurred_at = 86400;
        entries.push_back(entries[1]);
        entries.push_back(entries[2]);
        entries.back().occurred_at = -10;
        const Result<std::string> saved = encode_kills(records, MAX_JSON_BYTES);
        ASSERT_TRUE(saved);
        EXPECT_EQ(entries.back().occurred_at, -10);
        const Result<KillRecords> loaded = decode_kills(*saved.value());
        ASSERT_TRUE(loaded);
        const KillRecords& loaded_records = *loaded.value();
        const std::vector<persistence_dto::PkillRecord>& sorted = loaded_records.entries;
        ASSERT_EQ(sorted.size(), 6u);
        EXPECT_EQ(sorted[0].occurred_at, -10);
        EXPECT_EQ(sorted[1].killer_points, 900);
        EXPECT_EQ(sorted[2].killer_points, 500);
        EXPECT_EQ(sorted[3].killer_points, 500);
        const Result<std::string> repeated = encode_kills(loaded_records, MAX_JSON_BYTES);
        ASSERT_TRUE(repeated);
        EXPECT_EQ(*repeated.value(), *saved.value());
    }

    TEST(KillCodec, ChecksPortableLevelsAndSortsJsonWithFullWidthIds)
    {
        constexpr std::string_view LATE = R"({"killer":18446744073709551615,"victim":4294967297,"occurred_at":2147483648,"killer_level":255,"victim_level":1,"killer_points":12,"victim_points":-7})";
        const std::string bytes = R"({"schema_version":1,"entries":[)"s + std::string(LATE) + "," + std::string(FIRST) + "]}";
        const Result<KillRecords> result = decode_kills(bytes);
        ASSERT_TRUE(result);
        KillRecords records = *result.value();
        ASSERT_EQ(records.entries.size(), 2u);
        EXPECT_EQ(records.entries[1].killer, domain_ids::PersistentId { std::numeric_limits<std::uint64_t>::max() });
        EXPECT_EQ(records.entries[1].victim, domain_ids::PersistentId { 4294967297ULL });
        std::string invalid = bytes;
        const std::size_t level_position = invalid.find("255");
        invalid.replace(level_position, 3, "256");
        const Result<KillRecords> refused = decode_kills(invalid);
        EXPECT_FALSE(refused);
        records.entries[0].victim_level = -1;
        EXPECT_FALSE(encode_kills(records, MAX_JSON_BYTES));
        EXPECT_FALSE(measure_kills(records, MAX_JSON_BYTES));
    }

    TEST(KillCodec, EnforcesTheCollectionCeiling)
    {
        std::string bytes;
        for (std::size_t count = 0; count < MAX_ENTRIES; ++count) {
            bytes += EARLY;
        }
        EXPECT_TRUE(decode_legacy_kills(bytes));
        bytes += EARLY;
        DecodeIssues issues;
        EXPECT_FALSE(decode_legacy_kills(bytes, &issues));
        EXPECT_FALSE(issues.complete);
    }
} // namespace
} // namespace rots::persistence_codec
