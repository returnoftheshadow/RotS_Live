#include "rots/catalog_exporters/object_catalog.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <limits>
#include <sstream>
#include <streambuf>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rots::catalog_exporters {
namespace {

    using domain_ids::ObjVnum;
    using persistence_dto::WorldObjDef;
    using ReportResult = outcome::Outcome<CatalogReport, CatalogFailure>;
    using SelectionResult = outcome::Outcome<CatalogSelection, CatalogFailure>;

    // Records every progress callback so tests can assert exact order, counts and appendix silence.
    class RecordingProgress final : public CatalogProgress {
    public:
        void begin_table(std::string_view title) override
        {
            events.push_back("begin:" + std::string(title));
        }

        void row(ObjVnum number, std::size_t position) override
        {
            events.push_back("row:" + std::to_string(number.value()) + "@" + std::to_string(position));
        }

        void end_table(std::string_view title, std::size_t count) override
        {
            events.push_back("end:" + std::string(title) + "=" + std::to_string(count));
        }

        // Recorded callback events in invocation order.
        std::vector<std::string> events;
    };

    // Streambuf that accepts at most byte_limit bytes before rejecting further writes.
    class FailingStreambuf final : public std::streambuf {
    public:
        // Constructs a buffer that fails writes once byte_limit bytes have been consumed.
        explicit FailingStreambuf(std::size_t byte_limit)
            : remaining(byte_limit)
        {
        }

    protected:
        int_type overflow(int_type character) override
        {
            if (traits_type::eq_int_type(character, traits_type::eof())) {
                return traits_type::not_eof(character);
            }

            if (remaining == 0) {
                return traits_type::eof();
            }
            --remaining;
            return character;
        }

        std::streamsize xsputn(const char*, std::streamsize count) override
        {
            if (count <= 0) {
                return 0;
            }
            const auto wanted = static_cast<std::size_t>(count);
            const std::size_t accepted = std::min(wanted, remaining);
            remaining -= accepted;
            return static_cast<std::streamsize>(accepted);
        }

    private:
        // Remaining byte capacity before writes fail.
        std::size_t remaining = 0;
    };

    // Builds a minimal object definition for catalog tests.
    WorldObjDef make_item(std::int32_t vnum, std::int32_t type, std::string short_desc)
    {
        WorldObjDef item;
        item.number = ObjVnum { vnum };
        item.type = type;
        item.short_description = std::move(short_desc);
        return item;
    }

    TEST(ObjectCatalog, SelectTablesMatchesLegacyKeywordAndStopSemantics)
    {
        for (const std::string_view empty : { "", "   ", "the on at", "weap", "unknown", "'" }) {
            const SelectionResult result = select_tables(empty);
            ASSERT_FALSE(result) << empty;
            EXPECT_EQ(result.error()->category, CatalogError::INVALID_SELECTION);
            EXPECT_FALSE(result.error()->ordinal.has_value());
        }

        const SelectionResult weapon = select_tables("WeApOn");
        ASSERT_TRUE(weapon);
        EXPECT_EQ(weapon.value()->matches, 1u);
        EXPECT_EQ(weapon.value()->keys.size(), 12u);

        const SelectionResult slash_2h = select_tables("slash 2h");
        ASSERT_TRUE(slash_2h);
        EXPECT_EQ(slash_2h.value()->matches, 7u);
        ASSERT_EQ(slash_2h.value()->keys.size(), 1u);

        const SelectionResult two_handed = select_tables("2h");
        ASSERT_TRUE(two_handed);
        EXPECT_EQ(two_handed.value()->matches, 6u);
        EXPECT_EQ(two_handed.value()->keys.size(), 6u);

        const SelectionResult key_dup = select_tables("key unknown KEY");
        ASSERT_TRUE(key_dup);
        EXPECT_EQ(key_dup.value()->matches, 2u);
        EXPECT_EQ(key_dup.value()->keys.size(), 1u);

        const SelectionResult weapon_all = select_tables("weapon all");
        ASSERT_TRUE(weapon_all);
        EXPECT_EQ(weapon_all.value()->matches, 1u);
        EXPECT_EQ(weapon_all.value()->keys.size(), 47u);

        const SelectionResult all_weapon = select_tables("all weapon");
        ASSERT_TRUE(all_weapon);
        EXPECT_EQ(all_weapon.value()->matches, 0u);
        EXPECT_EQ(all_weapon.value()->keys.size(), 47u);

        const SelectionResult filled = select_tables(" THE key\tfrom the  LEVER ");
        ASSERT_TRUE(filled);
        EXPECT_EQ(filled.value()->matches, 2u);
        EXPECT_EQ(filled.value()->keys.size(), 2u);

        const SelectionResult quoted = select_tables("key ' all");
        ASSERT_TRUE(quoted);
        EXPECT_EQ(quoted.value()->matches, 1u);
        EXPECT_EQ(quoted.value()->keys.size(), 1u);
    }

    TEST(ObjectCatalog, RendersExactWeaponSkinKeyAndProblemHtmlWithCleanProgress)
    {
        WorldObjDef base = make_item(4512, 5, "text 4512");
        base.cost = 100;
        base.material = 4;
        base.weight = 5;
        base.values[0] = 7;
        base.values[3] = 2;
        base.affects[0] = { 18, 2 };

        WorldObjDef skin_own = make_item(4513, 5, "text 4513");
        skin_own.skin_base = 4512;
        skin_own.cost = 250;
        skin_own.material = 4;

        WorldObjDef skin = make_item(4514, 5, "text 4514");
        skin.skin_base = 4512;
        skin.cost = 100;
        skin.material = 4;

        WorldObjDef key = make_item(4600, 18, "text 4600");

        const std::vector<WorldObjDef> items { base, skin_own, skin, key };
        const SelectionResult selection = select_tables("all");
        ASSERT_TRUE(selection);

        std::ostringstream out;
        RecordingProgress progress;
        const ReportResult report = render_objects(items, *selection.value(), out, &progress);
        ASSERT_TRUE(report);
        EXPECT_EQ(report.value()->tables, 2u);
        EXPECT_EQ(report.value()->entries, 4u);
        EXPECT_TRUE(report.value()->problems.empty());
        const std::string html = out.str();
        EXPECT_NE(html.find("<TD> whip </TD>"), std::string::npos);
        EXPECT_NE(html.find("<TD> 1.8 </TD>"), std::string::npos);
        EXPECT_NE(html.find("&nbsp;&nbsp;- text 4513 <I>(#4512)</I>"), std::string::npos);
        EXPECT_NE(html.find("+2 OB"), std::string::npos);

        const std::vector<std::string> expected_events {
            "begin:One-handed Whips and Flails",
            "row:4512@1",
            "row:4513@2",
            "row:4514@3",
            "end:One-handed Whips and Flails=3",
            "begin:Keys",
            "row:4600@1",
            "end:Keys=1"
        };
        EXPECT_EQ(progress.events, expected_events);

        // Problem parent with one visible skin and one gizmo skin produces zero appendix events.
        std::vector<WorldObjDef> broken_items = items;
        broken_items[0].values[2] = 12;
        broken_items[2].short_description = "gizmo";
        std::ostringstream broken_out;
        RecordingProgress broken_progress;
        const ReportResult broken_report = render_objects(
            broken_items, *selection.value(), broken_out, &broken_progress);
        ASSERT_TRUE(broken_report);
        EXPECT_EQ(broken_report.value()->tables, 1u);
        EXPECT_EQ(broken_report.value()->entries, 1u);
        ASSERT_EQ(broken_report.value()->problems.size(), 1u);
        EXPECT_EQ(broken_report.value()->problems[0].value(), 4512);
        const std::string broken_html = broken_out.str();
        EXPECT_NE(broken_html.find("bulk 12 fits no one- or two-handed table"), std::string::npos);
        EXPECT_NE(broken_html.find("skin of 4512"), std::string::npos);
        EXPECT_EQ(broken_html.find("4514"), std::string::npos);

        const std::vector<std::string> expected_broken_events {
            "begin:Keys",
            "row:4600@1",
            "end:Keys=1"
        };
        EXPECT_EQ(broken_progress.events, expected_broken_events);
    }

    TEST(ObjectCatalog, HandlesSpecialItemTypesRedFallbacksAndRepeatedRunsWithoutStateLeak)
    {
        WorldObjDef light = make_item(10, 1, "lantern");
        light.values[2] = -1;
        light.flags = 1 << 6;

        WorldObjDef lever = make_item(20, 25, "rusted lever");
        lever.values[0] = 300;
        lever.values[1] = 9;
        lever.material = 99;

        WorldObjDef armor = make_item(30, 9, "helm");
        armor.wear = 16;
        armor.level = 10;
        armor.weight = 40;
        armor.values[1] = 0;
        armor.values[2] = 2;
        armor.values[3] = 5;

        WorldObjDef bad_armor = make_item(40, 9, "mystery pad");
        bad_armor.wear = 0;

        WorldObjDef bow = make_item(50, 5, "short bow");
        bow.level = 12;
        bow.values[0] = 5;
        bow.values[2] = 2;
        bow.values[3] = 13;

        WorldObjDef zero_weight = make_item(60, 5, "light whip");
        zero_weight.weight = 0;
        zero_weight.values[3] = 2;
        zero_weight.affects[0] = { 18, -3 };

        const std::vector<WorldObjDef> items { light, lever, armor, bad_armor, bow, zero_weight };
        const SelectionResult all = select_tables("all");
        const SelectionResult lever_only = select_tables("lever");
        ASSERT_TRUE(all);
        ASSERT_TRUE(lever_only);

        std::ostringstream first;
        const ReportResult first_report = render_objects(items, *all.value(), first, nullptr);
        ASSERT_TRUE(first_report);
        const std::string first_html = first.str();
        EXPECT_NE(first_html.find(" BGCOLOR=33033>\n         <TD> 10 </TD>"), std::string::npos);
        EXPECT_NE(first_html.find("<TD> Infinite </TD>         <TD> 0 </TD>"), std::string::npos);
        EXPECT_NE(first_html.find("<FONT COLOR=RED> 9 </FONT>"), std::string::npos);
        EXPECT_NE(first_html.find("<FONT COLOR=RED> 99 </FONT>"), std::string::npos);
        EXPECT_NE(first_html.find("wear flags 0 fit no armor table"), std::string::npos);
        EXPECT_NE(first_html.find("<TD> pound </TD>"), std::string::npos);
        EXPECT_NE(first_html.find("<TD> 1.1 </TD>"), std::string::npos);
        EXPECT_NE(first_html.find("-3 OB"), std::string::npos);
        EXPECT_EQ(items[5].weight, 0);

        std::ostringstream second;
        const ReportResult second_report = render_objects(items, *lever_only.value(), second, nullptr);
        ASSERT_TRUE(second_report);
        EXPECT_EQ(second_report.value()->tables, 1u);
        EXPECT_EQ(second_report.value()->entries, 1u);
        EXPECT_TRUE(second_report.value()->problems.empty());
        const std::string second_html = second.str();
        EXPECT_EQ(second_html.find("Problem Objects"), std::string::npos);

        std::ostringstream third;
        const ReportResult third_report = render_objects(items, *all.value(), third, nullptr);
        ASSERT_TRUE(third_report);
        EXPECT_EQ(third.str(), first_html);
    }

    TEST(ObjectCatalog, GroupsDuplicateVnumSkinsWithMidpointResolvedParent)
    {
        constexpr int RING_COUNT = 12;
        std::vector<WorldObjDef> objects;
        objects.reserve(RING_COUNT);
        for (int index = 0; index < RING_COUNT; ++index) {
            WorldObjDef ring = make_item(5000 + index, 26, "ring " + std::to_string(index));
            ring.values[0] = 100 + index;
            objects.push_back(std::move(ring));
        }
        objects[5].number = ObjVnum { 5004 };
        objects[5].level = 20;
        objects[6].skin_base = 5004;
        objects[11].skin_base = 9999;

        const SelectionResult keyring = select_tables("keyring");
        ASSERT_TRUE(keyring);

        std::ostringstream out;
        RecordingProgress progress;
        const ReportResult report = render_objects(objects, *keyring.value(), out, &progress);
        ASSERT_TRUE(report);
        EXPECT_EQ(report.value()->tables, 1u);
        EXPECT_EQ(report.value()->entries, 11u);
        EXPECT_EQ(progress.events.size(), 13u);
        EXPECT_EQ(progress.events[1], "row:5004@1");
        EXPECT_EQ(progress.events[2], "row:5006@2");
        EXPECT_EQ(progress.events[11], "row:5010@11");
        const std::string html = out.str();
        EXPECT_EQ(html.find("ring 11"), std::string::npos);
    }

    TEST(ObjectCatalog, RejectsUnsupportedObjectsBadSelectionKeysAndFailingStreams)
    {
        CatalogSelection bad_selection;
        bad_selection.keys.push_back(999);
        std::ostringstream out;
        const ReportResult bad_key = render_objects({ }, bad_selection, out, nullptr);
        ASSERT_FALSE(bad_key);
        EXPECT_EQ(bad_key.error()->category, CatalogError::INVALID_SELECTION);

        CatalogSelection dup_selection;
        dup_selection.keys = { 38, 38 };
        std::ostringstream dup_out;
        const ReportResult dup_err = render_objects({ }, dup_selection, dup_out, nullptr);
        ASSERT_FALSE(dup_err);
        EXPECT_EQ(dup_err.error()->category, CatalogError::INVALID_SELECTION);

        CatalogSelection unordered_selection;
        unordered_selection.keys = { 38, 1 };
        std::ostringstream unordered_out;
        const ReportResult unordered_err = render_objects({ }, unordered_selection, unordered_out, nullptr);
        ASSERT_FALSE(unordered_err);
        EXPECT_EQ(unordered_err.error()->category, CatalogError::INVALID_SELECTION);

        const SelectionResult all = select_tables("all");
        ASSERT_TRUE(all);

        // An energy regeneration of 174 gives damage 2.7; one point less would give 3.0.
        WorldObjDef sqrt_weapon = make_item(99, 5, "square root blade");
        sqrt_weapon.values[2] = 10;
        sqrt_weapon.values[3] = 11;
        sqrt_weapon.weight = 108;
        std::ostringstream sqrt_out;
        const ReportResult sqrt_report = render_objects({ sqrt_weapon }, *all.value(), sqrt_out, nullptr);
        ASSERT_TRUE(sqrt_report);
        const std::string sqrt_html = sqrt_out.str();
        EXPECT_NE(sqrt_html.find("<TD> 2.7 </TD>"), std::string::npos) << sqrt_html;

        // Sentinel affect location 40 ("\n") is skipped silently like legacy obj2html.
        WorldObjDef sentinel_aff = make_item(100, 18, "sentinel key");
        sentinel_aff.affects[0] = { 40, 5 };
        std::ostringstream sentinel_out;
        const ReportResult sentinel_report = render_objects({ sentinel_aff }, *all.value(), sentinel_out, nullptr);
        ASSERT_TRUE(sentinel_report);
        const std::string sentinel_html = sentinel_out.str();
        EXPECT_NE(sentinel_html.find("<TD ALIGN=LEFT> </TD>"), std::string::npos);

        WorldObjDef bad_affect = make_item(1, 18, "PRIVATE_TEXT");
        bad_affect.affects[0] = { 41, 5 };
        WorldObjDef good_key = make_item(11, 18, "good key");
        std::ostringstream affect_out;
        const ReportResult affect_res = render_objects({ bad_affect, good_key }, *all.value(), affect_out, nullptr);
        ASSERT_TRUE(affect_res);
        EXPECT_EQ(affect_res.value()->entries, 1u);
        ASSERT_EQ(affect_res.value()->problems.size(), 1u);
        EXPECT_EQ(affect_res.value()->problems[0].value(), 1);
        const std::string affect_html = affect_out.str();
        EXPECT_NE(affect_html.find("good key"), std::string::npos);
        EXPECT_NE(affect_html.find("affect location 41 is not supported"), std::string::npos);

        const WorldObjDef ok_key = make_item(1, 18, "ok");
        WorldObjDef bad_weapon = make_item(2, 5, "bad weapon");
        bad_weapon.weight = -100;
        bad_weapon.values[3] = 2;
        std::ostringstream weapon_out;
        const ReportResult weapon_res = render_objects(
            { ok_key, bad_weapon }, *all.value(), weapon_out, nullptr);
        ASSERT_TRUE(weapon_res);
        EXPECT_EQ(weapon_res.value()->entries, 1u);
        ASSERT_EQ(weapon_res.value()->problems.size(), 1u);
        EXPECT_EQ(weapon_res.value()->problems[0].value(), 2);
        const std::string weapon_html = weapon_out.str();
        EXPECT_NE(weapon_html.find("ok"), std::string::npos);
        EXPECT_NE(weapon_html.find("weapon weight -100 is not positive"), std::string::npos);

        // The server rates this weapon 3.3, but the page lists it as a problem.
        WorldObjDef negative_bulk = make_item(3, 5, "negative bulk");
        negative_bulk.level = 20;
        negative_bulk.values[2] = -4;
        negative_bulk.values[3] = 10;
        negative_bulk.weight = 100;
        std::ostringstream bulk_out;
        const ReportResult bulk_res = render_objects({ negative_bulk }, *all.value(), bulk_out, nullptr);
        ASSERT_TRUE(bulk_res);
        EXPECT_EQ(bulk_res.value()->problems.size(), 1u);
        const std::string bulk_html = bulk_out.str();
        EXPECT_NE(bulk_html.find("bulk -4 "), std::string::npos);

        WorldObjDef overflow_bow = make_item(3, 5, "overflow bow");
        overflow_bow.values[0] = std::numeric_limits<std::int32_t>::max();
        overflow_bow.values[2] = 5;
        overflow_bow.values[3] = 13;
        std::ostringstream bow_out;
        const ReportResult bow_res = render_objects({ overflow_bow }, *all.value(), bow_out, nullptr);
        ASSERT_TRUE(bow_res);
        ASSERT_EQ(bow_res.value()->problems.size(), 1u);
        EXPECT_EQ(bow_res.value()->problems[0].value(), 3);
        const std::string bow_html = bow_out.str();
        EXPECT_NE(bow_html.find("weapon damage cannot be calculated"), std::string::npos);

        // Extreme signed values go to Problem Objects cleanly instead of overflowing int64/int32.
        WorldObjDef extreme_weapon = make_item(4, 5, "extreme weapon");
        extreme_weapon.level = std::numeric_limits<std::int32_t>::min();
        extreme_weapon.values[0] = std::numeric_limits<std::int32_t>::min();
        extreme_weapon.values[1] = std::numeric_limits<std::int32_t>::max();
        extreme_weapon.values[2] = 2;
        extreme_weapon.values[3] = 2;
        extreme_weapon.weight = 10;
        std::ostringstream extreme_w_out;
        const ReportResult extreme_w_res = render_objects(
            { extreme_weapon }, *all.value(), extreme_w_out, nullptr);
        ASSERT_TRUE(extreme_w_res);
        ASSERT_EQ(extreme_w_res.value()->problems.size(), 1u);
        EXPECT_EQ(extreme_w_res.value()->problems[0].value(), 4);

        WorldObjDef extreme_bulk = extreme_weapon;
        extreme_bulk.values[2] = std::numeric_limits<std::int32_t>::min();
        extreme_bulk.level = 10;
        extreme_bulk.values[0] = 5;
        extreme_bulk.values[1] = 0;
        std::ostringstream extreme_b_out;
        const ReportResult extreme_b_res = render_objects(
            { extreme_bulk }, *all.value(), extreme_b_out, nullptr);
        ASSERT_TRUE(extreme_b_res); // Bad bulk goes to Problem Objects, not damage math.
        ASSERT_EQ(extreme_b_res.value()->problems.size(), 1u);

        WorldObjDef extreme_armor = make_item(5, 9, "extreme armor");
        extreme_armor.wear = 16;
        extreme_armor.values[2] = std::numeric_limits<std::int32_t>::max();
        extreme_armor.weight = std::numeric_limits<std::int32_t>::max();
        std::ostringstream extreme_a_out;
        const ReportResult extreme_a_res = render_objects({ extreme_armor }, *all.value(), extreme_a_out, nullptr);
        ASSERT_TRUE(extreme_a_res);
        const std::string extreme_a_html = extreme_a_out.str();
        EXPECT_NE(extreme_a_html.find("<TD> 100 </TD>"), std::string::npos);

        // Negative extreme triggers the curve multiplication overflow guard and lands in Problem Objects.
        WorldObjDef overflow_armor = make_item(6, 9, "overflow armor");
        overflow_armor.wear = 16;
        overflow_armor.values[2] = std::numeric_limits<std::int32_t>::min();
        std::ostringstream overflow_a_out;
        const ReportResult overflow_a_res = render_objects(
            { overflow_armor }, *all.value(), overflow_a_out, nullptr);
        ASSERT_TRUE(overflow_a_res);
        ASSERT_EQ(overflow_a_res.value()->problems.size(), 1u);
        EXPECT_EQ(overflow_a_res.value()->problems[0].value(), 6);
        const std::string overflow_a_html = overflow_a_out.str();
        EXPECT_NE(overflow_a_html.find("armor absorb cannot be calculated"), std::string::npos);

        std::ostringstream pre_failed;
        pre_failed.setstate(std::ios::badbit);
        const ReportResult pre_err = render_objects({ }, *all.value(), pre_failed, nullptr);
        ASSERT_FALSE(pre_err);
        EXPECT_EQ(pre_err.error()->category, CatalogError::OUTPUT_FAILED);

        const WorldObjDef silver_key = make_item(10, 18, "silver key");
        FailingStreambuf short_buf(24);
        std::ostream short_stream(&short_buf);
        const ReportResult mid_err = render_objects(
            { silver_key }, *all.value(), short_stream, nullptr);
        ASSERT_FALSE(mid_err);
        EXPECT_EQ(mid_err.error()->category, CatalogError::OUTPUT_FAILED);
    }

} // namespace
} // namespace rots::catalog_exporters
