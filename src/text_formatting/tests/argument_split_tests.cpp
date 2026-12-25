#include "rots/text_formatting/argument_split.h"
#include <gtest/gtest.h>
#include <algorithm>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

TEST(GetNumber, SplitsALeadingOrdinalFromTheKeywordInPlace)
{
    char buffer[16] = "2.sword";
    char* name = buffer;

    const int number = get_number(&name);

    EXPECT_EQ(2, number);
    EXPECT_STREQ("sword", name);
}

TEST(GetNumber, LeavesAKeywordWithNoOrdinalUnchangedAndReturnsOne)
{
    char buffer[16] = "sword";
    char* name = buffer;

    const int number = get_number(&name);

    EXPECT_EQ(1, number);
    EXPECT_STREQ("sword", name);
}

TEST(GetNumber, ReturnsZeroForANonNumericOrdinalButStillLeavesTheKeyword)
{
    char buffer[16] = "x.sword";
    char* name = buffer;

    const int number = get_number(&name);

    EXPECT_EQ(0, number);
    EXPECT_STREQ("sword", name) << "The keyword is moved down before the ordinal is checked.";
}

TEST(FindAllDots, SplitsTheAllDotPrefixFromTheKeywordInPlace)
{
    char arg[16] = "all.sword";

    const int result = find_all_dots(arg);

    EXPECT_EQ(FIND_ALLDOT, result);
    EXPECT_STREQ("sword", arg);
}

TEST(FindAllDots, LeavesABareAllArgumentUnchanged)
{
    char arg[16] = "all";

    const int result = find_all_dots(arg);

    EXPECT_EQ(FIND_ALL, result);
    EXPECT_STREQ("all", arg);
}

TEST(FindAllDots, LeavesAPlainKeywordUnchanged)
{
    char arg[16] = "sword";

    const int result = find_all_dots(arg);

    EXPECT_EQ(FIND_INDIV, result);
    EXPECT_STREQ("sword", arg);
}

TEST(OneArgument, CopiesTheFirstWordLowerCasedAndReturnsTheRest)
{
    char input[] = "  Sword shield";
    char word[255];

    const char* rest = one_argument(input, word);

    EXPECT_STREQ("sword", word);
    EXPECT_STREQ(" shield", rest);
}

TEST(OneArgument, SkipsFillWords)
{
    char input[] = "in the bag";
    char word[255];

    one_argument(input, word);

    EXPECT_STREQ("bag", word);
}

TEST(OneArgument, AWordOpeningWithAQuoteComesBackEmptyNotAStaleLetter)
{
    char input[] = "'bob' rest";
    char word[255];
    std::fill(std::begin(word), std::end(word), 'z');

    const char* rest = one_argument(input, word);

    EXPECT_STREQ("", word) << "The first byte is written, not left from an earlier call.";
    EXPECT_STREQ("bob' rest", rest) << "Only the opening quote is consumed.";
}

TEST(HalfChop, PreservesCaseAndTrailingSpacesAndConsumesUnterminatedQuotes)
{
    char first[64];
    char rest[64];
    half_chop("  'Two Words'  Rest!  ", first, rest);
    EXPECT_STREQ("Two Words", first);
    EXPECT_STREQ("Rest!  ", rest);
    half_chop("'No end", first, rest);
    EXPECT_STREQ("No end", first);
    EXPECT_STREQ("", rest);
}

TEST(OneArgument, SkipsAllFillWordsAndReturnsTheOriginalDelimiter)
{
    char input[] = "IN from with the on at TO MiX rest";
    char word[64];
    EXPECT_EQ(input + sizeof(input) - sizeof(" rest"), one_argument(input, word));
    EXPECT_STREQ("mix", word);
}

TEST(TakeNextWord, ReturnsEachWordInLowerCaseWithoutTheFillWords)
{
    std::string_view rest = "  Sword FROM the\tRack";

    EXPECT_EQ("sword", take_next_word(rest));
    EXPECT_EQ(" FROM the\tRack", rest) << "What is left starts at the delimiter.";
    EXPECT_EQ("rack", take_next_word(rest));
    EXPECT_EQ("", rest);
    EXPECT_EQ("", take_next_word(rest)) << "There is no word at the end of the text.";
}

TEST(TakeNextWord, StopsAtTheEndOfAViewWithNoTerminator)
{
    const std::string_view line = "key lever";
    std::string_view rest = line.substr(0, 5);

    EXPECT_EQ("key", take_next_word(rest));
    EXPECT_EQ("l", take_next_word(rest));
    EXPECT_EQ("", rest);
}

TEST(TakeNextWord, LeavesAControlCharacterInPlace)
{
    std::string_view rest = "\x01sword";

    EXPECT_EQ("", take_next_word(rest));
    EXPECT_EQ("\x01sword", rest);
}

TEST(TakeNextWord, GivesTheWordAndRestThatOneArgumentGives)
{
    std::vector<std::string> lines = { "", "   ", "sword", "  Sword shield", "in the bag", "IN from with the on at TO MiX rest",
        "the", "to  ", "then the", "'bob' rest", "in 'bob' rest", "bob's sword", "sword 'shield", "'",
        " \t\n\v\f\rSword\tshield", "2.sword all.shield", "caf\xE9 \xC9" };
    // Every byte before, inside and after a word.
    for (int value = 1; value <= 255; ++value) {
        const std::string byte(1, static_cast<char>(value));
        lines.push_back(byte + "Sword" + byte + "shield " + byte);
    }

    for (const std::string& line : lines) {
        std::string argument = line;
        std::vector<char> word(line.size() + 2, 'z');
        const char* const expected_rest = one_argument(argument.data(), word.data());

        std::string_view rest = line;
        const std::string taken = take_next_word(rest);

        EXPECT_EQ(word.data(), taken) << "line: " << testing::PrintToString(line);
        EXPECT_EQ(expected_rest, rest) << "line: " << testing::PrintToString(line);
    }
}

TEST(FillWord, MatchesInAnyCaseAndLowersTheWordInPlace)
{
    char filler[] = "FrOm";
    EXPECT_TRUE(fill_word(filler));
    EXPECT_STREQ("from", filler);
}

TEST(FillWord, AgreesWithTheReadOnlyTestInAnyCase)
{
    for (const char* filler : { "in", "from", "with", "the", "on", "at", "to", "THE" }) {
        std::string writable = filler;
        EXPECT_TRUE(is_fill_word(filler)) << filler;
        EXPECT_TRUE(fill_word(writable.data())) << filler;
    }

    for (const char* other : { "then", "th", "" }) {
        std::string writable = other;
        EXPECT_FALSE(is_fill_word(other)) << other;
        EXPECT_FALSE(fill_word(writable.data())) << other;
    }
}

TEST(GetNumber, SplitsOnlyTheFirstDotEvenWithAnEmptyOrdinal)
{
    char empty[] = ".sword";
    char* name = empty;
    EXPECT_EQ(0, get_number(&name));
    EXPECT_STREQ("sword", name);
    char nested[] = "2.a.b";
    name = nested;
    EXPECT_EQ(2, get_number(&name));
    EXPECT_STREQ("a.b", name);
}

TEST(FindAllDots, MatchesOnlyTheLowerCasePrefixAndAllowsAnEmptyKeyword)
{
    char upper[] = "ALL.sword";
    EXPECT_EQ(FIND_INDIV, find_all_dots(upper));
    EXPECT_STREQ("ALL.sword", upper);
    char all[] = "all.";
    EXPECT_EQ(FIND_ALLDOT, find_all_dots(all));
    EXPECT_STREQ("", all);
}

TEST(ArgumentInterpreter, SplitsTwoWordsOnSpacesOnlyAndSkipsFillers)
{
    char first[32];
    char second[32];
    argument_interpreter("  in THE Bag from SHELF more", first, second);
    EXPECT_STREQ("bag", first);
    EXPECT_STREQ("shelf", second);
    argument_interpreter("One\tTwo", first, second);
    EXPECT_STREQ("one", first);
    EXPECT_STREQ("", second);
}

TEST(GetNumber, RejectsJunkAndSaturatesOrdinalsTooLargeForInt)
{
    char malformed[] = "999999999999999999999x.sword";
    char* name = malformed;
    EXPECT_EQ(0, get_number(&name));
    EXPECT_STREQ("sword", name);
    char large[] = "2147483648.bag";
    name = large;
    EXPECT_EQ(2147483647, get_number(&name));
    EXPECT_STREQ("bag", name);
}

TEST(ArgumentSplit, RetainsFillWordsAndTreatsOnlySpacesAsSeparators)
{
    char first[32];
    char second[32];
    argument_split_2("   In   THE bag", first, second);
    EXPECT_STREQ("in", first);
    EXPECT_STREQ("the", second);
    argument_split_2("BAG\tcase", first, second);
    EXPECT_STREQ("bag", first);
    EXPECT_STREQ("", second);
}
