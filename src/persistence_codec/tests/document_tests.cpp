#include "../document.h"

#include <cstddef>
#include <gtest/gtest.h>
#include <string>
#include <string_view>

namespace rots::persistence_codec::detail {
namespace {

    TEST(Document, AcceptsFormFeedsAndVerticalTabsOnlyInsideTheRootObject)
    {
        constexpr std::string_view ACCEPTED[] = {
            " \t\r\n{\"key\":1} \t\r\n",
            "{\v\"key\"\f:\v1\f}",
            "{\"key\":[\v1\f,\v2\f]}",
        };
        for (const std::string_view source : ACCEPTED) {
            Value document;
            EXPECT_TRUE(parse_document(source, document)) << source;
        }

        constexpr std::string_view REFUSED[] = {
            "\v{\"key\":1}",
            " \f{\"key\":1}",
            "{\"key\":1}\v",
            "{\"key\":1} \f",
            " \t\r\n",
            "",
        };
        for (const std::string_view source : REFUSED) {
            Value document;
            EXPECT_FALSE(parse_document(source, document)) << source;
        }
    }

    TEST(Document, RecordsWhereEachValueSitsInTheSource)
    {
        const std::string source = "\n { \"text\" : \"a\\u0062\" , \"list\" : [ -0 , true ] } ";
        Value document;
        ASSERT_TRUE(parse_document(source, document));
        EXPECT_EQ(document.source_element, source.substr(2, source.size() - 3));

        const auto expect_token = [&source](const Value& value, std::string_view token) -> void {
            EXPECT_EQ(value.source_element, token);
            EXPECT_EQ(value.begin, source.find(token));
            EXPECT_EQ(value.end, value.begin + token.size());
        };
        const Value& text = document.fields.at("text");
        expect_token(text, R"("a\u0062")");
        EXPECT_EQ(text.text, "ab");

        const Value& list = document.fields.at("list");
        expect_token(list, "[ -0 , true ]");
        ASSERT_EQ(list.elements.size(), 2u);
        expect_token(list.elements[0], "-0");
        EXPECT_EQ(list.elements[0].text, "0");
        expect_token(list.elements[1], "true");
        EXPECT_EQ(list.elements[1].text, "true");
    }

    TEST(Document, RefusesARepeatedKeyInAnObjectOfAnySize)
    {
        constexpr std::size_t LARGE_OBJECT_MEMBERS = 40;
        std::string members = R"("first":0)";
        for (std::size_t index = 0; index < LARGE_OBJECT_MEMBERS; ++index) {
            members += R"(,"key)" + std::to_string(index) + R"(":0)";
        }

        const std::string unique = "{" + members + "}";
        Value document;
        EXPECT_TRUE(parse_document(unique, document));

        const std::string repeated = "{" + members + R"(,"f\u0069rst":0})";
        Value refused;
        EXPECT_FALSE(parse_document(repeated, refused));

        Value refused_small;
        EXPECT_FALSE(parse_document(R"({"nested":{"key":1,"k\u0065y":1}})", refused_small));
    }

    TEST(Document, RefusesMissingCommasAndInputThatStopsShort)
    {
        for (const std::string_view source : { R"({"key":[1 2]})", R"({"key":1 "other":2})", R"({"key":)", R"({"key")", R"({"key":[1)", "{", "[]", "1" }) {
            Value document;
            EXPECT_FALSE(parse_document(source, document)) << source;
        }
    }

    TEST(Document, RefusesLeadingZerosAndIntegersPastSixtyFourBits)
    {
        for (const std::string_view number : { "0", "-0", "-9223372036854775808", "18446744073709551615" }) {
            const std::string source = R"({"key":)" + std::string(number) + "}";
            Value document;
            EXPECT_TRUE(parse_document(source, document)) << source;
        }

        for (const std::string_view number :
            { "00", "01", "-00", "-01", "+1", "-", "-9223372036854775809", "18446744073709551616" }) {
            const std::string source = R"({"key":)" + std::string(number) + "}";
            Value document;
            EXPECT_FALSE(parse_document(source, document)) << source;
        }
    }

} // namespace
} // namespace rots::persistence_codec::detail
