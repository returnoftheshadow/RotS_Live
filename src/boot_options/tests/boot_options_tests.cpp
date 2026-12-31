#include "rots/boot_options/boot_options.h"
#include <gtest/gtest.h>

using namespace rots::boot_options;

TEST(BootOptionRules, DefaultsWhenTextIsEmpty)
{
    const ParseResult decoded = parse("");
    const Values& values = decoded.values;
    const std::vector<std::string>& warnings = decoded.warnings;
    EXPECT_EQ(values[OptionId::BANK_SLOTS], 10);
    EXPECT_EQ(values[OptionId::BANK_COIN_LIMIT_GOLD], 1000);
    EXPECT_EQ(values[OptionId::DAILY_REBOOT_HOUR_UTC], 10);
    EXPECT_TRUE(warnings.empty());
}

TEST(BootOptionRules, MissingKeyKeepsItsDefault)
{
    const ParseResult decoded = parse("{\"bank_slots\": 20}");
    const Values& values = decoded.values;
    const std::vector<std::string>& warnings = decoded.warnings;
    EXPECT_EQ(values[OptionId::BANK_SLOTS], 20);
    EXPECT_EQ(values[OptionId::BANK_COIN_LIMIT_GOLD], 1000);
    EXPECT_TRUE(warnings.empty());
}

TEST(BootOptionRules, OutOfRangeValueUsesDefaultAndWarns)
{
    const ParseResult decoded = parse(
        "{\"bank_slots\": 0, \"daily_reboot_hour_utc\": 24, \"bank_coin_limit_gold\": 500}");
    const Values& values = decoded.values;
    const std::vector<std::string>& warnings = decoded.warnings;
    EXPECT_EQ(values[OptionId::BANK_SLOTS], 10);
    EXPECT_EQ(values[OptionId::DAILY_REBOOT_HOUR_UTC], 10);
    EXPECT_EQ(values[OptionId::BANK_COIN_LIMIT_GOLD], 500);
    ASSERT_EQ(warnings.size(), 2u);
    EXPECT_EQ(warnings[0], "BOOT OPTIONS: bank_slots: 0 out of range 1-100 - default 10 used");
}

TEST(BootOptionRules, UnknownKeyWarnsAndIsSkipped)
{
    const ParseResult decoded = parse("{\"bogus\": 3, \"bank_slots\": 12}");
    const Values& values = decoded.values;
    const std::vector<std::string>& warnings = decoded.warnings;
    EXPECT_EQ(values[OptionId::BANK_SLOTS], 12);
    ASSERT_EQ(warnings.size(), 1u);
    EXPECT_EQ(warnings[0], "BOOT OPTIONS: bogus: unknown setting - ignored");
}

TEST(BootOptionRules, BrokenFileUsesAllDefaultsAndWarnsOnce)
{
    const char* broken[] = { "{", "not json", "{\"bank_slots\": \"ten\"}", "[1,2]" };
    for (const char* text : broken) {
        const ParseResult decoded = parse(text);
        const Values& values = decoded.values;
        const std::vector<std::string>& warnings = decoded.warnings;
        EXPECT_EQ(values[OptionId::BANK_SLOTS], 10) << text;
        EXPECT_EQ(values[OptionId::BANK_COIN_LIMIT_GOLD], 1000) << text;
        ASSERT_EQ(warnings.size(), 1u) << text;
        EXPECT_EQ(warnings[0], "BOOT OPTIONS: file unreadable - defaults used") << text;
    }
}

TEST(BootOptionRules, SerializeRoundTrips)
{
    Values values = defaults();
    values[OptionId::BANK_SLOTS] = 25;
    const std::string text = serialize(values);
    const ParseResult decoded = parse(text);
    const Values& back = decoded.values;
    const std::vector<std::string>& warnings = decoded.warnings;
    EXPECT_TRUE(warnings.empty());
    EXPECT_EQ(back[OptionId::BANK_SLOTS], 25);
}

TEST(BootOptionRules, FindsOptionsOnlyByTheirExactLowerCaseKey)
{
    EXPECT_EQ(find_option("bank_slots"), OptionId::BANK_SLOTS);
    EXPECT_EQ(find_option("BANK_SLOTS"), std::nullopt);
    EXPECT_EQ(find_option(""), std::nullopt);
}

TEST(DailyReboot, NoticesAndTheRebootFollowTheSetHourInUtc)
{
    const auto utc_time = [](int hour, int minute) -> std::int64_t {
        constexpr std::int64_t MIDNIGHT = 1790812800; // 2026-10-01 00:00:00 UTC
        constexpr std::int64_t SECONDS_INTO_MINUTE = 7; // Must not affect the result.
        return MIDNIGHT + hour * 3600 + minute * 60 + SECONDS_INTO_MINUTE;
    };
    EXPECT_EQ(daily_reboot_minutes_left(utc_time(9, 30), 10), 30);
    EXPECT_EQ(daily_reboot_minutes_left(utc_time(9, 55), 10), 5);
    EXPECT_EQ(daily_reboot_minutes_left(utc_time(9, 56), 10), 4);
    EXPECT_EQ(daily_reboot_minutes_left(utc_time(9, 59), 10), 1);
    EXPECT_EQ(daily_reboot_minutes_left(utc_time(10, 0), 10), 0);
    EXPECT_EQ(daily_reboot_minutes_left(utc_time(10, 1), 10), 0);
    EXPECT_EQ(daily_reboot_minutes_left(utc_time(10, 2), 10), -1);
    EXPECT_EQ(daily_reboot_minutes_left(utc_time(9, 31), 10), -1);
    EXPECT_EQ(daily_reboot_minutes_left(utc_time(8, 30), 10), -1);
    EXPECT_EQ(daily_reboot_minutes_left(utc_time(22, 0), 10), -1) << "not twice a day";

    EXPECT_EQ(daily_reboot_minutes_left(utc_time(23, 30), 0), 30)
        << "an hour of 0 warns the evening before";
    EXPECT_EQ(daily_reboot_minutes_left(utc_time(0, 0), 0), 0);
    EXPECT_EQ(daily_reboot_minutes_left(utc_time(14, 59), 15), 1);
    EXPECT_EQ(daily_reboot_minutes_left(utc_time(15, 1), 15), 0);
}

// The values sit at and past the 32-bit limits; two of them have low 32 bits that would be a valid
// slot count if the value were narrowed before the range check.
TEST(BootOptionRules, Int32OverflowValuesUseDefaultWarnAndPreserveOtherKeys)
{
    const char* bank_slots_values[] = {
        "2147483647",
        "-2147483648",
        "2147483648",
        "-2147483649",
        "4294967321",
        "-4294967271",
        "9223372036854775807",
        "-9223372036854775808",
    };

    for (const char* value_text : bank_slots_values) {
        const std::string input = std::string("{\"bank_slots\": ") + value_text
            + ", \"daily_reboot_hour_utc\": 7}";
        const ParseResult decoded = parse(input);
        const Values& parsed = decoded.values;
        const std::vector<std::string>& warnings = decoded.warnings;
        EXPECT_EQ(parsed[OptionId::BANK_SLOTS], 10) << input;
        EXPECT_EQ(parsed[OptionId::DAILY_REBOOT_HOUR_UTC], 7) << input;
        ASSERT_EQ(warnings.size(), 1u) << input;
        EXPECT_EQ(warnings[0],
            std::string("BOOT OPTIONS: bank_slots: ") + value_text
                + " out of range 1-100 - default 10 used")
            << input;
    }

    // 4294967303 (2^32 + 7) narrows modulo 2^32 to 7 and -9223372036854775808 narrows to 0;
    // both would falsely appear valid for daily_reboot_hour_utc (0-23) if narrowed to 32 bits.
    const char* reboot_hour_narrowing_traps[] = {
        "4294967303",
        "-9223372036854775808",
    };
    for (const char* value_text : reboot_hour_narrowing_traps) {
        const std::string input = std::string("{\"daily_reboot_hour_utc\": ") + value_text
            + ", \"bank_slots\": 25}";
        const ParseResult decoded = parse(input);
        const Values& parsed = decoded.values;
        const std::vector<std::string>& warnings = decoded.warnings;
        EXPECT_EQ(parsed[OptionId::DAILY_REBOOT_HOUR_UTC], 10) << input;
        EXPECT_EQ(parsed[OptionId::BANK_SLOTS], 25) << input;
        ASSERT_EQ(warnings.size(), 1u) << input;
        EXPECT_EQ(warnings[0],
            std::string("BOOT OPTIONS: daily_reboot_hour_utc: ") + value_text
                + " out of range 0-23 - default 10 used")
            << input;
    }
}

TEST(BootOptionRules, SkipsUnknownKeysWithInt64ValuesButRejectsInt64Overflow)
{
    const char* skippable_values[] = {
        "2147483648",
        "-2147483649",
        "9223372036854775807",
        "-9223372036854775808",
    };
    for (const char* value_text : skippable_values) {
        const std::string input = std::string("{\"bogus\": ") + value_text
            + ", \"daily_reboot_hour_utc\": 7}";
        const ParseResult decoded = parse(input);
        const Values& parsed = decoded.values;
        const std::vector<std::string>& warnings = decoded.warnings;
        EXPECT_EQ(parsed[OptionId::DAILY_REBOOT_HOUR_UTC], 7) << input;
        ASSERT_EQ(warnings.size(), 1u) << input;
        EXPECT_EQ(warnings[0], "BOOT OPTIONS: bogus: unknown setting - ignored") << input;
    }

    const char* overflow_inputs[] = {
        "{\"bogus\": 9223372036854775808, \"daily_reboot_hour_utc\": 7}",
        "{\"bogus\": -9223372036854775809, \"daily_reboot_hour_utc\": 7}",
    };
    for (const char* input : overflow_inputs) {
        const ParseResult decoded = parse(input);
        const Values& parsed = decoded.values;
        const std::vector<std::string>& warnings = decoded.warnings;
        EXPECT_EQ(parsed[OptionId::DAILY_REBOOT_HOUR_UTC], 10) << input;
        ASSERT_EQ(warnings.size(), 1u) << input;
        EXPECT_EQ(warnings[0], "BOOT OPTIONS: file unreadable - defaults used") << input;
    }
}

TEST(BootOptionRules, FatalErrorRollsBackEarlierWarningsAndReportsMalformedText)
{
    const char* fatal_after_recoverable[] = {
        "{\"bank_slots\": 2147483648, \"daily_reboot_hour_utc\": 9223372036854775808}",
        "{\"bank_slots\": 2147483648, \"daily_reboot_hour_utc\": 7.5}",
    };
    for (const char* input : fatal_after_recoverable) {
        const ParseResult decoded = parse(input);
        const Values& parsed = decoded.values;
        const std::vector<std::string>& warnings = decoded.warnings;
        EXPECT_EQ(parsed[OptionId::BANK_SLOTS], 10) << input;
        EXPECT_EQ(parsed[OptionId::DAILY_REBOOT_HOUR_UTC], 10) << input;
        ASSERT_EQ(warnings.size(), 1u) << input;
        EXPECT_EQ(warnings[0], "BOOT OPTIONS: file unreadable - defaults used") << input;

        EXPECT_TRUE(decoded.malformed);
    }

    const ParseResult recoverable_document = parse(
        "{\"bank_slots\": 2147483648, \"daily_reboot_hour_utc\": 7}");
    const Values& recoverable = recoverable_document.values;
    EXPECT_EQ(recoverable[OptionId::BANK_SLOTS], 10);
    EXPECT_EQ(recoverable[OptionId::DAILY_REBOOT_HOUR_UTC], 7);
}

TEST(BootOptionRules, KeepsLastAcceptedDuplicateAndSerializesCanonicalBytes)
{
    const ParseResult decoded = parse(
        R"({"bank_slots":12,"bank_slots":21,"bank_slots":101})");
    const Values& values = decoded.values;
    const std::vector<std::string>& warnings = decoded.warnings;
    ASSERT_EQ(1u, warnings.size());
    EXPECT_EQ("BOOT OPTIONS: bank_slots: 101 out of range 1-100 - 21 used", warnings[0]);
    EXPECT_EQ("{\n  \"bank_slots\": 21,\n  \"bank_coin_limit_gold\": 1000,\n"
              "  \"daily_reboot_hour_utc\": 10,\n  \"shape_copy\": 0,\n  \"perf_timer\": 1,\n"
              "  \"background_log\": 0,\n  \"live_lib\": \"\"\n}\n",
        serialize(values));
}

TEST(BootOptionRules, NamesTheValueUsedWhenALaterDuplicateIsAccepted)
{
    const ParseResult decoded = parse(
        R"({"bank_slots":101,"bogus":1,"daily_reboot_hour_utc":24,"bank_slots":21})");
    const std::vector<std::string>& warnings = decoded.warnings;
    EXPECT_EQ(decoded.values[OptionId::BANK_SLOTS], 21);
    ASSERT_EQ(3u, warnings.size());
    EXPECT_EQ("BOOT OPTIONS: bank_slots: 101 out of range 1-100 - 21 used", warnings[0]);
    EXPECT_EQ("BOOT OPTIONS: bogus: unknown setting - ignored", warnings[1]);
    EXPECT_EQ("BOOT OPTIONS: daily_reboot_hour_utc: 24 out of range 0-23 - default 10 used",
        warnings[2]);
}

TEST(BootOptionRules, OnlyTheRebootHourAndTheBackgroundLogWaitForAReboot)
{
    for (std::size_t index = 0; index < static_cast<std::size_t>(OptionId::COUNT); ++index) {
        const auto option = static_cast<OptionId>(index);
        const OptionSpec& spec = spec_for(option);
        const bool should_wait = option == OptionId::DAILY_REBOOT_HOUR_UTC || option == OptionId::BACKGROUND_LOG;
        EXPECT_EQ(spec.waits_for_reboot, should_wait) << spec.name;
    }
    EXPECT_FALSE(spec_for(TextOptionId::LIVE_LIB).waits_for_reboot);
}

TEST(BootOptionRules, OnlyThePerformanceTimerIsOnByDefault)
{
    const Values values = defaults();
    EXPECT_EQ(values[OptionId::SHAPE_COPY], 0);
    EXPECT_EQ(values[OptionId::PERF_TIMER], 1);
    EXPECT_EQ(values[OptionId::BACKGROUND_LOG], 0);
}

TEST(BootOptionRules, TextOptionDefaultsToEmptyAndRoundTrips)
{
    Values values = defaults();
    EXPECT_EQ(values[TextOptionId::LIVE_LIB], "");
    EXPECT_EQ(find_text_option("live_lib"), TextOptionId::LIVE_LIB);
    EXPECT_EQ(find_text_option("bank_slots"), std::nullopt);
    EXPECT_EQ(find_option("live_lib"), std::nullopt);

    values[OptionId::BANK_SLOTS] = 25;
    values[TextOptionId::LIVE_LIB] = "/rots/live \"x\"\\lib";
    const std::string text = serialize(values);
    const ParseResult decoded = parse(text);
    EXPECT_TRUE(decoded.warnings.empty());
    EXPECT_EQ(decoded.values[OptionId::BANK_SLOTS], 25);
    EXPECT_EQ(decoded.values[TextOptionId::LIVE_LIB], "/rots/live \"x\"\\lib");
}

TEST(BootOptionRules, AFileFromBeforeTheTextOptionKeepsItsNumbers)
{
    const ParseResult decoded = parse("{\"bank_slots\": 20}");
    EXPECT_TRUE(decoded.warnings.empty());
    EXPECT_EQ(decoded.values[OptionId::BANK_SLOTS], 20);
    EXPECT_EQ(decoded.values[TextOptionId::LIVE_LIB], "");
}

TEST(BootOptionRules, UnacceptableTextIsLeftEmptyWithAWarning)
{
    const ParseResult control = parse(R"({"bank_slots": 20, "live_lib": "a\nb"})");
    ASSERT_EQ(control.warnings.size(), 1u);
    EXPECT_EQ(control.warnings[0], "BOOT OPTIONS: live_lib: value has a control character - left empty");
    EXPECT_EQ(control.values[TextOptionId::LIVE_LIB], "");
    EXPECT_EQ(control.values[OptionId::BANK_SLOTS], 20);

    const std::string longest(MAX_TEXT_VALUE_LENGTH, 'a');
    EXPECT_EQ(text_problem(longest), "");
    const std::string document = "{\"live_lib\": \"" + longest + "a\"}";
    const ParseResult too_long = parse(document);
    ASSERT_EQ(too_long.warnings.size(), 1u);
    EXPECT_EQ(too_long.warnings[0],
        "BOOT OPTIONS: live_lib: value is longer than 200 characters - left empty");
}

TEST(BootOptionRules, RefusedTextNamesTheAcceptedDuplicate)
{
    const ParseResult decoded = parse(R"({"live_lib": "/live", "live_lib": "a\tb"})");
    EXPECT_EQ(decoded.values[TextOptionId::LIVE_LIB], "/live");
    ASSERT_EQ(decoded.warnings.size(), 1u);
    EXPECT_EQ(decoded.warnings[0], "BOOT OPTIONS: live_lib: value has a control character - /live used");
}

TEST(BootOptionRules, AValueOfTheWrongKindMakesTheFileUnreadable)
{
    for (const char* text : { R"({"live_lib": 5})", R"({"shape_copy": "1"})" }) {
        const ParseResult decoded = parse(text);
        EXPECT_TRUE(decoded.malformed) << text;
        ASSERT_EQ(decoded.warnings.size(), 1u) << text;
        EXPECT_EQ(decoded.warnings[0], "BOOT OPTIONS: file unreadable - defaults used") << text;
    }
}

TEST(BootOptionRules, EveryDescriptionLeavesTheListingWithinTheScreen)
{
    constexpr std::size_t LONGEST_DESCRIPTION = 29;
    const std::string reboot_mark = " (at reboot)";
    for (std::size_t index = 0; index < static_cast<std::size_t>(OptionId::COUNT); ++index) {
        const OptionSpec& spec = spec_for(static_cast<OptionId>(index));
        std::string shown = spec.description;
        if (spec.waits_for_reboot) {
            shown += reboot_mark;
        }
        EXPECT_LE(shown.size(), LONGEST_DESCRIPTION) << spec.name;
    }
}

TEST(BootOptionRules, LiveLibNeedsReadableObjectFilesThatAreNotThisPortsOwn)
{
    LibFindings findings;
    findings.object_folder = object_folder("/live/lib");
    EXPECT_EQ(live_lib_problem(findings), "no object files can be read in\n\r  /live/lib/world/obj");

    findings.has_readable_objects = true;
    EXPECT_EQ(live_lib_problem(findings), "");

    findings.is_own_lib = true;
    EXPECT_EQ(live_lib_problem(findings), "that is this port's own lib, not live's.");
}
