#include "../utils.h"
#include "rots/text_formatting/number_text.h"

#include <gtest/gtest.h>

#include <cstdlib>
#include <string>

TEST(AppendOrdinal, MatchesNthForDaysRanksAndYearsUpToThreeThousand)
{
    // Covers days, player-kill ranks and years; the negatives stand for a corrupt saved value.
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
