#include "rots/pulse_timing/perf_text.h"

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>

// Lets GCC and Clang check a printf-style member function's arguments. The object is argument 1.
#if defined(__GNUC__)
#define ROTS_CHECK_PRINTF(format_argument, first_value) __attribute__((format(printf, format_argument, first_value)))
#else
#define ROTS_CHECK_PRINTF(format_argument, first_value)
#endif

namespace rots::pulse_timing {

namespace {
constexpr int64_t US_PER_MS = 1000;
// Below this, times on the screen show a tenth of a millisecond.
constexpr int64_t SHOW_TENTHS_BELOW_US = 10 * US_PER_MS;
// Room for one time or date.
constexpr size_t SHORT_TEXT_SIZE = 32;
// The slow line names at most this many steps.
constexpr int SLOW_STEPS_SHOWN = 2;
constexpr int SECONDS_PER_DAY = 24 * 60 * 60;
// The last second of the year 9999, after which a year has more than four digits.
constexpr int64_t LAST_TIME_SHOWN = 253402300799;

const char* const STEP_NAMES[] = { "connections", "input", "delayed", "commands", "output",
    "prompts", "zones", "mobs", "combat", "hourly", "fast", "msdp", "autosave", "other" };
static_assert(sizeof(STEP_NAMES) / sizeof(STEP_NAMES[0]) == PERF_STEP_COUNT,
    "every step needs a name");

// What each step does, for the perf screen. 46 characters at most, to keep its line within 78.
const char* const STEP_WORK[] = { "Players connecting and leaving", "Reading what players type",
    "Finishing delayed actions, such as spells", "Commands players type", "Sending text to players",
    "Sending prompts", "Zone resets", "Mobs moving and acting", "Fighting",
    "Game hour: weather, hunger, decay", "Healing, spell effects", "Data sent to player clients",
    "Saving every player", "The rest of the game loop" };
static_assert(sizeof(STEP_WORK) / sizeof(STEP_WORK[0]) == PERF_STEP_COUNT,
    "every step needs a description");

// The perf screen only names a step whose worst time stayed below this.
constexpr int64_t QUIET_STEP_US = 1000;
// The width the perf screen's list of quiet steps wraps at.
constexpr size_t SCREEN_WIDTH = 78;

// Adds text to the end of a caller's buffer, never past its size. Once something does not fit,
// the rest is dropped.
class TextBuffer {
public:
    TextBuffer(char* out_text, size_t out_size)
        : text(out_text)
        , size(out_text == nullptr ? 0 : out_size)
        , fits(size > 0)
    {
        if (size > 0) {
            text[0] = '\0';
        }
    }

    void add(const char* format, ...) ROTS_CHECK_PRINTF(2, 3)
    {
        if (!fits) {
            return;
        }
        va_list arguments;
        va_start(arguments, format);
        const int length = vsnprintf(text + used, size - used, format, arguments);
        va_end(arguments);
        if (length < 0 || static_cast<size_t>(length) >= size - used) {
            fits = false;
            return;
        }
        used += static_cast<size_t>(length);
    }

    // True while everything added has fitted.
    bool whole() const { return fits; }

private:
    char* text;
    size_t size;
    size_t used = 0;
    bool fits;
};

// Builds text inside a signal handler, where no library function may be called.
class HandlerText {
public:
    HandlerText(char* out_text, size_t out_size)
        : text(out_text)
        , size(out_text == nullptr ? 0 : out_size)
    {
        if (size > 0) {
            text[0] = '\0';
        }
    }

    void add(const char* added)
    {
        for (; *added != '\0' && used + 1 < size; ++added) {
            text[used] = *added;
            ++used;
            text[used] = '\0';
        }
    }

    void add_number(int number)
    {
        // Room for a sign, the ten digits of any int and the NUL, filled from the end.
        char digits[12];
        size_t first = sizeof(digits) - 1;
        digits[first] = '\0';
        unsigned int left = static_cast<unsigned int>(number);
        if (number < 0) {
            left = 0u - left;
        }
        do {
            --first;
            digits[first] = static_cast<char>('0' + left % 10);
            left /= 10;
        } while (left > 0);
        if (number < 0) {
            --first;
            digits[first] = '-';
        }
        add(digits + first);
    }

    void add_two_digits(int number)
    {
        if (number < 10) {
            add("0");
        }
        add_number(number);
    }

    size_t length() const { return used; }

private:
    char* text;
    size_t size;
    size_t used = 0;
};

int days_in_year(int year)
{
    const bool is_leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    return is_leap ? 366 : 365;
}

// Adds a date such as 2026-12-22, from the days since 1970. localtime() may not be called from a
// signal handler, so it is counted out here.
void add_date(HandlerText& line, int days)
{
    int year = 1970;
    while (days >= days_in_year(year)) {
        days -= days_in_year(year);
        ++year;
    }
    const int february = days_in_year(year) - 337;
    const int month_days[] = { 31, february, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    int month = 0;
    while (days >= month_days[month]) {
        days -= month_days[month];
        ++month;
    }
    line.add_number(year);
    line.add("-");
    line.add_two_digits(month + 1);
    line.add("-");
    line.add_two_digits(days + 1);
}

// Writes when to out_text in local time, or "unknown" if it cannot be shown.
void format_time(char (&out_text)[SHORT_TEXT_SIZE], time_t when, const char* format)
{
    const struct tm* parts = localtime(&when);
    if (parts == nullptr || strftime(out_text, sizeof(out_text), format, parts) == 0) {
        snprintf(out_text, sizeof(out_text), "unknown");
    }
}

// How a duration is cut to what the screen shows.
enum class Rounding {
    Down,
    Up
};

// Writes a duration as the screen shows it: "2.7ms", or "182ms" from 10 ms up. Up is for figures
// shown as limits, which rounding down would make untrue.
void format_duration(char (&out_text)[SHORT_TEXT_SIZE], int64_t duration_us, Rounding rounding = Rounding::Down)
{
    constexpr int64_t US_PER_TENTH = US_PER_MS / 10;
    const int64_t up_to_tenth = rounding == Rounding::Up ? US_PER_TENTH - 1 : 0;
    const int64_t tenths = (duration_us + up_to_tenth) / US_PER_TENTH;
    if (duration_us < SHOW_TENTHS_BELOW_US && tenths * US_PER_TENTH < SHOW_TENTHS_BELOW_US) {
        snprintf(out_text, sizeof(out_text), "%lld.%lldms", static_cast<long long>(tenths / 10),
            static_cast<long long>(tenths % 10));
    } else {
        const int64_t up_to_ms = rounding == Rounding::Up ? US_PER_MS - 1 : 0;
        snprintf(out_text, sizeof(out_text), "%lldms",
            static_cast<long long>((duration_us + up_to_ms) / US_PER_MS));
    }
}

double to_ms(int64_t duration_us)
{
    return static_cast<double>(duration_us) / US_PER_MS;
}

long long whole_ms(int64_t duration_us)
{
    return duration_us / US_PER_MS;
}

const char* known_text(const char* text)
{
    return text == nullptr ? "unknown" : text;
}

// Fills out_order with every step, the largest value first. Equal steps keep their own order.
void order_steps(int (&out_order)[PERF_STEP_COUNT], const int64_t (&values)[PERF_STEP_COUNT])
{
    for (int i = 0; i < PERF_STEP_COUNT; ++i) {
        int place = i;
        while (place > 0 && values[out_order[place - 1]] < values[i]) {
            out_order[place] = out_order[place - 1];
            --place;
        }
        out_order[place] = i;
    }
}
// Adds what a slow or hung pulse spent its time on: processor time, the slowest steps, the
// command if typed lines were slowest, and how many were playing.
void add_pulse_details(TextBuffer& line, const PulseSample& sample, const char* command, int playing)
{
    if (sample.cpu_us < 0) {
        line.add(" (cpu unknown)");
    } else {
        line.add(" (cpu %lldms)", whole_ms(sample.cpu_us));
    }

    int order[PERF_STEP_COUNT];
    order_steps(order, sample.step_us);
    const char* separator = ": ";
    for (int i = 0; i < SLOW_STEPS_SHOWN; ++i) {
        const int step = order[i];
        if (sample.step_us[step] < US_PER_MS) {
            break;
        }
        line.add("%s%s %lldms", separator, STEP_NAMES[step], whole_ms(sample.step_us[step]));
        if (i == 0 && step == static_cast<int>(PerfStep::Commands)) {
            line.add(" (%s)", command == nullptr ? "shaping, text or menu" : command);
        }
        separator = ", ";
    }

    line.add("; %d playing", playing);
}
} // namespace

//============================================================================
LogLimiter::LogLimiter(int64_t gap)
    : gap_us(gap)
{
}

//============================================================================
bool LogLimiter::allow(int64_t now_us, uint32_t* skipped_before)
{
    if (any_allowed && now_us - last_allowed_us < gap_us) {
        ++skipped;
        return false;
    }

    if (skipped_before != nullptr) {
        *skipped_before = skipped;
    }
    skipped = 0;
    any_allowed = true;
    last_allowed_us = now_us;
    return true;
}

//============================================================================
const char* perf_step_name(PerfStep step)
{
    const int index = static_cast<int>(step);
    if (index < 0 || index >= PERF_STEP_COUNT) {
        return "?";
    }
    return STEP_NAMES[index];
}

//============================================================================
bool perf_hang_line(char* out, size_t size, const PulseSample& sample, const char* command,
    int playing)
{
    TextBuffer line(out, size);
    line.add("PERF: game was stuck for %lldms, then carried on", whole_ms(sample.total_us));
    add_pulse_details(line, sample, command, playing);
    line.add("; left out of the averages");
    return line.whole();
}

//============================================================================
size_t perf_stuck_line(char* out, size_t size, const PerfPlace& place)
{
    HandlerText line(out, size);
    if (place.local_time >= 0 && place.local_time <= LAST_TIME_SHOWN) {
        add_date(line, static_cast<int>(place.local_time / SECONDS_PER_DAY));
        const int second_of_day = static_cast<int>(place.local_time % SECONDS_PER_DAY);
        line.add(" ");
        line.add_two_digits(second_of_day / 3600);
        line.add(":");
        line.add_two_digits(second_of_day / 60 % 60);
        line.add(":");
        line.add_two_digits(second_of_day % 60);
        line.add(" :: ");
    }
    line.add("PERF: game is stuck, 5 seconds so far: ");
    if (place.command != nullptr) {
        line.add("command ");
        line.add(place.command);
        line.add(", ");
    }
    if (place.script.kind == PerfScriptKind::Script) {
        line.add("script #");
        line.add_number(place.script.number);
        line.add(" line ");
        line.add_number(place.script.line);
        line.add(", ");
    } else if (place.script.kind == PerfScriptKind::MobProgram) {
        line.add("mob ");
        line.add_number(place.script.number);
        line.add(" program ");
        line.add_number(place.script.line);
        line.add(", ");
    }
    line.add("in step: ");
    if (place.step < 0 || place.step >= PERF_STEP_COUNT) {
        line.add("unknown");
    } else {
        line.add(STEP_NAMES[place.step]);
    }
    line.add("\n");
    return line.length();
}

//============================================================================
bool perf_slow_line(char* out, size_t size, const PulseSample& sample, const char* command,
    int playing, uint32_t skipped)
{
    TextBuffer line(out, size);
    line.add("PERF: slow pulse %lldms", whole_ms(sample.total_us));
    add_pulse_details(line, sample, command, playing);
    if (skipped > 0) {
        line.add("; %u more slow pulses not logged", static_cast<unsigned>(skipped));
    }
    return line.whole();
}

//============================================================================
bool perf_network_line(char* out, size_t size, const PerfNetwork& network)
{
    TextBuffer line(out, size);
    line.add("PERF: network slow for %d of %d playing: typical %dms, usually %dms",
        network.slowed, network.playing, network.typical_ms, network.usual_ms);
    return line.whole();
}

//============================================================================
bool perf_history_header(char* out, size_t size)
{
    TextBuffer line(out, size);
    line.add("time\tbuild\tminutes\tplayers_avg\tplayers_most\tpulses\tavg_ms\tp99_ms\tworst_ms"
             "\tslow\tbehind\thangs\tlongest_hang_ms\tmemory_kb\tnet_typical_ms\tnet_worst_ms\tnet_resent");
    for (const char* name : STEP_NAMES) {
        line.add("\t%s_avg_ms\t%s_worst_ms", name, name);
    }
    line.add("\n");
    return line.whole();
}

//============================================================================
bool perf_history_row(char* out, size_t size, time_t when, const char* build, int minutes,
    const PerfWindow& window, const PerfPlayers& players, long memory_kb,
    const PerfNetwork& network)
{
    char time_text[SHORT_TEXT_SIZE];
    format_time(time_text, when, "%Y-%m-%d %H:%M");

    TextBuffer line(out, size);
    line.add("%s\t%s\t%d\t%.1f\t%d", time_text, known_text(build), minutes, players.average,
        players.most);
    line.add("\t%u\t%.3f\t%.3f\t%.3f\t%u\t%u\t%u\t%.3f\t%ld", static_cast<unsigned>(window.pulses()),
        to_ms(window.average_us()), to_ms(window.percentile_99_us()), to_ms(window.worst_us()),
        static_cast<unsigned>(window.slow()), static_cast<unsigned>(window.behind()),
        static_cast<unsigned>(window.hangs()), to_ms(window.longest_hang_us()), memory_kb);
    if (network.available) {
        line.add("\t%d\t%d\t%u", network.typical_ms, network.worst_ms,
            static_cast<unsigned>(network.resent));
    } else {
        line.add("\t-\t-\t-");
    }
    for (int i = 0; i < PERF_STEP_COUNT; ++i) {
        const PerfStep step = static_cast<PerfStep>(i);
        line.add("\t%.3f\t%.3f", to_ms(window.step_average_us(step)),
            to_ms(window.step_worst_us(step)));
    }
    line.add("\n");
    return line.whole();
}

//============================================================================
bool perf_screen(char* out, size_t size, time_t since, const char* build,
    const PerfWindow& window, int playing, long memory_kb, const PerfNetwork& network)
{
    char first[SHORT_TEXT_SIZE];
    char second[SHORT_TEXT_SIZE];
    TextBuffer screen(out, size);

    format_time(first, since, "%a %b %d %H:%M");
    screen.add("Server performance since %s (build %s)\n\r\n\r", first, known_text(build));

    screen.add("Players       %d playing\n\r", playing);
    if (memory_kb > 0) {
        screen.add("Memory        %ld MB\n\r", memory_kb / 1024);
    } else {
        screen.add("Memory        unknown\n\r");
    }
    if (network.available && network.playing == 0) {
        screen.add("Network       nobody to read\n\r\n\r");
    } else if (network.available) {
        screen.add("Network       %dms typical, %dms worst\n\r\n\r", network.typical_ms,
            network.worst_ms);
    } else {
        screen.add("Network       not available\n\r\n\r");
    }

    if (window.pulses() == 0) {
        screen.add("Pulse time    none timed yet\n\r");
    } else {
        char third[SHORT_TEXT_SIZE];
        format_duration(first, window.average_us());
        format_duration(second, window.percentile_99_us(), Rounding::Up);
        format_duration(third, window.worst_us(), Rounding::Up);
        screen.add("Pulse time    %s average, %s for 99%% of pulses, %s worst\n\r", first, second, third);
        format_time(first, window.worst_when(), "%b %d %H:%M");
        screen.add("Worst pulse   %s\n\r", first);
        screen.add("Slow pulses   %u took %lldms or more, %u took over %lldms\n\r",
            static_cast<unsigned>(window.slow()), whole_ms(PERF_SLOW_US),
            static_cast<unsigned>(window.behind()), whole_ms(PERF_BEHIND_US));
    }
    if (window.hangs() > 0) {
        format_duration(first, window.longest_hang_us());
        format_time(second, window.longest_hang_when(), "%b %d %H:%M");
        screen.add("Hangs         %u took %lld seconds or more, longest %s at %s\n\r",
            static_cast<unsigned>(window.hangs()), whole_ms(PERF_HANG_US) / 1000, first, second);
    } else {
        screen.add("Hangs         0\n\r");
    }

    if (window.pulses() == 0) {
        return screen.whole();
    }

    int64_t worst[PERF_STEP_COUNT];
    for (int i = 0; i < PERF_STEP_COUNT; ++i) {
        worst[i] = window.step_worst_us(static_cast<PerfStep>(i));
    }
    int order[PERF_STEP_COUNT];
    order_steps(order, worst);

    bool any_row = false;
    for (const int index : order) {
        const PerfStep step = static_cast<PerfStep>(index);
        if (!window.step_ever_ran(step) || worst[index] < QUIET_STEP_US) {
            continue;
        }
        if (!any_row) {
            screen.add("\n\rStep         Average     Worst  What it does\n\r"
                       "-----------------------------------------------------------------------------\n\r");
            any_row = true;
        }
        format_duration(first, window.step_average_us(step));
        format_duration(second, window.step_worst_us(step));
        screen.add("%-12s %7s %9s  %s\n\r", STEP_NAMES[index], first, second, STEP_WORK[index]);
    }

    const char* const label = "Under 1ms: ";
    size_t column = 0;
    for (const int index : order) {
        if (!window.step_ever_ran(static_cast<PerfStep>(index)) || worst[index] >= QUIET_STEP_US) {
            continue;
        }
        const size_t length = strlen(STEP_NAMES[index]);
        if (column == 0) {
            screen.add("\n\r%s%s", label, STEP_NAMES[index]);
            column = strlen(label) + length;
        } else if (column + 2 + length + 1 > SCREEN_WIDTH) { // the 1 is a comma that may follow
            screen.add(",\n\r%*s%s", static_cast<int>(strlen(label)), "", STEP_NAMES[index]);
            column = strlen(label) + length;
        } else {
            screen.add(", %s", STEP_NAMES[index]);
            column += 2 + length;
        }
    }
    if (column > 0) {
        screen.add("\n\r");
    }
    return screen.whole();
}

} // namespace rots::pulse_timing
