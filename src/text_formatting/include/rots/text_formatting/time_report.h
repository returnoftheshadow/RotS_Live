#ifndef ROTS_TEXT_FORMATTING_TIME_REPORT_H
#define ROTS_TEXT_FORMATTING_TIME_REPORT_H

#include <string>
#include <string_view>

namespace game_time_text {
// Borrowed calendar readings and names for one hourly report.
struct TimeSnapshot {
    int hours = 0; // Current hour in the 24-hour day.
    int day = 0; // Zero-based day within the month.
    int year = 0; // Year displayed as an ordinal.
    std::string_view weekday; // Name of the current weekday.
    std::string_view month; // Name of the current month.
    std::string_view moon; // Current phase name.
    bool shining = false; // Whether the moon is up and visible.
    int sunrise = 0; // First daylight hour.
    int sunset = 0; // First evening hour.
};

// Replaces out_text with the twelve-hour time, such as "It is about 11:00 PM". hours is 0 to 23.
void build_hour_text(int hours, std::string& out_text);
// Replaces out_report with the `time` command's report, which opens with hour_text, the text
// build_hour_text() builds. Line endings are part of the output: some are "\r\n", some "\n\r".
void build_time_report(const TimeSnapshot& snapshot, std::string_view hour_text,
    std::string& out_report);
} // namespace game_time_text

#endif
