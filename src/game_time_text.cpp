#include "game_time_text.h"

#include "rots/text_formatting/time_report.h"
#include "structs.h"

#include <cstddef>
#include <string>
#include <string_view>

extern struct time_info_data time_info;
extern struct weather_data weather_info;
extern int sun_events[12][2];
extern char* weekdays[];
extern char* month_name[];
extern char* moon_phase[];

namespace game_time_text {

namespace {

// The hour as hour_text() returns it; rebuilt by refresh().
std::string cached_hour_text;
// The `time` command report as time_report() returns it; rebuilt by refresh().
std::string cached_time_report;

} // namespace

void refresh()
{
    // Building in place keeps each string's buffer, so after the first hour a refresh allocates
    // nothing.
    build_hour_text(time_info.hours, cached_hour_text);
    const int weekday = ((30 * time_info.month) + time_info.day + 1) % 7;
    const TimeSnapshot snapshot { time_info.hours, time_info.day, time_info.year,
        weekdays[weekday], month_name[time_info.month], moon_phase[weather_info.moonphase],
        weather_info.moonlight != 0, sun_events[time_info.month][0], sun_events[time_info.month][1] };
    build_time_report(snapshot, cached_hour_text, cached_time_report);
}

const std::string& hour_text()
{
    return cached_hour_text;
}

const std::string& time_report()
{
    return cached_time_report;
}

} // namespace game_time_text
