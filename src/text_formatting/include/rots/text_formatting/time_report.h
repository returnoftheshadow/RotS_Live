#pragma once

#include <string>
#include <string_view>

namespace game_time_text {
// Borrowed calendar readings and names for one hourly report.
struct TimeSnapshot {
    int hours; // Current hour in the 24-hour day.
    int day; // Zero-based day within the month.
    int year; // Year displayed as an ordinal.
    std::string_view weekday; // Name of the current weekday.
    std::string_view month; // Name of the current month.
    std::string_view moon; // Current phase name.
    bool shining; // Whether moonlight reaches the ground.
    int sunrise; // First daylight hour.
    int sunset; // First evening hour.
};

// Replace out_text with the twelve-hour time.
void build_hour_text(int hours, std::string& out_text);
// Replace out_report with the command's complete report, retaining its wire line endings.
void build_time_report(const TimeSnapshot& snapshot, std::string_view hour, std::string& out_report);
}
