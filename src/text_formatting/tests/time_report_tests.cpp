#include "rots/text_formatting/time_report.h"
#include <gtest/gtest.h>

TEST(TimeReport, SwitchesAtSunriseAndSunsetAndPreservesWireLineEndings)
{
    game_time_text::TimeSnapshot snapshot { 6, 0, 11, "Day", "Month", "full", true, 6, 18 };
    std::string report;
    build_time_report(snapshot, "hour", report);
    EXPECT_EQ("hour on Day, the 1st day of Month.\r\n"
              "By the Steward's Reckoning, it is the 11th year of the fourth age of Arda.\r\n"
              "The moon is full and shining.\n\rThe sun will set in about 12 hours.\r\n",
        report);
    snapshot.hours = 18;
    snapshot.shining = false;
    build_time_report(snapshot, "hour", report);
    EXPECT_NE(std::string::npos,
        report.find("and not shining.\n\rThe sun will rise in about 12 hours.\n\r"));
}
