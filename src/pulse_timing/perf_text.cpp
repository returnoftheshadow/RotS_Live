#include "rots/pulse_timing/perf_text.h"

#include <algorithm>
#include <array>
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
    constexpr std::int64_t US_PER_MS = 1000;
    // Below this, times on the screen show a tenth of a millisecond.
    constexpr std::int64_t SHOW_TENTHS_BELOW_US = 10 * US_PER_MS;
    // Room for one time or date.
    constexpr std::size_t SHORT_TEXT_SIZE = 32;
    // The slow line names at most this many steps.
    constexpr int SLOW_STEPS_SHOWN = 2;
    constexpr int SECONDS_PER_DAY = 24 * 60 * 60;
    // The last second of the year 9999, after which a year has more than four digits.
    constexpr std::int64_t LAST_TIME_SHOWN = 253402300799;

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
    constexpr std::int64_t QUIET_STEP_US = 1000;
    // The width the perf screen's list of quiet steps wraps at.
    constexpr std::size_t SCREEN_WIDTH = 78;

    // Returns size when text is non-null, or 0 otherwise.
    std::size_t safe_buffer_size(const char* text, std::size_t size)
    {
        if (text == nullptr) {
            return 0;
        }

        return size;
    }

// Appends formatted text into a caller-owned buffer without overflowing it. Once any append fails
// to fit, subsequent appends are ignored.
class TextBuffer {
public:
    // Binds to out_text with capacity buffer_size bytes and NUL-terminates it when non-empty.
    TextBuffer(char* out_text, std::size_t buffer_size)
        : text(out_text)
        , size(safe_buffer_size(out_text, buffer_size))
        , fits(size > 0)
    {
        if (size > 0) {
            text[0] = '\0';
        }
    }

    // Appends printf-formatted text if the buffer has not already overflowed.
    void add(const char* format, ...) ROTS_CHECK_PRINTF(2, 3)
    {
        if (!fits) {
            return;
        }

        va_list arguments;
        va_start(arguments, format);
        const int length = std::vsnprintf(text + used, size - used, format, arguments);
        va_end(arguments);
        if (length < 0 || static_cast<std::size_t>(length) >= size - used) {
            fits = false;
            return;
        }

        used += static_cast<std::size_t>(length);
    }

    // Returns true if every append so far fit within the buffer.
    bool whole() const { return fits; }

private:
    // Caller-owned destination character buffer.
    char* text;
    // Total byte capacity of text (0 when text is null).
    std::size_t size;
    // Number of bytes currently written excluding the trailing NUL.
    std::size_t used = 0;
    // False once an append fails or overflows the remaining capacity.
    bool fits;
};

// Signal-handler-safe string builder that avoids all standard library calls.
class HandlerText {
public:
    // Binds to out_text with capacity buffer_size bytes and NUL-terminates it when non-empty.
    HandlerText(char* out_text, std::size_t buffer_size)
        : text(out_text)
        , size(safe_buffer_size(out_text, buffer_size))
    {
        if (size > 0) {
            text[0] = '\0';
        }
    }

    // Appends NUL-terminated string added, truncating cleanly at the buffer capacity.
    void add(const char* added)
    {
        for (; *added != '\0' && used + 1 < size; ++added) {
            text[used] = *added;
            ++used;
            text[used] = '\0';
        }
    }

    // Appends signed base-10 integer number without calling stdio formatting routines.
    void add_number(int number)
    {
        // Room for a sign, up to 10 decimal digits for 32-bit int, and the trailing NUL.
        char digits[12];
        std::size_t first = sizeof(digits) - 1;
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

    // Appends number as at least two decimal digits with a leading zero when below 10.
    void add_two_digits(int number)
    {
        if (number < 10) {
            add("0");
        }

        add_number(number);
    }

    // Returns the number of characters written excluding the trailing NUL.
    std::size_t length() const { return used; }

private:
    // Caller-owned destination character buffer.
    char* text;
    // Total byte capacity of text (0 when text is null).
    std::size_t size;
    // Number of bytes currently written excluding the trailing NUL.
    std::size_t used = 0;
};

// Returns 366 for Gregorian leap years and 365 otherwise.
int days_in_year(int year)
{
    const bool is_leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    if (is_leap) {
        return 366;
    }

    return 365;
}

// Appends YYYY-MM-DD from days since 1970-01-01 to out_line without calling localtime().
void add_date(HandlerText& out_line, int days)
{
    int year = 1970;
    int year_days = days_in_year(year);
    while (days >= year_days) {
        days -= year_days;
        ++year;
        year_days = days_in_year(year);
    }

    const int february = year_days - 337;
    const int month_days[] = { 31, february, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    int month = 0;
    while (days >= month_days[month]) {
        days -= month_days[month];
        ++month;
    }

    out_line.add_number(year);
    out_line.add("-");
    out_line.add_two_digits(month + 1);
    out_line.add("-");
    out_line.add_two_digits(days + 1);
}

// Writes when to out_text in local time, or "unknown" if formatting fails.
void format_time(char (&out_text)[SHORT_TEXT_SIZE], std::time_t when, const char* format)
{
    const std::tm* const parts = std::localtime(&when);
    if (parts == nullptr) {
        std::snprintf(out_text, sizeof(out_text), "unknown");
        return;
    }

    const std::size_t written = std::strftime(out_text, sizeof(out_text), format, parts);
    if (written == 0) {
        std::snprintf(out_text, sizeof(out_text), "unknown");
    }
}

// Controls whether a formatted duration rounds down or up to the displayed precision.
enum class Rounding {
    DOWN,
    UP
};

// Writes duration_us as "2.7ms" below 10 ms or "182ms" from 10 ms up. Rounding::UP ensures upper
// bounds shown on screen never understate the measured time.
void format_duration(char (&out_text)[SHORT_TEXT_SIZE], std::int64_t duration_us,
    Rounding rounding = Rounding::DOWN)
{
    constexpr std::int64_t US_PER_TENTH = US_PER_MS / 10;
    std::int64_t up_to_tenth = 0;
    if (rounding == Rounding::UP) {
        up_to_tenth = US_PER_TENTH - 1;
    }

    const std::int64_t tenths = (duration_us + up_to_tenth) / US_PER_TENTH;
    if (duration_us < SHOW_TENTHS_BELOW_US && tenths * US_PER_TENTH < SHOW_TENTHS_BELOW_US) {
        std::snprintf(out_text, sizeof(out_text), "%lld.%lldms", static_cast<long long>(tenths / 10),
            static_cast<long long>(tenths % 10));
    } else {
        std::int64_t up_to_ms = 0;
        if (rounding == Rounding::UP) {
            up_to_ms = US_PER_MS - 1;
        }

        std::snprintf(out_text, sizeof(out_text), "%lldms",
            static_cast<long long>((duration_us + up_to_ms) / US_PER_MS));
    }
}

double to_ms(std::int64_t duration_us)
{
    return static_cast<double>(duration_us) / US_PER_MS;
}

long long whole_ms(std::int64_t duration_us)
{
    return duration_us / US_PER_MS;
}

// Returns text when non-null, or "unknown" otherwise.
const char* known_text(const char* text)
{
    if (text == nullptr) {
        return "unknown";
    }

    return text;
}

// Fills out_order with every step index sorted descending by values, preserving order on ties.
void order_steps(std::array<int, PERF_STEP_COUNT>& out_order,
    const std::array<std::int64_t, PERF_STEP_COUNT>& values)
{
    for (int step_index = 0; step_index < PERF_STEP_COUNT; ++step_index) {
        int place = step_index;
        while (place > 0
            && values[static_cast<std::size_t>(out_order[static_cast<std::size_t>(place - 1)])]
                < values[static_cast<std::size_t>(step_index)]) {
            out_order[static_cast<std::size_t>(place)] = out_order[static_cast<std::size_t>(place - 1)];
            --place;
        }

        out_order[static_cast<std::size_t>(place)] = step_index;
    }
}

// Appends CPU time, the slowest steps, the command name when commands dominated, and player count
// to out_line.
void add_pulse_details(TextBuffer& out_line, const PulseSample& sample, const char* command, int playing)
{
    if (sample.cpu_us < 0) {
        out_line.add(" (cpu unknown)");
    } else {
        const long long cpu_ms = whole_ms(sample.cpu_us);
        out_line.add(" (cpu %lldms)", cpu_ms);
    }

    std::array<int, PERF_STEP_COUNT> order { };
    order_steps(order, sample.step_us);
    const char* separator = ": ";
    for (int shown_index = 0; shown_index < SLOW_STEPS_SHOWN; ++shown_index) {
        const int step = order[static_cast<std::size_t>(shown_index)];
        const std::size_t step_slot = static_cast<std::size_t>(step);
        if (sample.step_us[step_slot] < US_PER_MS) {
            break;
        }

        const long long step_ms = whole_ms(sample.step_us[step_slot]);
        out_line.add("%s%s %lldms", separator, STEP_NAMES[step_slot], step_ms);
        if (shown_index == 0 && step == static_cast<int>(PerfStep::COMMANDS)) {
            const char* command_label = "shaping, text or menu";
            if (command != nullptr) {
                command_label = command;
            }

            out_line.add(" (%s)", command_label);
        }

        separator = ", ";
    }

    out_line.add("; %d playing", playing);
}
} // namespace

const char* perf_step_name(PerfStep step)
{
    const int index = static_cast<int>(step);
    if (index < 0 || index >= PERF_STEP_COUNT) {
        return "?";
    }

    return STEP_NAMES[index];
}

bool perf_hang_line(char* out_buffer, std::size_t size, const PulseSample& sample, const char* command,
    int playing)
{
    TextBuffer line(out_buffer, size);
    const long long total_ms = whole_ms(sample.total_us);
    line.add("PERF: game was stuck for %lldms, then carried on", total_ms);
    add_pulse_details(line, sample, command, playing);
    line.add("; left out of the averages");
    return line.whole();
}

std::size_t perf_stuck_line(char* out_buffer, std::size_t size, const PerfPlace& place)
{
    HandlerText line(out_buffer, size);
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

    if (place.script.kind == PerfScriptKind::SCRIPT) {
        line.add("script #");
        line.add_number(place.script.number);
        line.add(" line ");
        line.add_number(place.script.line);
        line.add(", ");
    } else if (place.script.kind == PerfScriptKind::MOB_PROGRAM) {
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

bool perf_slow_line(char* out_buffer, std::size_t size, const PulseSample& sample, const char* command,
    int playing, std::uint32_t skipped)
{
    TextBuffer line(out_buffer, size);
    const long long total_ms = whole_ms(sample.total_us);
    line.add("PERF: slow pulse %lldms", total_ms);
    add_pulse_details(line, sample, command, playing);
    if (skipped > 0) {
        line.add("; %u more slow pulses not logged", static_cast<unsigned>(skipped));
    }

    return line.whole();
}

bool perf_network_line(char* out_buffer, std::size_t size, const PerfNetwork& network)
{
    TextBuffer line(out_buffer, size);
    line.add("PERF: network slow for %d of %d playing: typical %dms, usually %dms",
        network.slowed, network.playing, network.typical_ms, network.usual_ms);
    return line.whole();
}

bool perf_history_header(char* out_buffer, std::size_t size)
{
    TextBuffer line(out_buffer, size);
    line.add("time\tbuild\tminutes\tplayers_avg\tplayers_most\tpulses\tavg_ms\tp99_ms\tworst_ms"
             "\tslow\tbehind\thangs\tlongest_hang_ms\tmemory_kb\tnet_typical_ms\tnet_worst_ms\tnet_resent");
    for (const char* name : STEP_NAMES) {
        line.add("\t%s_avg_ms\t%s_worst_ms", name, name);
    }

    line.add("\n");
    return line.whole();
}

bool perf_history_row(char* out_buffer, std::size_t size, std::time_t when, const char* build, int minutes,
    const PerfWindow& window, const PerfPlayers& players, long memory_kb,
    const PerfNetwork& network)
{
    char time_text[SHORT_TEXT_SIZE];
    format_time(time_text, when, "%Y-%m-%d %H:%M");

    const char* const build_text = known_text(build);
    const unsigned pulses = static_cast<unsigned>(window.pulses());
    const std::int64_t average_us = window.average_us();
    const double average_ms = to_ms(average_us);
    const std::int64_t p99_us = window.percentile_99_us();
    const double p99_ms = to_ms(p99_us);
    const std::int64_t worst_us = window.worst_us();
    const double worst_ms = to_ms(worst_us);
    const unsigned slow_count = static_cast<unsigned>(window.slow());
    const unsigned behind_count = static_cast<unsigned>(window.behind());
    const unsigned hang_count = static_cast<unsigned>(window.hangs());
    const std::int64_t longest_hang_us = window.longest_hang_us();
    const double longest_hang_ms = to_ms(longest_hang_us);

    TextBuffer line(out_buffer, size);
    line.add("%s\t%s\t%d\t%.1f\t%d", time_text, build_text, minutes, players.average, players.most);
    line.add("\t%u\t%.3f\t%.3f\t%.3f\t%u\t%u\t%u\t%.3f\t%ld", pulses, average_ms, p99_ms, worst_ms,
        slow_count, behind_count, hang_count, longest_hang_ms, memory_kb);
    if (network.available) {
        line.add("\t%d\t%d\t%u", network.typical_ms, network.worst_ms,
            static_cast<unsigned>(network.resent));
    } else {
        line.add("\t-\t-\t-");
    }

    for (int step_index = 0; step_index < PERF_STEP_COUNT; ++step_index) {
        const PerfStep step = static_cast<PerfStep>(step_index);
        const std::int64_t step_average_us = window.step_average_us(step);
        const double step_average_ms = to_ms(step_average_us);
        const std::int64_t step_worst_us = window.step_worst_us(step);
        const double step_worst_ms = to_ms(step_worst_us);
        line.add("\t%.3f\t%.3f", step_average_ms, step_worst_ms);
    }

    line.add("\n");
    return line.whole();
}

bool perf_screen(char* out_buffer, std::size_t size, std::time_t since, const char* build,
    const PerfWindow& window, int playing, long memory_kb, const PerfNetwork& network)
{
    char first[SHORT_TEXT_SIZE];
    char second[SHORT_TEXT_SIZE];
    TextBuffer screen(out_buffer, size);

    const char* const build_text = known_text(build);
    format_time(first, since, "%a %b %d %H:%M");
    screen.add("Server performance since %s (build %s)\n\r\n\r", first, build_text);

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
        const std::int64_t average_us = window.average_us();
        const std::int64_t p99_us = window.percentile_99_us();
        const std::int64_t worst_us = window.worst_us();
        format_duration(first, average_us);
        format_duration(second, p99_us, Rounding::UP);
        format_duration(third, worst_us, Rounding::UP);
        screen.add("Pulse time    %s average, %s for 99%% of pulses, %s worst\n\r", first, second, third);

        const std::time_t worst_when = window.worst_when();
        format_time(first, worst_when, "%b %d %H:%M");
        screen.add("Worst pulse   %s\n\r", first);

        const unsigned slow_count = static_cast<unsigned>(window.slow());
        const long long slow_ms = whole_ms(PERF_SLOW_US);
        const unsigned behind_count = static_cast<unsigned>(window.behind());
        const long long behind_ms = whole_ms(PERF_BEHIND_US);
        screen.add("Slow pulses   %u took %lldms or more, %u took over %lldms\n\r",
            slow_count, slow_ms, behind_count, behind_ms);
    }

    if (window.hangs() > 0) {
        const std::int64_t longest_hang_us = window.longest_hang_us();
        const std::time_t longest_hang_when = window.longest_hang_when();
        const unsigned hang_count = static_cast<unsigned>(window.hangs());
        const long long hang_seconds = whole_ms(PERF_HANG_US) / 1000;
        format_duration(first, longest_hang_us);
        format_time(second, longest_hang_when, "%b %d %H:%M");
        screen.add("Hangs         %u took %lld seconds or more, longest %s at %s\n\r",
            hang_count, hang_seconds, first, second);
    } else {
        screen.add("Hangs         0\n\r");
    }

    if (window.pulses() == 0) {
        return screen.whole();
    }

    std::array<std::int64_t, PERF_STEP_COUNT> worst { };
    for (int step_index = 0; step_index < PERF_STEP_COUNT; ++step_index) {
        worst[static_cast<std::size_t>(step_index)] = window.step_worst_us(static_cast<PerfStep>(step_index));
    }

    std::array<int, PERF_STEP_COUNT> order { };
    order_steps(order, worst);

    bool any_row = false;
    for (const int index : order) {
        const PerfStep step = static_cast<PerfStep>(index);
        const std::size_t slot = static_cast<std::size_t>(index);
        if (!window.step_ever_ran(step) || worst[slot] < QUIET_STEP_US) {
            continue;
        }

        if (!any_row) {
            screen.add("\n\rStep         Average     Worst  What it does\n\r"
                       "-----------------------------------------------------------------------------\n\r");
            any_row = true;
        }

        const std::int64_t step_average_us = window.step_average_us(step);
        const std::int64_t step_worst_us = window.step_worst_us(step);
        format_duration(first, step_average_us);
        format_duration(second, step_worst_us);
        screen.add("%-12s %7s %9s  %s\n\r", STEP_NAMES[slot], first, second, STEP_WORK[slot]);
    }

    const char* const label = "Under 1ms: ";
    const std::size_t label_length = std::strlen(label);
    std::size_t column = 0;
    for (const int index : order) {
        const PerfStep step = static_cast<PerfStep>(index);
        const std::size_t slot = static_cast<std::size_t>(index);
        if (!window.step_ever_ran(step) || worst[slot] >= QUIET_STEP_US) {
            continue;
        }

        const std::size_t length = std::strlen(STEP_NAMES[slot]);
        // Reserve one trailing column for a comma that may follow this name.
        if (column == 0) {
            screen.add("\n\r%s%s", label, STEP_NAMES[slot]);
            column = label_length + length;
        } else if (column + 2 + length + 1 > SCREEN_WIDTH) {
            screen.add(",\n\r%*s%s", static_cast<int>(label_length), "", STEP_NAMES[slot]);
            column = label_length + length;
        } else {
            screen.add(", %s", STEP_NAMES[slot]);
            column += 2 + length;
        }
    }

    if (column > 0) {
        screen.add("\n\r");
    }

    return screen.whole();
}

} // namespace rots::pulse_timing
