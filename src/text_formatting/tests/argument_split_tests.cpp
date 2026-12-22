#include "rots/text_formatting/argument_split.h"
#include <gtest/gtest.h>
#include <algorithm>
#include <iterator>

/* ---- get_number: splits an "N.keyword" argument in place, leaving the keyword in the
 * buffer and returning N (1 with no dot, 0 for a non-numeric N). ---- */

TEST(GetNumber, SplitsALeadingOrdinalFromTheKeywordInPlace)
{
    char buffer[16] = "2.sword";
    char* name = buffer;

    int number = get_number(&name);

    EXPECT_EQ(2, number);
    EXPECT_STREQ("sword", name);
}

TEST(GetNumber, LeavesAKeywordWithNoOrdinalUnchangedAndReturnsOne)
{
    char buffer[16] = "sword";
    char* name = buffer;

    int number = get_number(&name);

    EXPECT_EQ(1, number);
    EXPECT_STREQ("sword", name);
}

TEST(GetNumber, ReturnsZeroForANonNumericOrdinalButStillLeavesTheKeyword)
{
    char buffer[16] = "x.sword";
    char* name = buffer;

    int number = get_number(&name);

    EXPECT_EQ(0, number);
    EXPECT_STREQ("sword", name) << "The keyword is moved down before the ordinal is checked.";
}

/* ---- find_all_dots: classifies "all", "all.keyword" and a plain keyword, leaving only the
 * keyword in the buffer for "all.keyword". ---- */

TEST(FindAllDots, SplitsTheAllDotPrefixFromTheKeywordInPlace)
{
    char arg[16] = "all.sword";

    int result = find_all_dots(arg);

    EXPECT_EQ(FIND_ALLDOT, result);
    EXPECT_STREQ("sword", arg);
}

TEST(FindAllDots, LeavesABareAllArgumentUnchanged)
{
    char arg[16] = "all";

    int result = find_all_dots(arg);

    EXPECT_EQ(FIND_ALL, result);
    EXPECT_STREQ("all", arg);
}

TEST(FindAllDots, LeavesAPlainKeywordUnchanged)
{
    char arg[16] = "sword";

    int result = find_all_dots(arg);

    EXPECT_EQ(FIND_INDIV, result);
    EXPECT_STREQ("sword", arg);
}

/* ---- one_argument: copies the first word, lower-cased, and returns the rest. ---- */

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
