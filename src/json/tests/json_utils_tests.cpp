#include "rots/json/json_text.h"
#include "rots/json/json_utils.h"
#include "rots/json/json_writer.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <limits>
#include <string>
#include <type_traits>
#include <vector>

namespace {

TEST(JsonUtils, ParsesFullUnsignedTokensAndKeepsTheCursorOnFailure)
{
    const std::string input = "18446744073709551615,0";
    rots::json::JsonReader reader(input);
    std::uint64_t number = 0;
    ASSERT_TRUE(reader.parse_uint64(&number, nullptr));
    EXPECT_EQ(number, std::numeric_limits<std::uint64_t>::max());
    EXPECT_EQ(reader.remaining(), ",0");
    for (const std::string_view invalid : { "-1", "+1", "", "18446744073709551616" }) {
        SCOPED_TRACE(invalid);
        rots::json::JsonReader rejected(invalid);
        EXPECT_FALSE(rejected.parse_uint64(&number, nullptr));
        EXPECT_EQ(number, std::numeric_limits<std::uint64_t>::max());
        EXPECT_EQ(rejected.remaining(), invalid);
    }
}

TEST(JsonUtils, EscapesQuotesBackslashesAndControlCharacters)
{
    const std::string raw = "\"slash\\\\\n\t\r\b\f";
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

    rots::json::JsonReader reader(json);
    std::string name;
    int level = 0;
    bool trusted = false;
    std::vector<std::string> aliases;
    std::string error_message;

    ASSERT_TRUE(reader.parse_root_object([&](const std::string& key, rots::json::JsonReader* nested_reader, std::string* nested_error_message) {
        if (key == "name")
            return nested_reader->parse_string(&name, nested_error_message);
        if (key == "level")
            return nested_reader->parse_integer(&level, nested_error_message);
        if (key == "trusted")
            return nested_reader->parse_bool(&trusted, nested_error_message);
        if (key == "aliases")
            return nested_reader->parse_string_array(&aliases, nested_error_message);
        return nested_reader->skip_value(nested_error_message);
    },
        &error_message))
        << error_message;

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
    const auto parse_nested = [&](const std::string& key, rots::json::JsonReader* reader,
                                  std::string* out_error) -> bool {
        if (key == "x") {
            return reader->parse_integer(&nested_x, out_error);
        }
        if (key == "y") {
            return reader->parse_integer(&nested_y, out_error);
        }
        return reader->skip_value(out_error);
    };
    const auto parse_property = [&](const std::string& key, rots::json::JsonReader* reader,
                                    std::string* out_error) -> bool {
        if (key == "name") {
            return reader->parse_string(&name, out_error);
        }
        if (key == "level") {
            return reader->parse_integer(&level, out_error);
        }
        if (key == "big") {
            return reader->parse_long(&big, out_error);
        }
        if (key == "flag_true") {
            return reader->parse_bool(&flag_true, out_error);
        }
        if (key == "flag_false") {
            return reader->parse_bool(&flag_false, out_error);
        }
        if (key == "tags") {
            return reader->parse_string_array(&tags, out_error);
        }
        if (key == "nested") {
            return reader->parse_object(parse_nested, out_error);
        }
        return reader->skip_value(out_error);
    };

    rots::json::JsonReader reader(json);
    std::string error_message;
    ASSERT_TRUE(reader.parse_root_object(parse_property, &error_message)) << error_message;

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

    rots::json::JsonReader reader(json);
    std::string name;
    std::string error_message;

    ASSERT_TRUE(reader.parse_root_object([&](const std::string& key, rots::json::JsonReader* nested_reader, std::string* nested_error_message) {
        if (key == "name")
            return nested_reader->parse_string(&name, nested_error_message);
        return nested_reader->skip_value(nested_error_message);
    },
        &error_message))
        << error_message;

    EXPECT_EQ(name, "Legolas");
}

TEST(JsonUtils, RejectsTrailingCharactersAfterRootObject)
{
    const std::string input = "{\"name\":\"Aragorn\"} trailing";
    rots::json::JsonReader reader(input);
    std::string error_message;

    EXPECT_FALSE(reader.parse_root_object(
        [](const std::string&, rots::json::JsonReader* nested_reader, std::string* nested_error_message) {
            return nested_reader->skip_value(nested_error_message);
        },
        &error_message));
    EXPECT_FALSE(error_message.empty());
}

TEST(JsonUtils, RejectsUnsupportedStringEscapes)
{
    const std::string input = "{\"name\":\"bad\\u263A\"}";
    rots::json::JsonReader reader(input);
    std::string name;
    std::string error_message;

    EXPECT_FALSE(reader.parse_root_object(
        [&](const std::string& key, rots::json::JsonReader* nested_reader, std::string* nested_error_message) {
            if (key == "name")
                return nested_reader->parse_string(&name, nested_error_message);
            return nested_reader->skip_value(nested_error_message);
        },
        &error_message));
    EXPECT_FALSE(error_message.empty());
}

TEST(JsonUtils, RejectsRawControlCharactersInsideStrings)
{
    const std::string json = std::string("{\"name\":\"bad\nnewline\"}");
    rots::json::JsonReader reader(json);
    std::string name;
    std::string error_message;

    EXPECT_FALSE(reader.parse_root_object(
        [&](const std::string& key, rots::json::JsonReader* nested_reader, std::string* nested_error_message) {
            if (key == "name")
                return nested_reader->parse_string(&name, nested_error_message);
            return nested_reader->skip_value(nested_error_message);
        },
        &error_message));
    EXPECT_FALSE(error_message.empty());
}

TEST(JsonUtils, ParsesAsciiUnicodeEscapesProducedBySerializer)
{
    const std::string json = "{\"name\":\"line\\u000bbreak\"}";
    rots::json::JsonReader reader(json);
    std::string name;
    std::string error_message;

    ASSERT_TRUE(reader.parse_root_object(
        [&](const std::string& key, rots::json::JsonReader* nested_reader, std::string* nested_error_message) {
            if (key == "name")
                return nested_reader->parse_string(&name, nested_error_message);
            return nested_reader->skip_value(nested_error_message);
        },
        &error_message))
        << error_message;

    ASSERT_EQ(name.size(), 10u);
    EXPECT_EQ(name[4], '\v');
}

TEST(JsonUtils, RejectsIntegersOutsideIntRange)
{
    const std::string json = "{\"level\":2147483648}";
    rots::json::JsonReader reader(json);
    int level = 0;
    std::string error_message;

    EXPECT_FALSE(reader.parse_root_object(
        [&](const std::string& key, rots::json::JsonReader* nested_reader, std::string* nested_error_message) {
            if (key == "level")
                return nested_reader->parse_integer(&level, nested_error_message);
            return nested_reader->skip_value(nested_error_message);
        },
        &error_message));
    EXPECT_NE(error_message.find("out of range"), std::string::npos);
}

TEST(JsonUtils, ReaderV2RejectsIntegersOutsideIntRange)
{
    const std::string json = "{\"level\":2147483648}";
    rots::json::JsonReaderV2 reader(json);
    int level = 0;
    std::string error_message;

    EXPECT_FALSE(reader.parse_root_object(
        [&](const std::string& key, rots::json::JsonReaderV2* nested_reader,
            std::string* nested_error_message) -> bool {
            if (key == "level") {
                return nested_reader->parse_integer(&level, nested_error_message);
            }
            return nested_reader->skip_value(nested_error_message);
        },
        &error_message));
    EXPECT_NE(error_message.find("out of range"), std::string::npos) << error_message;
}

// 20 digits overflow long at both 32 and 64 bits.
TEST(JsonUtils, BothReadersReportLongOverflowAsOutOfRange)
{
    const std::string json = "{\"big\":99999999999999999999}";
    long oversized_value = 0;

    rots::json::JsonReader reader(json);
    std::string error_message;
    EXPECT_FALSE(reader.parse_root_object(
        [&](const std::string& key, rots::json::JsonReader* nested_reader,
            std::string* nested_error_message) -> bool {
            if (key == "big") {
                return nested_reader->parse_long(&oversized_value, nested_error_message);
            }
            return nested_reader->skip_value(nested_error_message);
        },
        &error_message));
    EXPECT_NE(error_message.find("out of range"), std::string::npos) << error_message;

    rots::json::JsonReaderV2 reader_v2(json);
    std::string error_message_v2;
    EXPECT_FALSE(reader_v2.parse_root_object(
        [&](const std::string& key, rots::json::JsonReaderV2* nested_reader,
            std::string* nested_error_message) -> bool {
            if (key == "big") {
                return nested_reader->parse_long(&oversized_value, nested_error_message);
            }
            return nested_reader->skip_value(nested_error_message);
        },
        &error_message_v2));
    EXPECT_NE(error_message_v2.find("out of range"), std::string::npos) << error_message_v2;
}

template <class Reader>
void expect_parse_int64_values()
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
    Reader reader(json);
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
    std::string error_message;

    ASSERT_TRUE(reader.parse_root_object(
        [&](const std::string& key, Reader* nested_reader, std::string* nested_error) {
            if (key == "max32")
                return nested_reader->parse_int64(&max32, nested_error);
            if (key == "min32")
                return nested_reader->parse_int64(&min32, nested_error);
            if (key == "pos_overflow32")
                return nested_reader->parse_int64(&pos_overflow32, nested_error);
            if (key == "neg_overflow32")
                return nested_reader->parse_int64(&neg_overflow32, nested_error);
            if (key == "max64")
                return nested_reader->parse_int64(&max64, nested_error);
            if (key == "min64")
                return nested_reader->parse_int64(&min64, nested_error);
            if (key == "zero")
                return nested_reader->parse_int64(&zero, nested_error);
            if (key == "neg_zero")
                return nested_reader->parse_int64(&neg_zero, nested_error);
            if (key == "leading_zero_zero")
                return nested_reader->parse_int64(&leading_zero_zero, nested_error);
            if (key == "leading_zero_pos")
                return nested_reader->parse_int64(&leading_zero_pos, nested_error);
            if (key == "leading_zero_neg")
                return nested_reader->parse_int64(&leading_zero_neg, nested_error);
            return nested_reader->skip_value(nested_error);
        },
        &error_message))
        << error_message;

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

    // Direct parse_int64() call with null error_message succeeds cleanly.
    const std::string direct_json = "2147483648";
    Reader direct_reader(direct_json);
    std::int64_t direct_value = 0;
    EXPECT_TRUE(direct_reader.parse_int64(&direct_value, nullptr));
    EXPECT_EQ(direct_value, INT64_C(2147483648));
}

template <class Reader>
void expect_parse_int64_rejections()
{
    constexpr std::int64_t kSentinel = INT64_C(12345);

    const char* overflow_inputs[] = {
        "{\"v\": 9223372036854775808}",
        "{\"v\": -9223372036854775809}",
        "{\"v\": 18446744073709551615}",
        "{\"v\": 999999999999999999999999999999}",
        "{\"v\": -999999999999999999999999999999}",
    };
    for (const char* input : overflow_inputs) {
        const std::string json = input;
        Reader reader(json);
        std::int64_t parsed = kSentinel;
        std::string error_message;
        EXPECT_FALSE(reader.parse_root_object(
            [&](const std::string& key, Reader* nested_reader, std::string* nested_error) {
                if (key == "v")
                    return nested_reader->parse_int64(&parsed, nested_error);
                return nested_reader->skip_value(nested_error);
            },
            &error_message))
            << input;
        EXPECT_EQ(parsed, kSentinel) << "output must remain unchanged on failure: " << input;
        EXPECT_NE(error_message.find("out of range"), std::string::npos) << error_message;
    }

    const char* invalid_object_inputs[] = {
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
    for (const char* input : invalid_object_inputs) {
        const std::string json = input;
        Reader reader(json);
        std::int64_t parsed = kSentinel;
        std::string error_message;
        EXPECT_FALSE(reader.parse_root_object(
            [&](const std::string& key, Reader* nested_reader, std::string* nested_error) {
                if (key == "v")
                    return nested_reader->parse_int64(&parsed, nested_error);
                return nested_reader->skip_value(nested_error);
            },
            &error_message))
            << input;
        EXPECT_FALSE(error_message.empty()) << input;
    }

    // Direct failure cases: EOF, leading whitespace, leading '+', null output, overflow, and
    // null error_message must all fail cleanly while leaving *out_value unchanged.
    const char* direct_failures[] = { "", " 42", "+42", "-", "-x", "9223372036854775808" };
    for (const char* input : direct_failures) {
        const std::string text = input;
        Reader reader_with_err(text);
        std::int64_t parsed = kSentinel;
        std::string error_message;
        EXPECT_FALSE(reader_with_err.parse_int64(&parsed, &error_message)) << input;
        EXPECT_EQ(parsed, kSentinel) << input;
        EXPECT_FALSE(error_message.empty()) << input;

        Reader reader_no_err(text);
        parsed = kSentinel;
        EXPECT_FALSE(reader_no_err.parse_int64(&parsed, nullptr)) << input;
        EXPECT_EQ(parsed, kSentinel) << input;
    }

    // Null output parameter fails cleanly with both non-null and null error_message.
    const std::string null_out_json = "42";
    Reader null_out_reader(null_out_json);
    std::string null_out_error;
    EXPECT_FALSE(null_out_reader.parse_int64(nullptr, &null_out_error));
    EXPECT_NE(null_out_error.find("null"), std::string::npos) << null_out_error;
    EXPECT_FALSE(null_out_reader.parse_int64(nullptr, nullptr));

    // Cursor remains unchanged after a failed parse_int64() so a fallback parser can still
    // consume the token at the original position.
    const std::string string_token = "\"hello\"";
    Reader fallback_reader(string_token);
    std::int64_t parsed = kSentinel;
    std::string ignored_error;
    EXPECT_FALSE(fallback_reader.parse_int64(&parsed, &ignored_error));
    EXPECT_EQ(parsed, kSentinel);
    std::string fallback_string;
    ASSERT_TRUE(fallback_reader.parse_string(&fallback_string, &ignored_error)) << ignored_error;
    EXPECT_EQ(fallback_string, "hello");
}

template <class Reader>
void expect_skip_int64_values()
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
    Reader reader(json);
    int kept = 0;
    std::string error_message;
    ASSERT_TRUE(reader.parse_root_object(
        [&](const std::string& key, Reader* nested_reader, std::string* nested_error) {
            if (key == "kept")
                return nested_reader->parse_integer(&kept, nested_error);
            return nested_reader->skip_value(nested_error);
        },
        &error_message))
        << error_message;
    EXPECT_EQ(kept, 7);

    // skip_value() with nullptr error_message succeeds on valid int64 values.
    const std::string skip_null_err = "2147483648";
    Reader skip_null_reader(skip_null_err);
    EXPECT_TRUE(skip_null_reader.skip_value(nullptr));

    const char* bad_skips[] = {
        "{\"huge\": 9223372036854775808}",
        "{\"huge_neg\": -9223372036854775809}",
        "{\"nested\": [2147483648, {\"n\": -9223372036854775809}]}",
        "{\"bad\": -}",
    };
    for (const char* input : bad_skips) {
        const std::string text = input;
        Reader overflow_reader(text);
        std::string overflow_error;
        EXPECT_FALSE(overflow_reader.parse_root_object(
            [](const std::string&, Reader* nested_reader, std::string* nested_error) {
                return nested_reader->skip_value(nested_error);
            },
            &overflow_error))
            << input;
        EXPECT_FALSE(overflow_error.empty()) << input;
    }
}

TEST(JsonUtils, BothReadersParseInt64AcrossInt32AndInt64Boundaries)
{
    expect_parse_int64_values<rots::json::JsonReader>();
    expect_parse_int64_values<rots::json::JsonReaderV2>();
}

TEST(JsonUtils, BothReadersRejectInt64OverflowAndInvalidInputsPreservingOutputAndCursor)
{
    expect_parse_int64_rejections<rots::json::JsonReader>();
    expect_parse_int64_rejections<rots::json::JsonReaderV2>();
}

TEST(JsonUtils, BothReadersSkipInt64ValuesWithoutOverflowing32BitLong)
{
    expect_skip_int64_values<rots::json::JsonReader>();
    expect_skip_int64_values<rots::json::JsonReaderV2>();
}

} // namespace

namespace {
template <typename Reader>
void check_partial_decode()
{
    static_assert(!std::is_constructible_v<Reader, std::string&&>);
    static_assert(!std::is_constructible_v<Reader, const std::string&&>);
    Reader bounded(std::string_view("123456", 3));
    long number = 0;
    ASSERT_TRUE(bounded.parse_long(&number, nullptr));
    EXPECT_EQ(123, number);
    const std::string input = "[\"raw\xff\",\"\\u007f\",\"\\u0080\"]";
    Reader reader(input);
    std::vector<std::string> values { "previous" };
    std::string error;
    EXPECT_FALSE(reader.parse_string_array(&values, &error));
    EXPECT_FALSE(error.empty());
    EXPECT_EQ((std::vector<std::string> { "raw\xff", "\x7f" }), values);

    const std::string invalid[] = { "[null]", "[1.5]", "[1e2]", R"(["\u00"])", "[true,]" };
    for (const auto& text : invalid) {
        Reader malformed(text);
        EXPECT_FALSE(malformed.skip_value(nullptr)) << text;
    }
}
}

TEST(JsonUtils, BothReadersKeepDecodedPrefixOnUnsupportedEscapes)
{
    check_partial_decode<rots::json::JsonReader>();
    check_partial_decode<rots::json::JsonReaderV2>();
}

TEST(JsonUtils, OnlyTheOriginalReaderSkipsFormFeed)
{
    const std::string text = "\ftrue";
    rots::json::JsonReader original(text);
    rots::json::JsonReaderV2 revised(text);
    EXPECT_TRUE(original.skip_value(nullptr));
    EXPECT_FALSE(revised.skip_value(nullptr));
}

TEST(JsonUtils, AppendsEscapedBytesWithoutReplacingExistingText)
{
    std::string output = "prefix";
    rots::json::append_escaped_json_string(output, std::string("\0\n\"\\", 4));
    EXPECT_EQ("prefix\\u0000\\n\\\"\\\\", output);
}

TEST(JsonWriter, KeepsRawAndEscapedFragmentsAndFullWidthNumbers)
{
    rots::json::JsonWriter writer(128);
    writer.raw("{\"value\":\"");
    rots::json::append_escaped_json_string(writer.buffer(), "a\"b");
    writer.raw(std::string("\",\"number\":"));
    writer.number(std::numeric_limits<std::int64_t>::min());
    writer.raw('}');
    EXPECT_EQ(R"({"value":"a\"b","number":-9223372036854775808})", writer.take());
}

TEST(JsonUtils, StopsAtTheEndOfANonTerminatedView)
{
    const std::string text = "123456";
    const std::string_view prefix(text.data(), 3);
    rots::json::JsonReader reader(prefix);
    std::int64_t value = 0;
    ASSERT_TRUE(reader.parse_int64(&value, nullptr));
    EXPECT_EQ(123, value);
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
