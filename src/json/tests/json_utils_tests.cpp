#include "rots/json/json_text.h"
#include "rots/json/json_utils.h"
#include "rots/json/json_writer.h"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace {

using rots::json::JsonError;
using rots::json::JsonErrorCode;
using rots::json::JsonReader;
using rots::json::JsonResult;
using rots::json::JsonStatus;

TEST(JsonUtils, ParsesFullUnsignedTokensAndKeepsTheCursorOnFailure)
{
    const std::string input = "18446744073709551615,0";
    JsonReader reader(input);
    const JsonResult<std::uint64_t> parsed = reader.parse_uint64();
    ASSERT_TRUE(parsed);
    EXPECT_EQ(*parsed.value(), std::numeric_limits<std::uint64_t>::max());
    EXPECT_EQ(reader.remaining(), ",0");

    constexpr std::array<std::string_view, 4> INVALID_TOKENS = {
        "-1", "+1", "", "18446744073709551616"
    };
    for (const std::string_view invalid : INVALID_TOKENS) {
        SCOPED_TRACE(invalid);
        JsonReader rejected(invalid);
        const JsonResult<std::uint64_t> failed = rejected.parse_uint64();
        EXPECT_FALSE(failed);
        EXPECT_EQ(rejected.remaining(), invalid);
    }

    JsonReader overflow_reader(std::string_view("18446744073709551616"));
    const JsonResult<std::uint64_t> overflow_result = overflow_reader.parse_uint64();
    ASSERT_FALSE(overflow_result);
    EXPECT_EQ(overflow_result.error()->code, JsonErrorCode::OVERFLOW_ERROR);
}

TEST(JsonUtils, EscapesQuotesBackslashesAndControlCharacters)
{
    const std::string_view raw = "\"slash\\\\\n\t\r\b\f";
    EXPECT_EQ(rots::json::escape_json_string(raw), "\\\"slash\\\\\\\\\\n\\t\\r\\b\\f");
}

TEST(JsonUtils, EscapesOtherControlCharactersAsUnicodeEscapes)
{
    const std::string raw(1, '\v');
    EXPECT_EQ(rots::json::escape_json_string(raw), "\\u000b");
}

TEST(JsonUtils, ParsesTypedObjectProperties)
{
    const std::string json = R"({
        "name": "Aragorn",
        "level": 42,
        "trusted": true,
        "aliases": ["strider", "king"]
    })";

    JsonReader reader(json);
    std::string name;
    int level = 0;
    bool trusted = false;
    std::vector<std::string> aliases;

    const auto parse_property = [&](std::string_view key, JsonReader& nested_reader) -> JsonStatus {
        if (key == "name") {
            const JsonResult<std::string> value = nested_reader.parse_string();
            if (!value) {
                return JsonStatus::failure(*value.error());
            }
            name = *value.value();
            return rots::json::json_ok();
        } else if (key == "level") {
            const JsonResult<int> value = nested_reader.parse_integer();
            if (!value) {
                return JsonStatus::failure(*value.error());
            }
            level = *value.value();
            return rots::json::json_ok();
        } else if (key == "trusted") {
            const JsonResult<bool> value = nested_reader.parse_bool();
            if (!value) {
                return JsonStatus::failure(*value.error());
            }
            trusted = *value.value();
            return rots::json::json_ok();
        } else if (key == "aliases") {
            const JsonResult<std::vector<std::string>> value = nested_reader.parse_string_array();
            if (!value) {
                return JsonStatus::failure(*value.error());
            }
            aliases = *value.value();
            return rots::json::json_ok();
        }

        return nested_reader.skip_value();
    };
    const JsonStatus status = reader.parse_root_object(parse_property);
    ASSERT_TRUE(status) << status.error()->message;

    EXPECT_EQ(name, "Aragorn");
    EXPECT_EQ(level, 42);
    EXPECT_TRUE(trusted);
    EXPECT_EQ(aliases, (std::vector<std::string> { "strider", "king" }));
}

TEST(JsonUtils, DecodesEveryValueTypeInOneDocument)
{
    const std::string json = R"JSON({
        "name": "Frodo \"the\" Brave\n\tBaggins",
        "level": 42,
        "big": 2147483000,
        "flag_true": true,
        "flag_false": false,
        "tags": ["alpha", "beta", "gamma"],
        "nested": { "x": -5, "y": 10 },
        "ignored": [1, 2, {"z": 3}]
    })JSON";

    std::string name;
    int level = 0;
    long big = 0;
    bool flag_true = false;
    bool flag_false = true;
    std::vector<std::string> tags;
    int nested_x = 0;
    int nested_y = 0;
    const auto parse_nested = [&](std::string_view key, JsonReader& reader) -> JsonStatus {
        if (key == "x") {
            const JsonResult<int> value = reader.parse_integer();
            if (!value) {
                return JsonStatus::failure(*value.error());
            }
            nested_x = *value.value();
            return rots::json::json_ok();
        } else if (key == "y") {
            const JsonResult<int> value = reader.parse_integer();
            if (!value) {
                return JsonStatus::failure(*value.error());
            }
            nested_y = *value.value();
            return rots::json::json_ok();
        }

        return reader.skip_value();
    };
    const auto parse_property = [&](std::string_view key, JsonReader& reader) -> JsonStatus {
        if (key == "name") {
            const JsonResult<std::string> value = reader.parse_string();
            if (!value) {
                return JsonStatus::failure(*value.error());
            }
            name = *value.value();
            return rots::json::json_ok();
        } else if (key == "level") {
            const JsonResult<int> value = reader.parse_integer();
            if (!value) {
                return JsonStatus::failure(*value.error());
            }
            level = *value.value();
            return rots::json::json_ok();
        } else if (key == "big") {
            const JsonResult<long> value = reader.parse_long();
            if (!value) {
                return JsonStatus::failure(*value.error());
            }
            big = *value.value();
            return rots::json::json_ok();
        } else if (key == "flag_true") {
            const JsonResult<bool> value = reader.parse_bool();
            if (!value) {
                return JsonStatus::failure(*value.error());
            }
            flag_true = *value.value();
            return rots::json::json_ok();
        } else if (key == "flag_false") {
            const JsonResult<bool> value = reader.parse_bool();
            if (!value) {
                return JsonStatus::failure(*value.error());
            }
            flag_false = *value.value();
            return rots::json::json_ok();
        } else if (key == "tags") {
            const JsonResult<std::vector<std::string>> value = reader.parse_string_array();
            if (!value) {
                return JsonStatus::failure(*value.error());
            }
            tags = *value.value();
            return rots::json::json_ok();
        } else if (key == "nested") {
            return reader.parse_object(parse_nested);
        }

        return reader.skip_value();
    };

    JsonReader reader(json);
    const JsonStatus status = reader.parse_root_object(parse_property);
    ASSERT_TRUE(status) << status.error()->message;

    EXPECT_EQ("Frodo \"the\" Brave\n\tBaggins", name);
    EXPECT_EQ(42, level);
    EXPECT_EQ(2147483000L, big);
    EXPECT_TRUE(flag_true);
    EXPECT_FALSE(flag_false);
    EXPECT_EQ((std::vector<std::string> { "alpha", "beta", "gamma" }), tags);
    EXPECT_EQ(-5, nested_x);
    EXPECT_EQ(10, nested_y);
}

TEST(JsonUtils, SkipsUnknownNestedValuesWithoutBreakingKnownFields)
{
    const std::string json = R"({
        "ignore_object": { "nested": ["value", {"deeper": false}] },
        "ignore_array": [1, true, {"name": "ignored"}],
        "name": "Legolas"
    })";

    JsonReader reader(json);
    std::string name;

    const auto parse_property = [&](std::string_view key, JsonReader& nested_reader) -> JsonStatus {
        if (key == "name") {
            const JsonResult<std::string> value = nested_reader.parse_string();
            if (!value) {
                return JsonStatus::failure(*value.error());
            }
            name = *value.value();
            return rots::json::json_ok();
        }

        return nested_reader.skip_value();
    };
    const JsonStatus status = reader.parse_root_object(parse_property);
    ASSERT_TRUE(status) << status.error()->message;

    EXPECT_EQ(name, "Legolas");
}

TEST(JsonUtils, RejectsTrailingCharactersAfterRootObject)
{
    const std::string input = "{\"name\":\"Aragorn\"} trailing";
    JsonReader reader(input);

    const auto skip_property = [](std::string_view, JsonReader& nested_reader) -> JsonStatus {
        return nested_reader.skip_value();
    };
    const JsonStatus status = reader.parse_root_object(skip_property);
    ASSERT_FALSE(status);
    EXPECT_EQ(status.error()->code, JsonErrorCode::SYNTAX_ERROR);
    EXPECT_FALSE(status.error()->message.empty());
}

TEST(JsonUtils, RejectsEmptyParserCallbacksWithInvalidArgument)
{
    JsonReader object_reader(std::string_view("{}"));
    const JsonStatus object_status = object_reader.parse_object(JsonReader::ObjectPropertyParser { });
    ASSERT_FALSE(object_status);
    EXPECT_EQ(object_status.error()->code, JsonErrorCode::INVALID_ARGUMENT);

    JsonReader array_reader(std::string_view("[]"));
    const JsonStatus array_status = array_reader.parse_array(JsonReader::ArrayValueParser { });
    ASSERT_FALSE(array_status);
    EXPECT_EQ(array_status.error()->code, JsonErrorCode::INVALID_ARGUMENT);
}

TEST(JsonUtils, PropagatesCallbackFailureCodeAndMessage)
{
    JsonReader reader(std::string_view("{\"bad\": 1}"));
    const auto fail_property = [](std::string_view, JsonReader&) -> JsonStatus {
        return JsonStatus::failure(JsonError { JsonErrorCode::CALLBACK_FAILED, "custom error" });
    };
    const JsonStatus status = reader.parse_root_object(fail_property);
    ASSERT_FALSE(status);
    EXPECT_EQ(status.error()->code, JsonErrorCode::CALLBACK_FAILED);
    EXPECT_EQ(status.error()->message, "custom error");
}

TEST(JsonUtils, RejectsUnsupportedStringEscapes)
{
    const std::string input = "{\"name\":\"bad\\u263A\"}";
    JsonReader reader(input);

    const auto parse_property = [](std::string_view key, JsonReader& nested_reader) -> JsonStatus {
        if (key == "name") {
            const JsonResult<std::string> value = nested_reader.parse_string();
            if (!value) {
                return JsonStatus::failure(*value.error());
            }
            return rots::json::json_ok();
        }

        return nested_reader.skip_value();
    };
    const JsonStatus status = reader.parse_root_object(parse_property);
    ASSERT_FALSE(status);
    EXPECT_EQ(status.error()->code, JsonErrorCode::SYNTAX_ERROR);
    EXPECT_FALSE(status.error()->message.empty());
}

TEST(JsonUtils, RejectsRawControlCharactersInsideStrings)
{
    const std::string json = std::string("{\"name\":\"bad\nnewline\"}");
    JsonReader reader(json);

    const auto parse_property = [](std::string_view key, JsonReader& nested_reader) -> JsonStatus {
        if (key == "name") {
            const JsonResult<std::string> value = nested_reader.parse_string();
            if (!value) {
                return JsonStatus::failure(*value.error());
            }
            return rots::json::json_ok();
        }

        return nested_reader.skip_value();
    };
    const JsonStatus status = reader.parse_root_object(parse_property);
    ASSERT_FALSE(status);
    EXPECT_EQ(status.error()->code, JsonErrorCode::SYNTAX_ERROR);
    EXPECT_FALSE(status.error()->message.empty());
}

TEST(JsonUtils, ParsesAsciiUnicodeEscapesProducedBySerializer)
{
    const std::string json = "{\"name\":\"line\\u000bbreak\"}";
    JsonReader reader(json);
    std::string name;

    const auto parse_property = [&](std::string_view key, JsonReader& nested_reader) -> JsonStatus {
        if (key == "name") {
            const JsonResult<std::string> value = nested_reader.parse_string();
            if (!value) {
                return JsonStatus::failure(*value.error());
            }
            name = *value.value();
            return rots::json::json_ok();
        }

        return nested_reader.skip_value();
    };
    const JsonStatus status = reader.parse_root_object(parse_property);
    ASSERT_TRUE(status) << status.error()->message;

    ASSERT_EQ(name.size(), 10u);
    EXPECT_EQ(name[4], '\v');
}

TEST(JsonUtils, RejectsIntegersOutsideIntRange)
{
    const std::string json = "{\"level\":2147483648}";
    JsonReader reader(json);

    const auto parse_property = [](std::string_view key, JsonReader& nested_reader) -> JsonStatus {
        if (key == "level") {
            const JsonResult<int> value = nested_reader.parse_integer();
            if (!value) {
                return JsonStatus::failure(*value.error());
            }
            return rots::json::json_ok();
        }

        return nested_reader.skip_value();
    };
    const JsonStatus status = reader.parse_root_object(parse_property);
    ASSERT_FALSE(status);
    EXPECT_EQ(status.error()->code, JsonErrorCode::OVERFLOW_ERROR);
    EXPECT_NE(status.error()->message.find("out of range"), std::string::npos);
}

// 20 digits overflow long at both 32 and 64 bits.
TEST(JsonUtils, ReportsLongOverflowAsOutOfRange)
{
    const std::string json = "{\"big\":99999999999999999999}";
    JsonReader reader(json);
    const auto parse_property = [](std::string_view key, JsonReader& nested_reader) -> JsonStatus {
        if (key == "big") {
            const JsonResult<long> value = nested_reader.parse_long();
            if (!value) {
                return JsonStatus::failure(*value.error());
            }
            return rots::json::json_ok();
        }
        return nested_reader.skip_value();
    };
    const JsonStatus status = reader.parse_root_object(parse_property);
    ASSERT_FALSE(status);
    EXPECT_EQ(status.error()->code, JsonErrorCode::OVERFLOW_ERROR);
    EXPECT_NE(status.error()->message.find("out of range"), std::string::npos)
        << status.error()->message;
}

TEST(JsonUtils, ParsesInt64AcrossInt32AndInt64Boundaries)
{
    const std::string json = R"({
        "max32": 2147483647,
        "min32": -2147483648,
        "pos_overflow32": 2147483648,
        "neg_overflow32": -2147483649,
        "max64": 9223372036854775807,
        "min64": -9223372036854775808,
        "zero": 0,
        "neg_zero": -0,
        "leading_zero_zero": 00,
        "leading_zero_pos": 01,
        "leading_zero_neg": -01
    })";
    JsonReader reader(json);
    std::int64_t max32 = 0;
    std::int64_t min32 = 0;
    std::int64_t pos_overflow32 = 0;
    std::int64_t neg_overflow32 = 0;
    std::int64_t max64 = 0;
    std::int64_t min64 = 0;
    std::int64_t zero = 1;
    std::int64_t neg_zero = 1;
    std::int64_t leading_zero_zero = 1;
    std::int64_t leading_zero_pos = 0;
    std::int64_t leading_zero_neg = 0;

    const auto parse_into = [](JsonReader& nested_reader, std::int64_t& out_target) -> JsonStatus {
        const JsonResult<std::int64_t> parsed = nested_reader.parse_int64();
        if (!parsed) {
            return JsonStatus::failure(*parsed.error());
        }
        out_target = *parsed.value();
        return rots::json::json_ok();
    };
    const auto parse_property = [&](std::string_view key, JsonReader& nested_reader) -> JsonStatus {
        if (key == "max32") {
            return parse_into(nested_reader, max32);
        } else if (key == "min32") {
            return parse_into(nested_reader, min32);
        } else if (key == "pos_overflow32") {
            return parse_into(nested_reader, pos_overflow32);
        } else if (key == "neg_overflow32") {
            return parse_into(nested_reader, neg_overflow32);
        } else if (key == "max64") {
            return parse_into(nested_reader, max64);
        } else if (key == "min64") {
            return parse_into(nested_reader, min64);
        } else if (key == "zero") {
            return parse_into(nested_reader, zero);
        } else if (key == "neg_zero") {
            return parse_into(nested_reader, neg_zero);
        } else if (key == "leading_zero_zero") {
            return parse_into(nested_reader, leading_zero_zero);
        } else if (key == "leading_zero_pos") {
            return parse_into(nested_reader, leading_zero_pos);
        } else if (key == "leading_zero_neg") {
            return parse_into(nested_reader, leading_zero_neg);
        }

        return nested_reader.skip_value();
    };
    const JsonStatus status = reader.parse_root_object(parse_property);
    ASSERT_TRUE(status) << status.error()->message;

    EXPECT_EQ(max32, INT64_C(2147483647));
    EXPECT_EQ(min32, INT64_C(-2147483648));
    EXPECT_EQ(pos_overflow32, INT64_C(2147483648));
    EXPECT_EQ(neg_overflow32, INT64_C(-2147483649));
    EXPECT_EQ(max64, std::numeric_limits<std::int64_t>::max());
    EXPECT_EQ(min64, std::numeric_limits<std::int64_t>::min());
    EXPECT_EQ(zero, INT64_C(0));
    EXPECT_EQ(neg_zero, INT64_C(0));
    EXPECT_EQ(leading_zero_zero, INT64_C(0));
    EXPECT_EQ(leading_zero_pos, INT64_C(1));
    EXPECT_EQ(leading_zero_neg, INT64_C(-1));

    const std::string direct_json = "2147483648";
    JsonReader direct_reader(direct_json);
    const JsonResult<std::int64_t> direct_value = direct_reader.parse_int64();
    ASSERT_TRUE(direct_value);
    EXPECT_EQ(*direct_value.value(), INT64_C(2147483648));
}

TEST(JsonUtils, RejectsInt64OverflowAndInvalidInputsPreservingCursor)
{
    constexpr std::array<const char*, 5> OVERFLOW_INPUTS = {
        "{\"v\": 9223372036854775808}",
        "{\"v\": -9223372036854775809}",
        "{\"v\": 18446744073709551615}",
        "{\"v\": 999999999999999999999999999999}",
        "{\"v\": -999999999999999999999999999999}",
    };
    for (const char* const input : OVERFLOW_INPUTS) {
        const std::string json = input;
        JsonReader reader(json);
        const auto parse_property = [](std::string_view key, JsonReader& nested_reader) -> JsonStatus {
            if (key == "v") {
                const JsonResult<std::int64_t> parsed = nested_reader.parse_int64();
                if (!parsed) {
                    return JsonStatus::failure(*parsed.error());
                }
                return rots::json::json_ok();
            }

            return nested_reader.skip_value();
        };
        const JsonStatus status = reader.parse_root_object(parse_property);
        ASSERT_FALSE(status) << input;
        EXPECT_EQ(status.error()->code, JsonErrorCode::OVERFLOW_ERROR) << input;
        EXPECT_NE(status.error()->message.find("out of range"), std::string::npos)
            << status.error()->message;
    }

    constexpr std::array<const char*, 10> INVALID_OBJECT_INPUTS = {
        "{\"v\": -}",
        "{\"v\": -abc}",
        "{\"v\": \"123\"}",
        "{\"v\": +42}",
        "{\"v\": +2147483648}",
        "{\"v\": 2147483648abc}",
        "{\"v\": 2147483648.5}",
        "{\"v\": 1e5}",
        "{\"v\": }",
        "{\"v\":",
    };
    for (const char* const input : INVALID_OBJECT_INPUTS) {
        const std::string json = input;
        JsonReader reader(json);
        const auto parse_property = [](std::string_view key, JsonReader& nested_reader) -> JsonStatus {
            if (key == "v") {
                const JsonResult<std::int64_t> parsed = nested_reader.parse_int64();
                if (!parsed) {
                    return JsonStatus::failure(*parsed.error());
                }
                return rots::json::json_ok();
            }

            return nested_reader.skip_value();
        };
        const JsonStatus status = reader.parse_root_object(parse_property);
        ASSERT_FALSE(status) << input;
        EXPECT_FALSE(status.error()->message.empty()) << input;
    }

    constexpr std::array<const char*, 6> DIRECT_FAILURES = {
        "", " 42", "+42", "-", "-x", "9223372036854775808"
    };
    for (const char* const input : DIRECT_FAILURES) {
        const std::string text = input;
        JsonReader reader(text);
        const JsonResult<std::int64_t> parsed = reader.parse_int64();
        ASSERT_FALSE(parsed) << input;
        EXPECT_FALSE(parsed.error()->message.empty()) << input;
        EXPECT_EQ(reader.remaining(), text) << input;
    }

    // Cursor remains unchanged after a failed parse_int64() so a fallback parser can still
    // consume the token at the original position.
    const std::string string_token = "\"hello\"";
    JsonReader fallback_reader(string_token);
    const JsonResult<std::int64_t> failed_int = fallback_reader.parse_int64();
    ASSERT_FALSE(failed_int);
    EXPECT_EQ(failed_int.error()->code, JsonErrorCode::TYPE_MISMATCH);
    const JsonResult<std::string> fallback_string = fallback_reader.parse_string();
    ASSERT_TRUE(fallback_string) << fallback_string.error()->message;
    EXPECT_EQ(*fallback_string.value(), "hello");
}

TEST(JsonUtils, SkipsInt64ValuesWithoutOverflowing32BitLong)
{
    const std::string json = R"({
        "big_pos": 2147483648,
        "big_neg": -2147483649,
        "max64": 9223372036854775807,
        "min64": -9223372036854775808,
        "nested_arr": [2147483648, -9223372036854775808],
        "nested_obj": {"n": -2147483649},
        "kept": 7
    })";
    JsonReader reader(json);
    int kept = 0;
    const auto parse_property = [&](std::string_view key, JsonReader& nested_reader) -> JsonStatus {
        if (key == "kept") {
            const JsonResult<int> parsed = nested_reader.parse_integer();
            if (!parsed) {
                return JsonStatus::failure(*parsed.error());
            }
            kept = *parsed.value();
            return rots::json::json_ok();
        }

        return nested_reader.skip_value();
    };
    const JsonStatus status = reader.parse_root_object(parse_property);
    ASSERT_TRUE(status) << status.error()->message;
    EXPECT_EQ(kept, 7);

    const std::string skip_direct = "2147483648";
    JsonReader skip_reader(skip_direct);
    const JsonStatus direct_skip_status = skip_reader.skip_value();
    EXPECT_TRUE(direct_skip_status);

    constexpr std::array<const char*, 4> BAD_SKIPS = {
        "{\"huge\": 9223372036854775808}",
        "{\"huge_neg\": -9223372036854775809}",
        "{\"nested\": [2147483648, {\"n\": -9223372036854775809}]}",
        "{\"bad\": -}",
    };
    for (const char* const input : BAD_SKIPS) {
        const std::string text = input;
        JsonReader overflow_reader(text);
        const auto skip_property = [](std::string_view, JsonReader& nested_reader) -> JsonStatus {
            return nested_reader.skip_value();
        };
        const JsonStatus overflow_status = overflow_reader.parse_root_object(skip_property);
        ASSERT_FALSE(overflow_status) << input;
        EXPECT_FALSE(overflow_status.error()->message.empty()) << input;
    }
}

} // namespace

TEST(JsonUtils, RejectsUnsupportedEscapesInStringArrayAndRespectsViewBounds)
{
    static_assert(!std::is_constructible_v<JsonReader, std::string&&>);
    static_assert(!std::is_constructible_v<JsonReader, const std::string&&>);
    JsonReader bounded(std::string_view("123456", 3));
    const JsonResult<long> number = bounded.parse_long();
    ASSERT_TRUE(number);
    EXPECT_EQ(123, *number.value());

    const std::string valid_array = "[\"raw\xff\",\"\\u007f\"]";
    JsonReader valid_reader(valid_array);
    const JsonResult<std::vector<std::string>> parsed_array = valid_reader.parse_string_array();
    ASSERT_TRUE(parsed_array) << parsed_array.error()->message;
    EXPECT_EQ((std::vector<std::string> { "raw\xff", "\x7f" }), *parsed_array.value());

    const std::string input = "[\"raw\xff\",\"\\u007f\",\"\\u0080\"]";
    JsonReader reader(input);
    const JsonResult<std::vector<std::string>> failed_array = reader.parse_string_array();
    ASSERT_FALSE(failed_array);
    EXPECT_EQ(failed_array.error()->code, JsonErrorCode::SYNTAX_ERROR);
    EXPECT_FALSE(failed_array.error()->message.empty());

    constexpr std::array<std::string_view, 5> INVALID = {
        "[null]", "[1.5]", "[1e2]", R"(["\u00"])", "[true,]"
    };
    for (const std::string_view text : INVALID) {
        JsonReader malformed(text);
        const JsonStatus skip_status = malformed.skip_value();
        EXPECT_FALSE(skip_status) << text;
    }
}

TEST(JsonUtils, SkipsFormFeedAsWhitespace)
{
    const std::string text = "\ftrue";
    JsonReader reader(text);
    const JsonStatus status = reader.skip_value();
    EXPECT_TRUE(status);
}

TEST(JsonUtils, AppendsEscapedBytesWithoutReplacingExistingText)
{
    std::string output = "prefix";
    rots::json::append_escaped_json_body(output, std::string("\0\n\"\\", 4));
    EXPECT_EQ("prefix\\u0000\\n\\\"\\\\", output);
}

TEST(JsonWriter, KeepsRawAndEscapedFragmentsAndFullWidthNumbers)
{
    rots::json::JsonWriter writer(128);
    writer.raw("{\"value\":\"");
    rots::json::append_escaped_json_body(writer.buffer(), "a\"b");
    writer.raw(std::string("\",\"number\":"));
    writer.number(std::numeric_limits<std::int64_t>::min());
    writer.raw('}');
    EXPECT_EQ(R"({"value":"a\"b","number":-9223372036854775808})", writer.take());
}

TEST(JsonUtils, StopsAtTheEndOfANonTerminatedView)
{
    const std::string text = "123456";
    const std::string_view prefix(text.data(), 3);
    JsonReader reader(prefix);
    const JsonResult<std::int64_t> value = reader.parse_int64();
    ASSERT_TRUE(value);
    EXPECT_EQ(123, *value.value());
}

TEST(JsonText, SharedEscapingIntegerFormattingAndStringParsingWork)
{
    const std::string tricky = std::string("a\"b\\c\b\f\n\r\t", 10) + std::string("\0\x01\x1f", 3);
    std::string body;
    rots::json::append_escaped_json_body(body, tricky);
    EXPECT_EQ(rots::json::escape_json_string(tricky), body);

    std::string quoted;
    rots::json::append_quoted_json(quoted, tricky);
    EXPECT_EQ("\"" + body + "\"", quoted);

    std::string allowed_nul;
    std::size_t position = 0;
    ASSERT_TRUE(rots::json::parse_json_string(
        quoted.data(), quoted.size(), position, allowed_nul, rots::json::NullEscapePolicy::ALLOW));
    EXPECT_EQ(tricky, allowed_nul);
    EXPECT_EQ(quoted.size(), position);

    std::string rejected_nul;
    position = 0;
    EXPECT_FALSE(rots::json::parse_json_string(
        quoted.data(), quoted.size(), position, rejected_nul, rots::json::NullEscapePolicy::REJECT));

    const auto format_int = [](auto number) -> std::string {
        std::string text;
        rots::json::append_integer_text(text, number);
        return text;
    };
    EXPECT_EQ("0", format_int(0));
    EXPECT_EQ("-1", format_int(-1));
    EXPECT_EQ("-9223372036854775808", format_int(std::numeric_limits<std::int64_t>::min()));
    EXPECT_EQ("9223372036854775807", format_int(std::numeric_limits<std::int64_t>::max()));
    EXPECT_EQ("18446744073709551615", format_int(std::numeric_limits<std::uint64_t>::max()));
}

TEST(JsonWriter, SupportsCanonicalTokenHelpers)
{
    rots::json::JsonWriter writer(128);
    writer.raw('{');
    writer.key("flag");
    writer.boolean(true);
    writer.raw(',');
    writer.key("items");
    writer.string_list({ "alpha", "b\"c" });
    writer.raw(',');
    writer.key("count");
    writer.number(-42);
    writer.literal(",\"ok\":");
    writer.boolean(false);
    writer.raw('}');
    EXPECT_EQ(R"({"flag":true,"items":["alpha","b\"c"],"count":-42,"ok":false})", writer.take());
}

TEST(JsonUtils, AssignParsedAndStatusHelpersPropagateSuccessAndFailure)
{
    const JsonStatus ok = rots::json::json_ok();
    EXPECT_TRUE(ok);

    const JsonStatus failed = rots::json::callback_failure("invalid slot");
    ASSERT_FALSE(failed);
    EXPECT_EQ(failed.error()->code, JsonErrorCode::CALLBACK_FAILED);
    EXPECT_EQ(failed.error()->message, "invalid slot");

    int target = 7;
    const JsonResult<int> parsed_value = JsonResult<int>::success(42);
    const JsonStatus assigned = rots::json::assign_parsed(parsed_value, target);
    EXPECT_TRUE(assigned);
    EXPECT_EQ(target, 42);

    const JsonResult<int> failed_value = JsonResult<int>::failure(
        JsonError { JsonErrorCode::TYPE_MISMATCH, "not int" });
    const JsonStatus preserved = rots::json::assign_parsed(failed_value, target);
    ASSERT_FALSE(preserved);
    EXPECT_EQ(preserved.error()->code, JsonErrorCode::TYPE_MISMATCH);
    EXPECT_EQ(preserved.error()->message, "not int");
    EXPECT_EQ(target, 42);
}

TEST(JsonUtils, ReportStatusGivesTheMessageOnFailureAndEmptiesItOnSuccess)
{
    std::string message = "earlier message";
    EXPECT_TRUE(rots::json::report_status(rots::json::json_ok(), &message));
    EXPECT_EQ(message, "");

    const JsonStatus failed = rots::json::callback_failure("invalid slot");
    EXPECT_FALSE(rots::json::report_status(failed, &message));
    EXPECT_EQ(message, "invalid slot");

    EXPECT_TRUE(rots::json::report_status(rots::json::json_ok(), nullptr));
    EXPECT_FALSE(rots::json::report_status(failed, nullptr));
}

namespace {

// Reads json as one Value into out_value and returns the status with the unread text.
template <class Value>
std::pair<JsonStatus, std::string> read_one(std::string_view json, Value& out_value)
{
    JsonReader reader(json);
    JsonStatus status = reader.read_into(out_value);
    return { std::move(status), std::string(reader.remaining()) };
}

} // namespace

TEST(JsonUtils, ReadIntoUsesTheParserThatMatchesTheTargetType)
{
    std::string text;
    EXPECT_TRUE(read_one(R"("a\"b")", text).first);
    EXPECT_EQ(text, "a\"b");

    bool flag = false;
    EXPECT_TRUE(read_one("true", flag).first);
    EXPECT_TRUE(flag);

    int number = 0;
    EXPECT_TRUE(read_one("-2147483648", number).first);
    EXPECT_EQ(number, std::numeric_limits<int>::min());

    long long_number = 0;
    EXPECT_TRUE(read_one("-42", long_number).first);
    EXPECT_EQ(long_number, -42);

    std::int64_t signed_number = 0;
    EXPECT_TRUE(read_one("-9223372036854775808", signed_number).first);
    EXPECT_EQ(signed_number, std::numeric_limits<std::int64_t>::min());

    std::uint64_t unsigned_number = 0;
    EXPECT_TRUE(read_one("18446744073709551615", unsigned_number).first);
    EXPECT_EQ(unsigned_number, std::numeric_limits<std::uint64_t>::max());

    std::vector<std::string> names;
    EXPECT_TRUE(read_one(R"(["one", "two"])", names).first);
    EXPECT_EQ(names, (std::vector<std::string> { "one", "two" }));
}

TEST(JsonUtils, ReadIntoLeavesTheTargetUnchangedAndReturnsTheParseError)
{
    int number = 7;
    const std::pair<JsonStatus, std::string> too_large = read_one("2147483648", number);
    ASSERT_FALSE(too_large.first);
    EXPECT_EQ(too_large.first.error()->code, JsonErrorCode::OVERFLOW_ERROR);
    EXPECT_EQ(too_large.first.error()->message, "Integer value is out of range.");
    EXPECT_EQ(too_large.second, "2147483648");
    EXPECT_EQ(number, 7);

    std::vector<std::string> names = { "kept" };
    const std::pair<JsonStatus, std::string> wrong_element = read_one(R"(["one", 2])", names);
    ASSERT_FALSE(wrong_element.first);
    EXPECT_EQ(wrong_element.first.error()->code, JsonErrorCode::TYPE_MISMATCH);
    EXPECT_EQ(wrong_element.first.error()->message, "Expected string value.");
    EXPECT_EQ(names, std::vector<std::string> { "kept" });
}
