#include "rots/persistence_codec/ban_codec.h"
#include "rots/persistence_codec/operational_limits.h"
#include <gtest/gtest.h>
#include <string>
#include <string_view>

namespace rots::persistence_codec {
namespace {
    // Expects decode_legacy_bans to reject input with the given error and issue details,
    // both with and without a diagnostics collector.
    void expect_legacy_error(std::string_view input, CodecError error, DecodeField field,
        DecodeReason reason, std::size_t group, std::size_t offset)
    {
        DecodeIssues issues;
        const Result<BanRecords> decoded = decode_legacy_bans(input, &issues);
        ASSERT_FALSE(decoded);
        EXPECT_EQ(*decoded.error(), error);
        EXPECT_EQ(decoded.value(), nullptr);
        EXPECT_TRUE(issues.positions.empty());
        ASSERT_EQ(issues.details.size(), 1u);
        const DecodeIssue& issue = issues.details.front();
        EXPECT_EQ(issue.source.item, group);
        EXPECT_EQ(issue.source.offset, offset);
        EXPECT_EQ(issue.field, field);
        EXPECT_EQ(issue.reason, reason);
        const Result<BanRecords> silent = decode_legacy_bans(input);
        ASSERT_FALSE(silent);
        EXPECT_EQ(*silent.error(), error);
    }

    // Expects both measure_bans and encode_bans to reject records as invalid.
    void expect_invalid_save(const BanRecords& records)
    {
        const Result<std::size_t> measured = measure_bans(records, MAX_JSON_BYTES);
        ASSERT_FALSE(measured);
        EXPECT_EQ(*measured.error(), CodecError::INVALID_RECORD);
        const Result<std::string> encoded = encode_bans(records, MAX_JSON_BYTES);
        ASSERT_FALSE(encoded);
        EXPECT_EQ(*encoded.error(), CodecError::INVALID_RECORD);
    }
} // namespace

TEST(BanCodec, SortsDatesWithoutChangingRestrictions)
{
    DecodeIssues issues;
    const Result<BanRecords> decoded = decode_legacy_bans(
        "all EDGE.net\v+2147483647 Ada\r\nnew\t.net -2147483648 Zoe\fselect EDGE.net -2147483648 Bob",
        &issues);
    ASSERT_TRUE(decoded);
    const std::vector<persistence_dto::BanRecord>& entries = decoded.value()->entries;
    ASSERT_EQ(entries.size(), 3u);
    EXPECT_EQ(entries[0].site, ".net");
    EXPECT_EQ(entries[0].actor, "Zoe");
    EXPECT_EQ(entries[0].created_at, -2147483648LL);
    EXPECT_EQ(entries[0].level, 1);
    EXPECT_EQ(entries[1].site, "EDGE.net");
    EXPECT_EQ(entries[1].actor, "Bob");
    EXPECT_EQ(entries[1].created_at, -2147483648LL);
    EXPECT_EQ(entries[1].level, 2);
    EXPECT_EQ(entries[2].site, "EDGE.net");
    EXPECT_EQ(entries[2].actor, "Ada");
    EXPECT_EQ(entries[2].created_at, 2147483647LL);
    EXPECT_EQ(entries[2].level, 3);
    EXPECT_EQ(issues.observed, 0u);
    ASSERT_EQ(issues.positions.size(), 3u);
    EXPECT_EQ(issues.positions[0].item, 2u);
    EXPECT_EQ(issues.positions[0].offset, 30u);
    EXPECT_EQ(issues.positions[1].item, 3u);
    EXPECT_EQ(issues.positions[1].offset, 55u);
    EXPECT_EQ(issues.positions[2].item, 1u);
    EXPECT_EQ(issues.positions[2].offset, 0u);
}

TEST(BanCodec, KeepsDuplicatesAndInputOrderWhenCreationTimesTie)
{
    const Result<BanRecords> decoded = decode_legacy_bans("new Zebra 10 Eve select Alpha 10 Bob new Zebra 10 Eve all Late 5 Ada");
    ASSERT_TRUE(decoded);
    const std::vector<persistence_dto::BanRecord>& entries = decoded.value()->entries;
    ASSERT_EQ(entries.size(), 4u);
    EXPECT_EQ(entries[0].site, "Late");
    EXPECT_EQ(entries[1].site, "Zebra");
    EXPECT_EQ(entries[2].site, "Alpha");
    EXPECT_EQ(entries[3].site, "Zebra");
}

TEST(BanCodec, ReportsOriginalGroupsEvenAcrossLinesAndCapsOnlyDetails)
{
    constexpr std::string_view INPUT = "new ok 7 Ada\nno\nx 0 Bob all last 8x Eve";
    for (const unsigned int limit : { 0u, 1u, 2u }) {
        DecodeIssues issues(limit);
        const Result<BanRecords> decoded = decode_legacy_bans(INPUT, &issues);
        ASSERT_FALSE(decoded);
        EXPECT_EQ(*decoded.error(), CodecError::INVALID_RECORD);
        EXPECT_TRUE(issues.complete);
        EXPECT_TRUE(issues.positions.empty());
        EXPECT_EQ(issues.observed, 2u);
        ASSERT_EQ(issues.details.size(), limit);
        if (limit > 0) {
            EXPECT_EQ(issues.details[0].source.item, 2u);
            EXPECT_EQ(issues.details[0].source.offset, 13u);
            EXPECT_EQ(issues.details[0].field, DecodeField::LEVEL);
        }

        if (limit > 1) {
            EXPECT_EQ(issues.details[1].source.item, 3u);
            EXPECT_EQ(issues.details[1].source.offset, 33u);
            EXPECT_EQ(issues.details[1].field, DecodeField::DATE);
        }
    }
}

TEST(BanCodec, RejectsIncompleteOrInvalidTailsWithoutKeepingThePrefix)
{
    constexpr CodecError INVALID = CodecError::INVALID_RECORD;
    constexpr DecodeReason BAD_VALUE = DecodeReason::INVALID_VALUE;
    expect_legacy_error("new ok 7 Ada\nselect x 2 ", CodecError::MALFORMED,
        DecodeField::ACTOR, DecodeReason::TRUNCATED, 2, 24);
    expect_legacy_error("new ok 7 Ada\nALL x 8 Eve", INVALID, DecodeField::LEVEL, BAD_VALUE, 2, 13);
    for (const std::string_view date : { "2147483648", "-2147483649", "+-2", "+", "1.2", "1e3", "0x1" }) {
        SCOPED_TRACE(date);
        const std::string input = "new ok 7 Ada\nall x " + std::string(date) + " Eve";
        expect_legacy_error(input, INVALID, DecodeField::DATE, BAD_VALUE, 2, 19);
    }
    expect_legacy_error("all x 000000000001 Eve", INVALID, DecodeField::DATE, DecodeReason::LIMIT, 1, 6);
    using namespace std::string_view_literals;
    expect_legacy_error("all a\0b 0 Eve"sv, INVALID, DecodeField::SITE, BAD_VALUE, 1, 4);
    expect_legacy_error("all x 0 A\0b"sv, INVALID, DecodeField::ACTOR, BAD_VALUE, 1, 8);
}

TEST(BanCodec, BoundsFieldsBeforeCopyingAndPreservesOpaqueBytes)
{
    const std::string site(50, '\xff');
    const std::string actor(12, 'Z');
    const Result<BanRecords> decoded = decode_legacy_bans("new " + site + " 0 " + actor);
    ASSERT_TRUE(decoded);
    ASSERT_EQ(decoded.value()->entries.size(), 1u);
    EXPECT_EQ(decoded.value()->entries.front().site, site);
    EXPECT_EQ(decoded.value()->entries.front().actor, actor);
    expect_legacy_error("new " + site + "x 0 Ada", CodecError::INVALID_RECORD, DecodeField::SITE, DecodeReason::LIMIT, 1, 4);
    expect_legacy_error("new x 0 " + actor + "x", CodecError::INVALID_RECORD, DecodeField::ACTOR, DecodeReason::LIMIT, 1, 8);
}

TEST(BanCodec, BoundsFileAndGroupCountsIndependently)
{
    std::string input(8 * 1024 * 1024, ' ');
    const Result<BanRecords> empty = decode_legacy_bans(input);
    ASSERT_TRUE(empty);
    EXPECT_TRUE(empty.value()->entries.empty());
    input.push_back(' ');
    DecodeIssues issues;
    const Result<BanRecords> oversized = decode_legacy_bans(input, &issues);
    EXPECT_FALSE(oversized);
    EXPECT_FALSE(issues.complete);
    ASSERT_EQ(issues.details.size(), 1u);
    EXPECT_EQ(issues.details[0].field, DecodeField::FILE_SIZE);
    EXPECT_EQ(issues.details[0].reason, DecodeReason::LIMIT);
    input.clear();
    for (std::size_t group = 0; group < 32'768; ++group) {
        input += "all x 0 a ";
    }

    const Result<BanRecords> full = decode_legacy_bans(input);
    ASSERT_TRUE(full);
    EXPECT_EQ(full.value()->entries.size(), 32'768u);
    input += "all x 0 a";
    expect_legacy_error(input, CodecError::INVALID_RECORD, DecodeField::RECORD, DecodeReason::LIMIT, 32'769, 327'680);
}

TEST(BanCodec, SortsBothPortableDirectionsAndCountsExactCanonicalBytes)
{
    constexpr std::string_view CANONICAL = R"({"schema_version":1,"entries":[{"site_hex":"5a","actor_hex":"ff","level":3,"created_at":-1},{"site_hex":"41","actor_hex":"42","level":1,"created_at":-1},{"site_hex":"58","actor_hex":"59","level":2,"created_at":4294967298}]})";
    BanRecords input;
    input.entries = { { "X", "Y", 2, 4294967298LL }, { "Z", "\xff", 3, -1 }, { "A", "B", 1, -1 } };
    const Result<std::size_t> measured = measure_bans(input, CANONICAL.size());
    ASSERT_TRUE(measured);
    EXPECT_EQ(*measured.value(), CANONICAL.size());
    const Result<std::string> encoded = encode_bans(input, CANONICAL.size());
    ASSERT_TRUE(encoded);
    EXPECT_EQ(*encoded.value(), CANONICAL);
    EXPECT_EQ(input.entries.front().site, "X");
    const std::size_t short_limit = CANONICAL.size() - 1;
    const Result<std::string> too_short_encoded = encode_bans(input, short_limit);
    EXPECT_FALSE(too_short_encoded);
    const Result<std::size_t> too_short_measured = measure_bans(input, short_limit);
    EXPECT_FALSE(too_short_measured);
    const Result<BanRecords> decoded = decode_bans(R"({"entries":[{"level":2,"site_hex":"58","created_at":4294967298,"actor_hex":"59"},{"site_hex":"5a","actor_hex":"ff","level":3,"created_at":-1},{"site_hex":"41","actor_hex":"42","level":1,"created_at":-1}],"schema_version":1})");
    ASSERT_TRUE(decoded);
    ASSERT_EQ(decoded.value()->entries.size(), 3u);
    EXPECT_EQ(decoded.value()->entries[0].site, "Z");
    EXPECT_EQ(decoded.value()->entries[1].site, "A");
    EXPECT_EQ(decoded.value()->entries[2].site, "X");
    const Result<std::string> again = encode_bans(*decoded.value(), MAX_JSON_BYTES);
    ASSERT_TRUE(again);
    EXPECT_EQ(*again.value(), CANONICAL);
}

TEST(BanCodec, MaintainsBothTieGroupsAcrossImportsAndSubsequentAppends)
{
    constexpr std::string_view LEGACY = "all A 30 z all B 10 z all C 20 z all D 20 z all E 30 z";
    constexpr std::string_view UNSORTED = R"({"schema_version":1,"entries":[)"
                                          R"({"site_hex":"41","actor_hex":"7a","level":3,"created_at":30},)"
                                          R"({"site_hex":"42","actor_hex":"7a","level":3,"created_at":10},)"
                                          R"({"site_hex":"43","actor_hex":"7a","level":3,"created_at":20},)"
                                          R"({"site_hex":"44","actor_hex":"7a","level":3,"created_at":20},)"
                                          R"({"site_hex":"45","actor_hex":"7a","level":3,"created_at":30}]})";
    const Result<BanRecords> imported = decode_legacy_bans(LEGACY);
    ASSERT_TRUE(imported);
    const Result<BanRecords> portable = decode_bans(UNSORTED);
    ASSERT_TRUE(portable);
    const auto sites = [](const BanRecords& records) -> std::string {
        std::string labels;
        labels.reserve(records.entries.size());
        for (const persistence_dto::BanRecord& entry : records.entries) {
            labels += entry.site;
        }
        return labels;
    };
    const std::string imported_sites = sites(*imported.value());
    EXPECT_EQ(imported_sites, "BCDAE");
    ASSERT_EQ(portable.value()->entries.size(), 5u);
    const std::string portable_sites = sites(*portable.value());
    ASSERT_EQ(portable_sites, "BCDAE");
    BanRecords updated = *portable.value();
    const persistence_dto::BanRecord duplicate = updated.entries[1];
    updated.entries.push_back(duplicate);
    updated.entries.push_back({ "F", "z", 3, 5 });
    updated.entries.push_back({ "G", "z", 3, 20 });
    const Result<std::string> encoded = encode_bans(updated, MAX_JSON_BYTES);
    ASSERT_TRUE(encoded);
    const Result<std::string> repeated = encode_bans(updated, MAX_JSON_BYTES);
    ASSERT_TRUE(repeated);
    EXPECT_EQ(*repeated.value(), *encoded.value());
    const std::string updated_sites = sites(updated);
    EXPECT_EQ(updated_sites, "BCDAECFG");
    const Result<BanRecords> loaded = decode_bans(*encoded.value());
    ASSERT_TRUE(loaded);
    const std::string loaded_sites = sites(*loaded.value());
    EXPECT_EQ(loaded_sites, "FBCDCGAE");
}

TEST(BanCodec, RejectsOutOfDomainRestrictionsOnLoadSaveAndMeasurement)
{
    for (const char* const field : { R"("site_hex":"","actor_hex":"41","level":1)", R"("site_hex":"20","actor_hex":"41","level":2)", R"("site_hex":"41","actor_hex":"09","level":3)", R"("site_hex":"41","actor_hex":"42","level":0)", R"("site_hex":"41","actor_hex":"42","level":4)" }) {
        const std::string document = std::string(R"({"schema_version":1,"entries":[{"created_at":1,)") + field + "}]}";
        const Result<BanRecords> decoded = decode_bans(document);
        ASSERT_FALSE(decoded);
        EXPECT_EQ(*decoded.error(), CodecError::INVALID_RECORD);
    }
    BanRecords records;
    records.entries.push_back({ "site", "Ada", 1, 0 });
    persistence_dto::BanRecord& entry = records.entries.front();
    entry.level = 4;
    expect_invalid_save(records);
    entry.level = 1;
    entry.site = "ab\vcd";
    expect_invalid_save(records);
    entry.site = "site";
    entry.actor.clear();
    expect_invalid_save(records);
}
} // namespace rots::persistence_codec
