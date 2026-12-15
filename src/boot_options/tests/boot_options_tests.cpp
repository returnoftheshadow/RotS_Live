#include "rots/boot_options/boot_options.h"
#include <gtest/gtest.h>

using namespace rots::boot_options;

TEST(BootOptionRules, DefaultsWhenTextIsEmpty)
{
    const auto decoded = parse("");
    const auto& values = decoded.values;
    const auto& warnings = decoded.warnings;
    EXPECT_EQ(values[OptionId::BankSlots], 10);
    EXPECT_EQ(values[OptionId::BankCoinLimitGold], 1000);
    EXPECT_EQ(values[OptionId::DailyRebootHourUtc], 10);
    EXPECT_TRUE(warnings.empty());
}

TEST(BootOptionRules, MissingKeyKeepsItsDefault)
{
    const auto decoded = parse("{\"bank_slots\": 20}");
    const auto& values = decoded.values;
    const auto& warnings = decoded.warnings;
    EXPECT_EQ(values[OptionId::BankSlots], 20);
    EXPECT_EQ(values[OptionId::BankCoinLimitGold], 1000);
    EXPECT_TRUE(warnings.empty());
}

TEST(BootOptionRules, OutOfRangeValueUsesDefaultAndWarns)
{
    const auto decoded = parse(
        "{\"bank_slots\": 0, \"daily_reboot_hour_utc\": 24, \"bank_coin_limit_gold\": 500}");
    const auto& values = decoded.values;
    const auto& warnings = decoded.warnings;
    EXPECT_EQ(values[OptionId::BankSlots], 10);
    EXPECT_EQ(values[OptionId::DailyRebootHourUtc], 10);
    EXPECT_EQ(values[OptionId::BankCoinLimitGold], 500);
    ASSERT_EQ(warnings.size(), 2u);
    EXPECT_EQ(warnings[0], "BOOT OPTIONS: bank_slots: 0 out of range 1-100 - default 10 used");
}

TEST(BootOptionRules, UnknownKeyWarnsAndIsSkipped)
{
    const auto decoded = parse("{\"bogus\": 3, \"bank_slots\": 12}");
    const auto& values = decoded.values;
    const auto& warnings = decoded.warnings;
    EXPECT_EQ(values[OptionId::BankSlots], 12);
    ASSERT_EQ(warnings.size(), 1u);
    EXPECT_EQ(warnings[0], "BOOT OPTIONS: bogus: unknown setting - ignored");
}

TEST(BootOptionRules, BrokenFileUsesAllDefaultsAndWarnsOnce)
{
    const char* broken[] = { "{", "not json", "{\"bank_slots\": \"ten\"}", "[1,2]" };
    for (const char* text : broken) {
        const auto decoded = parse(text);
        const auto& values = decoded.values;
        const auto& warnings = decoded.warnings;
        EXPECT_EQ(values[OptionId::BankSlots], 10) << text;
        EXPECT_EQ(values[OptionId::BankCoinLimitGold], 1000) << text;
        ASSERT_EQ(warnings.size(), 1u) << text;
        EXPECT_EQ(warnings[0].compare(0, 37, "BOOT OPTIONS: file unreadable - defau"), 0) << warnings[0];
    }
}

TEST(BootOptionRules, SerializeRoundTrips)
{
    Values values = defaults();
    values[OptionId::BankSlots] = 25;
    const auto decoded = parse(serialize(values));
    const auto& back = decoded.values;
    const auto& warnings = decoded.warnings;
    EXPECT_TRUE(warnings.empty());
    EXPECT_EQ(back[OptionId::BankSlots], 25);
}

TEST(BootOptionRules, IndexByName)
{
    EXPECT_EQ(find_option("bank_slots"), OptionId::BankSlots);
    EXPECT_EQ(find_option("BANK_SLOTS"), std::nullopt);
    EXPECT_EQ(find_option(""), std::nullopt);
}

/* The reboot hour used to be written into limits.cpp as 10. */
TEST(DailyReboot, NoticesAndTheRebootFollowTheSetHourInUtc)
{
    const auto utc_time = [](int hour, int minute) -> std::int64_t {
        constexpr std::int64_t midnight = 1790812800; // 2026-10-01 00:00:00 UTC
        return midnight + hour * 3600 + minute * 60 + 7;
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

    EXPECT_EQ(daily_reboot_minutes_left(utc_time(23, 30), 0), 30) << "an hour of 0 warns the evening before";
    EXPECT_EQ(daily_reboot_minutes_left(utc_time(0, 0), 0), 0);
    EXPECT_EQ(daily_reboot_minutes_left(utc_time(14, 59), 15), 1);
    EXPECT_EQ(daily_reboot_minutes_left(utc_time(15, 1), 15), 0);
}

// New-behaviour pin: values outside 32-bit int range that fit in int64_t — including values whose
// low 32 bits fall inside a valid option range (catching any narrowing regression in in_range()) —
// produce the same recoverable per-key out-of-range warning and preserve sibling keys on both
// 32-bit and 64-bit builds.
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
        const auto decoded = parse(input);
        const auto& parsed = decoded.values;
        const auto& warnings = decoded.warnings;
        EXPECT_EQ(parsed[OptionId::BankSlots], 10) << input;
        EXPECT_EQ(parsed[OptionId::DailyRebootHourUtc], 7) << input;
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
        const auto decoded = parse(input);
        const auto& parsed = decoded.values;
        const auto& warnings = decoded.warnings;
        EXPECT_EQ(parsed[OptionId::DailyRebootHourUtc], 10) << input;
        EXPECT_EQ(parsed[OptionId::BankSlots], 25) << input;
        ASSERT_EQ(warnings.size(), 1u) << input;
        EXPECT_EQ(warnings[0],
            std::string("BOOT OPTIONS: daily_reboot_hour_utc: ") + value_text
                + " out of range 0-23 - default 10 used")
            << input;
    }
}

TEST(BootOptionRules, UnknownKeyWithInt64ValuesAndOverflow)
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
        const auto decoded = parse(input);
        const auto& parsed = decoded.values;
        const auto& warnings = decoded.warnings;
        EXPECT_EQ(parsed[OptionId::DailyRebootHourUtc], 7) << input;
        ASSERT_EQ(warnings.size(), 1u) << input;
        EXPECT_EQ(warnings[0], "BOOT OPTIONS: bogus: unknown setting - ignored") << input;
    }

    const char* overflow_inputs[] = {
        "{\"bogus\": 9223372036854775808, \"daily_reboot_hour_utc\": 7}",
        "{\"bogus\": -9223372036854775809, \"daily_reboot_hour_utc\": 7}",
    };
    for (const char* input : overflow_inputs) {
        const auto decoded = parse(input);
        const auto& parsed = decoded.values;
        const auto& warnings = decoded.warnings;
        EXPECT_EQ(parsed[OptionId::DailyRebootHourUtc], 10) << input;
        ASSERT_EQ(warnings.size(), 1u) << input;
        EXPECT_EQ(warnings[0], "BOOT OPTIONS: file unreadable - defaults used") << input;
    }
}

// Fatal errors later in the document (int64 overflow or non-integer tokens like floats) roll back
// earlier recoverable out-of-range warnings.
TEST(BootOptionRules, FatalErrorRollsBackEarlierWarningsAndReportsMalformedText)
{
    const char* fatal_after_recoverable[] = {
        "{\"bank_slots\": 2147483648, \"daily_reboot_hour_utc\": 9223372036854775808}",
        "{\"bank_slots\": 2147483648, \"daily_reboot_hour_utc\": 7.5}",
    };
    for (const char* input : fatal_after_recoverable) {
        const auto decoded = parse(input);
        const auto& parsed = decoded.values;
        const auto& warnings = decoded.warnings;
        EXPECT_EQ(parsed[OptionId::BankSlots], 10) << input;
        EXPECT_EQ(parsed[OptionId::DailyRebootHourUtc], 10) << input;
        ASSERT_EQ(warnings.size(), 1u) << input;
        EXPECT_EQ(warnings[0], "BOOT OPTIONS: file unreadable - defaults used") << input;

        EXPECT_TRUE(decoded.malformed);
    }

    const Values recoverable = parse(
        "{\"bank_slots\": 2147483648, \"daily_reboot_hour_utc\": 7}")
                                   .values;
    EXPECT_EQ(recoverable[OptionId::BankSlots], 10);
    EXPECT_EQ(recoverable[OptionId::DailyRebootHourUtc], 7);
}

TEST(BootOptionRules, KeepsLastAcceptedDuplicateAndSerializesCanonicalBytes)
{
    const auto decoded = parse(
        R"({"bank_slots":12,"bank_slots":21,"bank_slots":101})");
    const auto& values = decoded.values;
    const auto& warnings = decoded.warnings;
    ASSERT_EQ(1u, warnings.size());
    EXPECT_EQ("BOOT OPTIONS: bank_slots: 101 out of range 1-100 - default 10 used", warnings[0]);
    EXPECT_EQ("{\n  \"bank_slots\": 21,\n  \"bank_coin_limit_gold\": 1000,\n"
              "  \"daily_reboot_hour_utc\": 10\n}\n",
        serialize(values));
}
