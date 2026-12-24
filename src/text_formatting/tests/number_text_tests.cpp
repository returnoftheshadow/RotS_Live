#include "rots/text_formatting/number_text.h"

#include <gtest/gtest.h>

#include <cstdlib>
#include <limits>
#include <string>

TEST(AppendNumber, AppendsDecimalDigitsAfterExistingText)
{
    std::string text = "It is about ";

    append_number(text, 0);
    text += " ";
    append_number(text, 12);
    text += " ";
    append_number(text, -42);

    EXPECT_EQ(text, "It is about 0 12 -42");
}

TEST(AppendNumber, WritesTheExtremesIntoReservedCapacityWithoutReallocating)
{
    std::string text;
    text.reserve(64);
    const char* buffer_before = text.data();

    append_number(text, std::numeric_limits<int>::min());
    text += " ";
    append_number(text, std::numeric_limits<int>::max());

    EXPECT_EQ(text, "-2147483648 2147483647");
    EXPECT_EQ(text.data(), buffer_before);
}

TEST(OrdinalSuffix, ElevenTwelveAndThirteenTakeTh)
{
    EXPECT_EQ(ordinal_suffix(1), "st");
    EXPECT_EQ(ordinal_suffix(2), "nd");
    EXPECT_EQ(ordinal_suffix(3), "rd");
    EXPECT_EQ(ordinal_suffix(4), "th");
    EXPECT_EQ(ordinal_suffix(11), "th");
    EXPECT_EQ(ordinal_suffix(12), "th");
    EXPECT_EQ(ordinal_suffix(13), "th");
    EXPECT_EQ(ordinal_suffix(21), "st");
}

TEST(OrdinalSuffix, OnlyElevenItselfTakesThNotHundredEleven)
{
    EXPECT_EQ(ordinal_suffix(111), "st");
    EXPECT_EQ(ordinal_suffix(1311), "st");
    EXPECT_EQ(ordinal_suffix(1312), "nd");
}

TEST(AppendOrdinal, AppendsNumberAndSuffixAfterExistingText)
{
    std::string text = "the ";

    append_ordinal(text, 5);
    text += " and ";
    append_ordinal(text, 1234);

    EXPECT_EQ(text, "the 5th and 1234th");
}

TEST(AppendOrdinal, WritesIntoReservedCapacityWithoutReallocating)
{
    std::string text;
    text.reserve(64);
    const char* buffer_before = text.data();

    append_ordinal(text, std::numeric_limits<int>::min());

    EXPECT_EQ(text, "-2147483648th");
    EXPECT_EQ(text.data(), buffer_before);
}

TEST(AppendNumberWords, SpellsCardinalGroupsWithoutChangingExistingText)
{
    std::string text = "Count: ";
    text.reserve(192);
    const char* original = text.data();
    append_number_words(text, 0);
    text += ", ";
    append_number_words(text, 19);
    text += ", ";
    append_number_words(text, 40);
    text += ", ";
    append_number_words(text, -101);
    text += ", ";
    append_number_words(text, 1000023);
    text += ", ";
    append_number_words(text, 700000000);
    EXPECT_EQ("Count: zero, nineteen, forty, minus one hundred one, one million twenty-three, seven hundred million", text);
    EXPECT_EQ(original, text.data());
}

TEST(AppendNumberWords, HandlesBothSignedExtremesWithoutNegatingTheMinimum)
{
    std::string text;
    append_number_words(text, std::numeric_limits<int>::min());
    EXPECT_EQ("minus two billion one hundred forty-seven million four hundred eighty-three thousand six hundred forty-eight", text);
    text.clear();
    append_number_words(text, std::numeric_limits<int>::max());
    EXPECT_EQ("two billion one hundred forty-seven million four hundred eighty-three thousand six hundred forty-seven", text);
}
