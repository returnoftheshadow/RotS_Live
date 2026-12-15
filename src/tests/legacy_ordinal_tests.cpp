#include "rots/text_formatting/number_text.h"
#include "../utils.h"

#include <gtest/gtest.h>

#include <cstdlib>
#include <limits>
#include <string>

TEST(AppendOrdinal, MatchesNthForEveryNumberTheGameShows)
{
    // Days run 1 to 30 and years into the thousands; a few negatives cover a corrupt value.
    std::string ordinal;
    for (int number = -30; number <= 3000; ++number) {
        char* legacy_ordinal = nth(number);
        const std::string expected_ordinal = legacy_ordinal;
        free(legacy_ordinal);

        ordinal.clear();
        append_ordinal(ordinal, number);

        EXPECT_EQ(ordinal, expected_ordinal) << "for " << number;
    }
}
