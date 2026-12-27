#include "rots/text_formatting/ascii.h"

#include <gtest/gtest.h>

#include <array>
#include <limits>
#include <string>
#include <string_view>
#include <utility>

namespace {

// Latin-1 capital and small E with acute: bytes from 0x80, negative where char is signed.
constexpr char LATIN1_CAPITAL_E_ACUTE = static_cast<char>(0xC9);
constexpr char LATIN1_SMALL_E_ACUTE = static_cast<char>(0xE9);

static_assert(ascii::equals_ignoring_case("Mudlet", "MUDLET"), "equality works at compile time");
static_assert(ascii::starts_with_ignoring_case("MTTS 137", "mtts "), "prefixes work at compile time");
static_assert(ascii::ends_with("ada.character.json", ".json"), "endings work at compile time");
static_assert(ascii::less_ignoring_case("apple", "Banana"), "ordering works at compile time");

} // namespace

TEST(AsciiCase, ToLowerAndToUpperChangeOnlyAsciiLettersForEveryCharValue)
{
    for (int value = std::numeric_limits<char>::min(); value <= std::numeric_limits<char>::max(); ++value) {
        const char character = static_cast<char>(value);
        char expected_lower = character;
        char expected_upper = character;
        if (character >= 'A' && character <= 'Z') {
            expected_lower = static_cast<char>(character + ('a' - 'A'));
        }

        if (character >= 'a' && character <= 'z') {
            expected_upper = static_cast<char>(character - ('a' - 'A'));
        }

        EXPECT_EQ(ascii::to_lower(character), expected_lower) << "char value " << value;
        EXPECT_EQ(ascii::to_upper(character), expected_upper) << "char value " << value;
    }
}

TEST(AsciiCase, LettersAndDigitsAreOnlyTheAsciiRanges)
{
    EXPECT_TRUE(ascii::is_alpha('A'));
    EXPECT_TRUE(ascii::is_alpha('Z'));
    EXPECT_TRUE(ascii::is_alpha('a'));
    EXPECT_TRUE(ascii::is_alpha('z'));
    EXPECT_TRUE(ascii::is_digit('0'));
    EXPECT_TRUE(ascii::is_digit('9'));

    // The characters on each side of the ranges, and Latin-1 letters, are neither.
    for (const char character : { '@', '[', '`', '{', '/', ':', LATIN1_CAPITAL_E_ACUTE, LATIN1_SMALL_E_ACUTE }) {
        EXPECT_FALSE(ascii::is_alpha(character)) << "char value " << static_cast<int>(character);
        EXPECT_FALSE(ascii::is_digit(character)) << "char value " << static_cast<int>(character);
    }
}

TEST(AsciiCase, EqualsIgnoringCaseFoldsOnlyAsciiLetters)
{
    EXPECT_TRUE(ascii::equals_ignoring_case("REPORTABLE_VARIABLES", "reportable_variables"));
    EXPECT_TRUE(ascii::equals_ignoring_case("", ""));
    EXPECT_FALSE(ascii::equals_ignoring_case("fg", "fgx"));
    EXPECT_FALSE(ascii::equals_ignoring_case("fg", "bg"));

    const std::string capital_accent(1, LATIN1_CAPITAL_E_ACUTE);
    const std::string small_accent(1, LATIN1_SMALL_E_ACUTE);
    EXPECT_FALSE(ascii::equals_ignoring_case(capital_accent, small_accent));
}

TEST(AsciiCase, StartsWithIgnoringCaseNeedsTheWholePrefix)
{
    EXPECT_TRUE(ascii::starts_with_ignoring_case("DecafMUD 0.9", "decafmud"));
    EXPECT_TRUE(ascii::starts_with_ignoring_case("all", "AL"));
    EXPECT_TRUE(ascii::starts_with_ignoring_case("anything", ""));
    EXPECT_FALSE(ascii::starts_with_ignoring_case("al", "all"));
    EXPECT_FALSE(ascii::starts_with_ignoring_case("mudlet", "mudlex"));
}

TEST(AsciiCase, EndsWithNeedsTheWholeEndingInTheSameCase)
{
    EXPECT_TRUE(ascii::ends_with("ada.character.json", ".character.json"));
    EXPECT_TRUE(ascii::ends_with(".json", ".json"));
    EXPECT_TRUE(ascii::ends_with("anything", ""));
    EXPECT_TRUE(ascii::ends_with("", ""));
    EXPECT_FALSE(ascii::ends_with("", ".json"));
    EXPECT_FALSE(ascii::ends_with("json", ".json"));
    EXPECT_FALSE(ascii::ends_with("ada.objects.json", ".character.json"));
    EXPECT_FALSE(ascii::ends_with("ada.JSON", ".json"));
    EXPECT_FALSE(ascii::ends_with("ada.json", ".JSON"));
    EXPECT_FALSE(ascii::ends_with("ada.json.bak", ".json")) << "the ending is only earlier in the text";
}

TEST(AsciiCase, LessIgnoringCaseSortsAsTheLowerCaseCopiesDo)
{
    const std::string accented_name = std::string("Andr") + LATIN1_SMALL_E_ACUTE;
    // The last two pairs first differ at the accented byte, which must sort after every ASCII byte.
    const std::array<std::pair<std::string, std::string>, 9> pairs = { {
        { "alice", "Bob" },
        { "Bob", "alice" },
        { "Gandalf", "gandalf" },
        { "Frodo", "Frodon" },
        { "Frodon", "frodo" },
        { "zed", accented_name },
        { accented_name, "zed" },
        { accented_name, "ANDRZ" },
        { "andrz", accented_name },
    } };

    for (const auto& [first, second] : pairs) {
        const std::string lower_first = ascii::to_lower_copy(first);
        const std::string lower_second = ascii::to_lower_copy(second);
        const bool lower_copies_less = lower_first < lower_second;
        EXPECT_EQ(ascii::less_ignoring_case(first, second), lower_copies_less) << first << " < " << second;
    }
}

TEST(AsciiCase, InPlaceFormsChangeEveryLetterAndCopyLeavesTheSourceAlone)
{
    char name[] = "Legolas-OF-Mirkwood";
    ascii::to_lower_in_place(name);
    EXPECT_STREQ(name, "legolas-of-mirkwood");

    std::string direction = "North";
    ascii::to_upper_in_place(direction);
    EXPECT_EQ(direction, "NORTH");
    ascii::to_lower_in_place(direction);
    EXPECT_EQ(direction, "north");

    const std::string_view source = "Bilbo";
    EXPECT_EQ(ascii::to_lower_copy(source), "bilbo");
    EXPECT_EQ(source, "Bilbo");
}

TEST(AsciiSpace, IsSpaceIsTrueForExactlyTheSixWhitespaceCharacters)
{
    const std::string_view whitespace = " \t\n\v\f\r";
    for (int value = std::numeric_limits<char>::min(); value <= std::numeric_limits<char>::max(); ++value) {
        const char character = static_cast<char>(value);
        const bool expected = whitespace.find(character) != std::string_view::npos;
        EXPECT_EQ(ascii::is_space(character), expected) << "char value " << value;
    }
}

TEST(AsciiSpace, TrimRemovesWhitespaceOnlyFromTheEnds)
{
    EXPECT_EQ(ascii::trim(" \t\n\v\f\rtwo  words\r\f\v\n\t "), "two  words");
    EXPECT_EQ(ascii::trim("bare"), "bare");
    EXPECT_EQ(ascii::trim(" \t "), "");
    EXPECT_EQ(ascii::trim(""), "");
    // A no-break space in Latin-1 is not ASCII whitespace.
    EXPECT_EQ(ascii::trim("\xA0x\xA0"), "\xA0x\xA0");
}
