#include "rots/text_formatting/time_report.h"
#include "rots/text_formatting/number_text.h"

namespace game_time_text {
namespace {
    // The longest hour text, "It is about 12:00 PM".
    constexpr std::size_t HOUR_TEXT_CAPACITY = 20;
    // The longest report, with the longest weekday, month name and moon phase and a five-digit
    // year, is 242 characters.
    constexpr std::size_t TIME_REPORT_CAPACITY = 256;

    void append_hour_count(std::string& out_report, int hours)
    {
        append_number(out_report, hours);
        out_report += " hour";
        if (hours != 1) {
            out_report += "s";
        }
    }
} // namespace

void build_hour_text(int hours, std::string& out_text)
{
    int clock_hour = hours % 12;
    if (clock_hour == 0) {
        clock_hour = 12;
    }
    std::string_view meridiem = "AM";
    if (hours >= 12) {
        meridiem = "PM";
    }

    out_text.clear();
    out_text.reserve(HOUR_TEXT_CAPACITY);
    out_text += "It is about ";
    append_number(out_text, clock_hour);
    out_text += ":00 ";
    out_text += meridiem;
}

// The line endings mix "\r\n" and "\n\r"; clients and triggers may match on the exact text.
void build_time_report(const TimeSnapshot& snapshot, std::string_view hour_text,
    std::string& out_report)
{
    out_report.clear();
    out_report.reserve(TIME_REPORT_CAPACITY);
    out_report += hour_text;

    out_report += " on ";
    out_report += snapshot.weekday;
    out_report += ", ";

    out_report += "the ";
    append_ordinal(out_report, snapshot.day + 1);
    out_report += " day of ";
    out_report += snapshot.month;
    out_report += ".\r\n";

    out_report += "By the Steward's Reckoning, it is the ";
    append_ordinal(out_report, snapshot.year);
    out_report += " year of the fourth age of Arda.\r\n";

    out_report += "The moon is ";
    out_report += snapshot.moon;
    if (snapshot.shining) {
        out_report += " and shining.\n\r";
    } else {
        out_report += " and not shining.\n\r";
    }

    const int sunrise = snapshot.sunrise;
    const int sunset = snapshot.sunset;
    if (snapshot.hours >= sunrise && snapshot.hours < sunset) {
        out_report += "The sun will set in about ";
        append_hour_count(out_report, sunset - snapshot.hours);
        out_report += ".\r\n";
    } else {
        int hours_until_sunrise = sunrise - snapshot.hours;
        if (snapshot.hours >= 12) {
            hours_until_sunrise += 24;
        }
        out_report += "The sun will rise in about ";
        append_hour_count(out_report, hours_until_sunrise);
        out_report += ".\n\r";
    }
}

} // namespace game_time_text
