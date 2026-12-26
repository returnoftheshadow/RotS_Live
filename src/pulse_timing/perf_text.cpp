#include "rots/pulse_timing/perf_text.h"

#include <algorithm>
#include <array>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>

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
    // Room for what a pulse's slowest step ran.
    constexpr std::size_t CAUSE_TEXT_SIZE = 256;
    // The slow line names at most this many steps.
    constexpr int SLOW_STEPS_SHOWN = 2;
    constexpr int SECONDS_PER_DAY = 24 * 60 * 60;
    // The last second of the year 9999, after which a year has more than four digits.
    constexpr std::int64_t LAST_TIME_SHOWN = 253402300799;

    const char* const STEP_NAMES[] = { "connections", "input", "delayed", "commands", "output",
        "prompts", "zones", "mobs", "combat", "hourly", "fast", "msdp", "autosave", "other" };
    static_assert(sizeof(STEP_NAMES) / sizeof(STEP_NAMES[0]) == PERF_STEP_COUNT,
        "every step needs a name");

    // What each step does, for the perf screen. 44 characters at most, to keep its line within 78.
    const char* const STEP_WORK[] = { "Players connecting and leaving", "Reading what players type",
        "Finishing delayed actions, such as spells", "Commands players type", "Sending text to players",
        "Sending prompts", "Zone resets", "Mobs moving and acting", "Fighting",
        "Game hour: weather, hunger, decay", "Healing, spell effects", "Data sent to player clients",
        "Saving every player", "The rest of the game loop" };
    static_assert(sizeof(STEP_WORK) / sizeof(STEP_WORK[0]) == PERF_STEP_COUNT,
        "every step needs a description");

    // The perf screen only names a step whose worst time stayed below this.
    constexpr std::int64_t QUIET_STEP_US = 1000;
    // The most columns read from a history file.
    constexpr int MOST_COLUMNS = 128;
    // The largest number believed in a history file: a damaged one must not give a line too long
    // for the screen.
    constexpr double MOST_BELIEVED = 1e9;
    constexpr long KB_PER_MB = 1024;
    constexpr double KB_PER_GB = 1024.0 * 1024.0;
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

// Returns true when a run took long enough to show.
bool is_shown(std::int64_t took_us)
{
    return took_us >= US_PER_MS;
}

// Returns true when script ran and took long enough to show.
bool is_script_shown(const PerfScriptRun& script)
{
    return script.kind != PerfScriptKind::NONE && is_shown(script.took_us);
}

// Appends separator, then a script or program with its own time, unless it was quick. A program is
// shown with its mob unless that is mob, already named.
void add_script(TextBuffer& out_line, const PerfScriptRun& script, int mob, const char* separator)
{
    if (!is_script_shown(script)) {
        return;
    }

    if (script.kind == PerfScriptKind::SCRIPT) {
        out_line.add("%sscript #%d", separator, script.number);
    } else if (script.number == mob) {
        out_line.add("%sprogram #%d", separator, script.program);
    } else {
        out_line.add("%sprogram #%d of mob #%d", separator, script.program, script.number);
    }

    const long long script_ms = whole_ms(script.took_us);
    out_line.add(" took %lldms", script_ms);
}

// Appends what the action was and what it ran, each with its own time, such as
// " (mob #1234 took 306ms, script #567 took 300ms)". Appends nothing for an action that was not
// timed, was quick, or has nothing to name it by.
void add_action(TextBuffer& out_line, const PerfAction& action)
{
    const bool has_owner = action.zone >= 0 || action.mob >= 0;
    const bool script_shown = is_script_shown(action.script);
    const bool command_shown = action.command != nullptr && is_shown(action.command_us);
    if (!is_shown(action.took_us) || !(has_owner || script_shown || command_shown)) {
        return;
    }

    out_line.add(" (");
    const char* separator = "";
    if (has_owner) {
        if (action.zone >= 0) {
            out_line.add("zone #%d", action.zone);
        } else {
            out_line.add("mob #%d", action.mob);
        }

        if (action.program >= 0) {
            out_line.add(", program #%d", action.program);
        }

        const long long action_ms = whole_ms(action.took_us);
        out_line.add(" took %lldms", action_ms);
        separator = ", ";
    }

    add_script(out_line, action.script, action.mob, separator);
    if (script_shown) {
        separator = ", ";
    }

    if (command_shown) {
        const long long command_ms = whole_ms(action.command_us);
        out_line.add("%scommand %s took %lldms", separator, action.command, command_ms);
    }

    out_line.add(")");
}

// Appends what the slowest typed line was and the script it ran.
void add_typed_line(TextBuffer& out_line, const PerfPulseReport& report)
{
    const char* command_label = "shaping, text or menu";
    if (report.command != nullptr) {
        command_label = report.command;
    }

    out_line.add(" (%s", command_label);
    if (is_shown(report.command_us)) {
        const long long command_ms = whole_ms(report.command_us);
        out_line.add(" took %lldms", command_ms);
    }

    add_script(out_line, report.command_script, -1, ", ");
    out_line.add(")");
}

// Appends what the server was doing around a slow pulse.
void add_server(TextBuffer& out_line, const PerfServerUse& server)
{
    if (!server.cpu_known && !server.disk_known) {
        out_line.add("; server unknown");
        return;
    }

    out_line.add("; server: ");
    if (server.cpu_known) {
        out_line.add("host took %lldms", static_cast<long long>(server.host_took_ms));
    } else {
        out_line.add("host unknown");
    }

    if (server.disk_known) {
        out_line.add(", disk wait %lldms or more", static_cast<long long>(server.disk_wait_ms));
    } else {
        out_line.add(", disk unknown");
    }

    out_line.add(" in %llds", static_cast<long long>(server.elapsed_us / (1000 * US_PER_MS)));
}

// Appends at most most_shown of the slowest steps, with what ran in them. separator goes before the
// first.
void add_slowest_steps(TextBuffer& out_line, const PerfPulseReport& report, int most_shown,
    const char* separator)
{
    const PulseSample& sample = report.sample;
    std::array<int, PERF_STEP_COUNT> order { };
    order_steps(order, sample.step_us);
    for (int shown_index = 0; shown_index < most_shown; ++shown_index) {
        const int step = order[static_cast<std::size_t>(shown_index)];
        const std::size_t step_slot = static_cast<std::size_t>(step);
        if (!is_shown(sample.step_us[step_slot])) {
            break;
        }

        const long long step_ms = whole_ms(sample.step_us[step_slot]);
        out_line.add("%s%s %lldms", separator, STEP_NAMES[step_slot], step_ms);
        if (step != static_cast<int>(PerfStep::COMMANDS)) {
            add_action(out_line, report.actions[step_slot]);
        } else if (shown_index == 0 || is_shown(report.command_us)) {
            add_typed_line(out_line, report);
        }

        separator = ", ";
    }
}

// Appends what a slow or hung pulse spent its time on: processor time, the slowest steps with what
// ran in them, log writes, what the server was doing, and the player count.
void add_pulse_details(TextBuffer& out_line, const PerfPulseReport& report)
{
    const PulseSample& sample = report.sample;
    if (sample.cpu_us < 0) {
        out_line.add(" (cpu unknown)");
    } else {
        const long long cpu_ms = whole_ms(sample.cpu_us);
        out_line.add(" (cpu %lldms)", cpu_ms);
    }

    add_slowest_steps(out_line, report, SLOW_STEPS_SHOWN, ": ");
    const long long log_ms = whole_ms(sample.log_us);
    out_line.add("; log writes %lldms", log_ms);
    add_server(out_line, report.server);
    out_line.add("; %d playing", report.playing);
}

// Appends an average and a worst percentage as two columns, or "-" for each with no readings.
void add_percent_columns(TextBuffer& out_line, const PerfPercent& percent)
{
    if (percent.count == 0) {
        out_line.add("\t-\t-");
        return;
    }

    out_line.add("\t%.1f\t%.1f", percent.sum / percent.count, percent.worst);
}

// Appends a whole number as a column, or "-" when it is not known.
void add_known_column(TextBuffer& out_line, bool is_known, std::int64_t value)
{
    if (is_known) {
        out_line.add("\t%lld", static_cast<long long>(value));
    } else {
        out_line.add("\t-");
    }
}

// Appends a time as a column of milliseconds, or "-" when there was nothing to measure. A 0 would
// pass for the best result there is.
void add_ms_column(TextBuffer& out_line, bool is_known, std::int64_t duration_us)
{
    if (is_known) {
        const double duration_ms = to_ms(duration_us);
        out_line.add("\t%.3f", duration_ms);
    } else {
        out_line.add("\t-");
    }
}

// Writes duration_us as format_duration does, or "-" when there was nothing to measure.
void format_known_duration(char (&out_text)[SHORT_TEXT_SIZE], bool is_known, std::int64_t duration_us,
    Rounding rounding = Rounding::DOWN)
{
    if (is_known) {
        format_duration(out_text, duration_us, rounding);
    } else {
        std::snprintf(out_text, sizeof(out_text), "-");
    }
}

// Appends the players playing now and their connections.
void add_now(TextBuffer& out_screen, const PerfScreen& screen)
{
    out_screen.add("Right now\n\r  Players       %d playing\n\r  Network       ", screen.playing);
    if (!screen.network.available) {
        out_screen.add("not available\n\r");
    } else if (screen.network.playing == 0) {
        out_screen.add("nobody to read\n\r");
    } else {
        out_screen.add("%dms typical, %dms worst\n\r", screen.network.typical_ms, screen.network.worst_ms);
    }
}

// Returns how many decimals a percentage is shown with: one below 1, so that a small one does not
// read as none.
int percent_decimals(double percent)
{
    if (percent > 0 && percent < 1) {
        return 1;
    }

    return 0;
}

// Appends a percentage, or "unknown" when it is not known.
void add_percent(TextBuffer& out_screen, bool is_known, double percent)
{
    if (!is_known) {
        out_screen.add("unknown");
        return;
    }

    const int decimals = percent_decimals(percent);
    out_screen.add("%.*f%%", decimals, percent);
}

// Returns the ending that makes a counted word plural when count is not 1.
const char* plural_ending(std::uint32_t count)
{
    if (count == 1) {
        return "";
    }

    return "s";
}

// Appends the hangs and late wake-ups of a minute, which its pulse times leave out. Appends nothing
// without any.
void add_freezes(TextBuffer& out_screen, const PerfWindow& window)
{
    const std::uint32_t hang_count = window.hangs();
    const std::uint32_t late_count = window.late();
    if (hang_count == 0 && late_count == 0) {
        return;
    }

    char longest[SHORT_TEXT_SIZE];
    out_screen.add("  Freezes       ");
    if (hang_count > 0) {
        const std::int64_t longest_hang_us = window.longest_hang_us();
        format_duration(longest, longest_hang_us);
        const char* const ending = plural_ending(hang_count);
        out_screen.add("%u hang%s, longest %s", static_cast<unsigned>(hang_count), ending, longest);
    }

    if (hang_count > 0 && late_count > 0) {
        out_screen.add("; ");
    }

    if (late_count > 0) {
        const std::int64_t late_worst_us = window.late_worst_us();
        format_duration(longest, late_worst_us, Rounding::UP);
        const char* const ending = plural_ending(late_count);
        out_screen.add("%u late wake-up%s, worst %s", static_cast<unsigned>(late_count), ending, longest);
    }

    out_screen.add("\n\r");
}

// Appends the last whole minute of the server and the game.
void add_last_minute(TextBuffer& out_screen, const PerfScreen& screen)
{
    out_screen.add("\n\rLast minute\n\r");
    if (screen.minute == nullptr) {
        out_screen.add("  The first minute is not over yet.\n\r");
        return;
    }

    out_screen.add("  Whole server  CPU ");
    add_percent(out_screen, screen.server.cpu_known, screen.server.cpu_percent);
    if (screen.server_memory_total_kb > 0) {
        const double used_gb = static_cast<double>(screen.server_memory_used_kb) / KB_PER_GB;
        const double total_gb = static_cast<double>(screen.server_memory_total_kb) / KB_PER_GB;
        out_screen.add(", memory %.1f of %.1f GB", used_gb, total_gb);
    }

    if (screen.server_load >= 0) {
        out_screen.add(", load %.2f", screen.server_load);
    }

    out_screen.add("\n\r  Game          CPU ");
    add_percent(out_screen, screen.game_cpu_percent >= 0, screen.game_cpu_percent);
    if (screen.game_memory_kb > 0) {
        out_screen.add(", memory %ld MB", screen.game_memory_kb / KB_PER_MB);
    }

    char average[SHORT_TEXT_SIZE];
    char worst[SHORT_TEXT_SIZE];
    const bool has_average = screen.minute->averaged() > 0;
    const std::int64_t average_us = screen.minute->average_us();
    const bool has_worst = screen.minute->pulses() > 0;
    const std::int64_t worst_us = screen.minute->worst_us();
    format_known_duration(average, has_average, average_us);
    format_known_duration(worst, has_worst, worst_us, Rounding::UP);
    out_screen.add("\n\r  Pulses        %s average, %s worst\n\r", average, worst);
    add_freezes(out_screen, *screen.minute);

    char log_total[SHORT_TEXT_SIZE];
    char log_longest[SHORT_TEXT_SIZE];
    format_duration(log_total, screen.log_us);
    // Rounded as the total is, so never above it.
    format_duration(log_longest, screen.log_worst_us);
    out_screen.add("  Log writes    %s in all, longest %s\n\r", log_total, log_longest);

    out_screen.add("  Stalls        ");
    if (screen.server.cpu_known) {
        out_screen.add("host took %lldms", static_cast<long long>(screen.server.host_took_ms));
    } else {
        out_screen.add("host unknown");
    }

    if (screen.server.disk_known) {
        out_screen.add(", disk wait %lldms or more\n\r", static_cast<long long>(screen.server.disk_wait_ms));
    } else {
        out_screen.add(", disk unknown\n\r");
    }
}

// Appends words after a line that is column wide so far, going on below at indent where one would
// pass the screen's edge. Returns how wide the last line is then.
std::size_t add_wrapped(TextBuffer& out_screen, const char* words, std::size_t column, std::size_t indent)
{
    while (*words != '\0') {
        const std::size_t length = std::strcspn(words, " ");
        if (column > indent && column + 1 + length > SCREEN_WIDTH) {
            out_screen.add("\n\r%*s", static_cast<int>(indent), "");
            column = indent;
        } else if (column > indent) {
            out_screen.add(" ");
            ++column;
        }

        out_screen.add("%.*s", static_cast<int>(length), words);
        column += length;
        words += length;
        words += std::strspn(words, " ");
    }

    return column;
}

// Appends when the longest pulse was and what it spent its time on.
void add_worst_pulse(TextBuffer& out_screen, std::time_t when, const PerfPulseReport* worst)
{
    constexpr std::size_t LABEL_WIDTH = 16;
    char date[SHORT_TEXT_SIZE];
    format_time(date, when, "%b %d %H:%M");
    char cause[CAUSE_TEXT_SIZE] = "";
    char log_writes[SHORT_TEXT_SIZE] = "";
    if (worst != nullptr) {
        TextBuffer cause_line(cause, sizeof(cause));
        add_slowest_steps(cause_line, *worst, 1, "");
        // Without it, a zone or command that only waited for the log would seem slow itself.
        if (is_shown(worst->sample.log_us)) {
            const long long log_ms = whole_ms(worst->sample.log_us);
            std::snprintf(log_writes, sizeof(log_writes), "log writes %lldms", log_ms);
        }
    }

    out_screen.add("  Worst pulse   %s", date);
    if (cause[0] != '\0') {
        out_screen.add(",");
    }

    const std::size_t date_length = std::strlen(date);
    const std::size_t column = add_wrapped(out_screen, cause, LABEL_WIDTH + date_length + 1, LABEL_WIDTH);
    const std::size_t log_writes_length = std::strlen(log_writes);
    if (log_writes_length > 0) {
        // Kept whole, on a line of its own when it does not fit on this one.
        if (column + 2 + log_writes_length > SCREEN_WIDTH) {
            out_screen.add(",\n\r%*s%s", static_cast<int>(LABEL_WIDTH), "", log_writes);
        } else {
            out_screen.add(", %s", log_writes);
        }
    }

    out_screen.add("\n\r");
}

// Appends how the pulses since boot went, without the steps.
void add_boot_pulses(TextBuffer& out_screen, const PerfWindow& window, const PerfPulseReport* worst)
{
    char first[SHORT_TEXT_SIZE];
    char second[SHORT_TEXT_SIZE];
    if (window.pulses() == 0) {
        out_screen.add("  Pulses        none timed yet\n\r");
    } else {
        char third[SHORT_TEXT_SIZE];
        const bool has_average = window.averaged() > 0;
        const std::int64_t average_us = window.average_us();
        const std::int64_t p99_us = window.percentile_99_us();
        const std::int64_t worst_us = window.worst_us();
        format_known_duration(first, has_average, average_us);
        format_duration(second, p99_us, Rounding::UP);
        format_duration(third, worst_us, Rounding::UP);
        out_screen.add("  Pulses        %s average, %s for 99%% of pulses, %s worst\n\r", first, second, third);

        const std::time_t worst_when = window.worst_when();
        add_worst_pulse(out_screen, worst_when, worst);

        const unsigned slow_count = static_cast<unsigned>(window.slow());
        const long long slow_ms = whole_ms(PERF_SLOW_US);
        const unsigned behind_count = static_cast<unsigned>(window.behind());
        const long long behind_ms = whole_ms(PERF_BEHIND_US);
        out_screen.add("  Slow pulses   %u took %lldms or more, %u took over %lldms\n\r",
            slow_count, slow_ms, behind_count, behind_ms);
    }

    if (window.late() > 0) {
        const unsigned late_count = static_cast<unsigned>(window.late());
        const std::int64_t late_worst_us = window.late_worst_us();
        format_duration(first, late_worst_us, Rounding::UP);
        out_screen.add("  Late wake-ups %u, worst %s\n\r", late_count, first);
    } else {
        out_screen.add("  Late wake-ups 0\n\r");
    }

    if (window.hangs() > 0) {
        const std::int64_t longest_hang_us = window.longest_hang_us();
        const std::time_t longest_hang_when = window.longest_hang_when();
        const unsigned hang_count = static_cast<unsigned>(window.hangs());
        const long long hang_seconds = whole_ms(PERF_HANG_US) / 1000;
        format_duration(first, longest_hang_us);
        format_time(second, longest_hang_when, "%b %d %H:%M");
        out_screen.add("  Hangs         %u took %lld seconds or more, longest %s at %s\n\r",
            hang_count, hang_seconds, first, second);
    } else {
        out_screen.add("  Hangs         0\n\r");
    }
}

// Appends the steps that took 1 ms or more since boot, the worst first, and the names of the rest.
void add_boot_steps(TextBuffer& out_screen, const PerfWindow& window)
{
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
            out_screen.add("\n\r  Step         Average     Worst  What it does\n\r"
                           "  ---------------------------------------------------------------------------\n\r");
            any_row = true;
        }

        char average_text[SHORT_TEXT_SIZE];
        char worst_text[SHORT_TEXT_SIZE];
        // A step that only ran in slow pulses has no average.
        const bool has_average = window.step_runs(step) > 0;
        const std::int64_t step_average_us = window.step_average_us(step);
        format_known_duration(average_text, has_average, step_average_us);
        format_duration(worst_text, worst[slot]);
        out_screen.add("  %-12s %7s %9s  %s\n\r", STEP_NAMES[slot], average_text, worst_text, STEP_WORK[slot]);
    }

    const char* const label = "  Under 1ms: ";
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
            out_screen.add("\n\r%s%s", label, STEP_NAMES[slot]);
            column = label_length + length;
        } else if (column + 2 + length + 1 > SCREEN_WIDTH) {
            out_screen.add(",\n\r%*s%s", static_cast<int>(label_length), "", STEP_NAMES[slot]);
            column = label_length + length;
        } else {
            out_screen.add(", %s", STEP_NAMES[slot]);
            column += 2 + length;
        }
    }

    if (column > 0) {
        out_screen.add("\n\r");
    }
}

// Cuts text up at its tabs and line end, and points out_fields at the parts. Returns how many.
int split_fields(std::array<const char*, MOST_COLUMNS>& out_fields, char* text)
{
    text[std::strcspn(text, "\r\n")] = '\0';
    int count = 0;
    while (count < MOST_COLUMNS) {
        out_fields[static_cast<std::size_t>(count)] = text;
        ++count;
        char* const tab = std::strchr(text, '\t');
        if (tab == nullptr) {
            break;
        }

        *tab = '\0';
        text = tab + 1;
    }

    return count;
}

// One row of a history file, read by its columns' names. Borrows both texts, which it cuts up.
class HistoryRow {
public:
    // Matches row's fields with the column names in header, as far as both go.
    HistoryRow(char* header, char* row)
    {
        const int name_count = split_fields(names, header);
        const int value_count = split_fields(values, row);
        count = std::min(name_count, value_count);
    }

    // Returns the number in the column called name, or std::nullopt when there is none or it is
    // not to be believed.
    std::optional<double> read(const char* name) const
    {
        for (std::size_t column = 0; column < static_cast<std::size_t>(count); ++column) {
            if (std::strcmp(names[column], name) != 0) {
                continue;
            }

            char* end = nullptr;
            const double value = std::strtod(values[column], &end);
            const bool is_number = end != values[column] && *end == '\0';
            // Written so that "nan" fails it.
            const bool is_believed = value >= 0 && value <= MOST_BELIEVED;
            if (!is_number || !is_believed) {
                return std::nullopt;
            }

            return value;
        }

        return std::nullopt;
    }

    // Adds an average, which counts weight times, and a worst to a day's figure.
    void add_to(PerfDayFigure& out_figure, const char* average_name, const char* worst_name,
        double weight) const
    {
        const std::optional<double> average = read(average_name);
        if (weight > 0 && average.has_value()) {
            out_figure.known = true;
            out_figure.sum += *average * weight;
            out_figure.weight += weight;
        }

        add_worst_to(out_figure, worst_name);
    }

    // Adds a worst alone to a day's figure.
    void add_worst_to(PerfDayFigure& out_figure, const char* worst_name) const
    {
        const std::optional<double> worst = read(worst_name);
        if (worst.has_value()) {
            out_figure.known = true;
            out_figure.worst = std::max(out_figure.worst, *worst);
        }
    }

    // Adds a total, and the longest of what it counts if worst_name is not null, to a day's figure.
    // The figure is known only by its total.
    void add_total_to(PerfDayFigure& out_figure, const char* total_name, const char* worst_name = nullptr) const
    {
        if (worst_name != nullptr) {
            const std::optional<double> worst = read(worst_name);
            out_figure.worst = std::max(out_figure.worst, worst.value_or(0.0));
        }

        const std::optional<double> total = read(total_name);
        if (total.has_value()) {
            out_figure.known = true;
            out_figure.sum += *total;
        }
    }

private:
    // Column names, borrowed from the header.
    std::array<const char*, MOST_COLUMNS> names { };
    // The row's fields, borrowed from the row.
    std::array<const char*, MOST_COLUMNS> values { };
    // Number of columns that have both a name and a field.
    int count = 0;
};

// How a day's figure is written.
enum class DayFormat {
    COUNT,
    WORST,
    PERCENT,
    MEGABYTES,
    MILLISECONDS,
    TOTAL,
    SECONDS
};

// One line of the perf days screen.
struct DayLine {
    // Label the line starts with.
    const char* label;
    // Figure of each day that the line shows.
    PerfDayFigure PerfDay::* figure;
    // How that figure is written.
    DayFormat format;
};

// Writes milliseconds without a unit: a tenth below 10, whole above.
void format_ms(char (&out_text)[SHORT_TEXT_SIZE], double duration_ms)
{
    int decimals = 0;
    if (duration_ms < 9.95) {
        decimals = 1;
    }

    std::snprintf(out_text, sizeof(out_text), "%.*f", decimals, duration_ms);
}

// Writes a figure that is a total, with the longest of what it counts when there is one.
void format_day_total(char (&out_text)[SHORT_TEXT_SIZE], const PerfDayFigure& figure)
{
    // From here on, milliseconds would take a fifth digit.
    constexpr double SHOW_SECONDS_FROM_MS = 9999.5;
    if (figure.sum <= 0 || figure.worst <= 0) {
        std::snprintf(out_text, sizeof(out_text), "%.0f", figure.sum);
    } else if (figure.worst < SHOW_SECONDS_FROM_MS) {
        std::snprintf(out_text, sizeof(out_text), "%.0f, worst %.0fms", figure.sum, figure.worst);
    } else {
        std::snprintf(out_text, sizeof(out_text), "%.0f, worst %.0fs", figure.sum, figure.worst / 1000);
    }
}

// Writes a figure as its average and worst, with the unit after them. The average is "-" when it
// is unknown.
void format_day_average(char (&out_text)[SHORT_TEXT_SIZE], const PerfDayFigure& figure, DayFormat format)
{
    char average[SHORT_TEXT_SIZE] = "-";
    char worst[SHORT_TEXT_SIZE];
    const bool has_average = figure.weight > 0;
    double mean = 0.0;
    if (has_average) {
        mean = figure.sum / figure.weight;
    }

    const char* unit = "";
    if (format == DayFormat::MILLISECONDS) {
        unit = "ms";
        format_ms(worst, figure.worst);
        if (has_average) {
            format_ms(average, mean);
        }
    } else if (format == DayFormat::PERCENT) {
        unit = "%";
        std::snprintf(worst, sizeof(worst), "%.0f", figure.worst);
        if (has_average) {
            const int decimals = percent_decimals(mean);
            std::snprintf(average, sizeof(average), "%.*f%%", decimals, mean);
        }
    } else {
        double scale = 1.0;
        if (format == DayFormat::MEGABYTES) {
            unit = " MB";
            scale = KB_PER_MB;
        }

        std::snprintf(worst, sizeof(worst), "%.0f", figure.worst / scale);
        if (has_average) {
            std::snprintf(average, sizeof(average), "%.0f", mean / scale);
        }
    }

    std::snprintf(out_text, sizeof(out_text), "%.10s / %.10s%s", average, worst, unit);
}

// Writes a day's figure in the given format, or "-" when it is unknown.
void format_day_figure(char (&out_text)[SHORT_TEXT_SIZE], const PerfDayFigure& figure, DayFormat format)
{
    if (!figure.known) {
        std::snprintf(out_text, sizeof(out_text), "-");
        return;
    }

    if (format == DayFormat::TOTAL) {
        format_day_total(out_text, figure);
    } else if (format == DayFormat::WORST) {
        char longest[SHORT_TEXT_SIZE];
        format_ms(longest, figure.worst);
        std::snprintf(out_text, sizeof(out_text), "worst %.10sms", longest);
    } else if (format == DayFormat::SECONDS) {
        std::snprintf(out_text, sizeof(out_text), "%.1fs", figure.sum / 1000);
    } else {
        format_day_average(out_text, figure, format);
    }
}

// Appends one line of the perf days screen, without spaces at its end.
void add_day_line(TextBuffer& out_screen, const char* label, const char (&cells)[PERF_DAYS][SHORT_TEXT_SIZE])
{
    int last_day = PERF_DAYS - 1;
    while (last_day > 0 && cells[last_day][0] == '\0') {
        --last_day;
    }

    out_screen.add("  %-13s ", label);
    for (int day_index = 0; day_index < last_day; ++day_index) {
        out_screen.add("%-18s", cells[day_index]);
    }

    out_screen.add("%s\n\r", cells[last_day]);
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

bool perf_hang_line(char* out_buffer, std::size_t size, const PerfPulseReport& report)
{
    TextBuffer line(out_buffer, size);
    const long long total_ms = whole_ms(report.sample.total_us);
    line.add("PERF: game was stuck for %lldms, then carried on", total_ms);
    add_pulse_details(line, report);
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

bool perf_slow_line(char* out_buffer, std::size_t size, const PerfPulseReport& report)
{
    TextBuffer line(out_buffer, size);
    const long long total_ms = whole_ms(report.sample.total_us);
    line.add("PERF: slow pulse %lldms", total_ms);
    add_pulse_details(line, report);
    if (report.skipped > 0) {
        line.add("; %u more slow pulses not logged", static_cast<unsigned>(report.skipped));
    }

    return line.whole();
}

bool perf_late_line(char* out_buffer, std::size_t size, std::int64_t late_us, const PerfServerUse& server,
    int playing, std::uint32_t skipped)
{
    TextBuffer line(out_buffer, size);
    const long long late_ms = whole_ms(late_us);
    line.add("PERF: woke %lldms late", late_ms);
    add_server(line, server);
    line.add("; %d playing", playing);
    if (skipped > 0) {
        line.add("; %u more late wake-ups not logged", static_cast<unsigned>(skipped));
    }

    return line.whole();
}

bool perf_own_line(char* out_buffer, std::size_t size, std::int64_t took_us, const PerfServerUse& server,
    int playing)
{
    TextBuffer line(out_buffer, size);
    const long long took_ms = whole_ms(took_us);
    line.add("PERF: writing the timer's own line took %lldms", took_ms);
    add_server(line, server);
    line.add("; %d playing", playing);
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

    line.add("\tserver_cpu_avg\tserver_cpu_worst\tgame_cpu_avg\tgame_cpu_worst\thost_took_ms"
             "\tdisk_wait_least_ms\tlog_write_ms\tlog_write_worst_ms\tlate\tlate_worst_ms\tslow_total_ms");
    for (const char* name : STEP_NAMES) {
        line.add("\t%s_runs", name);
    }

    line.add("\tcommit\n");
    return line.whole();
}

bool perf_history_row(char* out_buffer, std::size_t size, std::time_t when, const char* build,
    const char* commit, const PerfWindow& window, const PerfHour& hour)
{
    char time_text[SHORT_TEXT_SIZE];
    format_time(time_text, when, "%Y-%m-%d %H:%M");

    const char* const build_text = known_text(build);
    const bool has_pulses = window.pulses() > 0;
    const bool has_average = window.averaged() > 0;
    const unsigned pulses = static_cast<unsigned>(window.pulses());
    const std::int64_t average_us = window.average_us();
    const std::int64_t p99_us = window.percentile_99_us();
    const std::int64_t worst_us = window.worst_us();
    const unsigned slow_count = static_cast<unsigned>(window.slow());
    const unsigned behind_count = static_cast<unsigned>(window.behind());
    const unsigned hang_count = static_cast<unsigned>(window.hangs());
    const std::int64_t longest_hang_us = window.longest_hang_us();
    const double longest_hang_ms = to_ms(longest_hang_us);

    TextBuffer line(out_buffer, size);
    line.add("%s\t%s\t%d\t%.1f\t%d", time_text, build_text, hour.minutes, hour.players.average,
        hour.players.most);
    line.add("\t%u", pulses);
    add_ms_column(line, has_average, average_us);
    add_ms_column(line, has_pulses, p99_us);
    add_ms_column(line, has_pulses, worst_us);
    line.add("\t%u\t%u\t%u\t%.3f\t%ld", slow_count, behind_count, hang_count, longest_hang_ms, hour.memory_kb);
    const PerfNetwork& network = hour.network;
    if (network.available) {
        line.add("\t%d\t%d\t%u", network.typical_ms, network.worst_ms,
            static_cast<unsigned>(network.resent));
    } else {
        line.add("\t-\t-\t-");
    }

    for (int step_index = 0; step_index < PERF_STEP_COUNT; ++step_index) {
        const PerfStep step = static_cast<PerfStep>(step_index);
        const bool has_step_average = window.step_runs(step) > 0;
        const std::int64_t step_average_us = window.step_average_us(step);
        add_ms_column(line, has_step_average, step_average_us);
        const std::int64_t step_worst_us = window.step_worst_us(step);
        const double step_worst_ms = to_ms(step_worst_us);
        line.add("\t%.3f", step_worst_ms);
    }

    add_percent_columns(line, hour.server_cpu);
    add_percent_columns(line, hour.game_cpu);
    add_known_column(line, hour.host_known, hour.host_took_ms);
    add_known_column(line, hour.disk_known, hour.disk_wait_ms);

    const double log_ms = to_ms(hour.log_us);
    const double log_worst_ms = to_ms(hour.log_worst_us);
    const unsigned late_count = static_cast<unsigned>(window.late());
    const std::int64_t late_worst_us = window.late_worst_us();
    const double late_worst_ms = to_ms(late_worst_us);
    const std::int64_t slow_total_us = window.slow_total_us();
    const double slow_total_ms = to_ms(slow_total_us);
    line.add("\t%.3f\t%.3f\t%u\t%.3f\t%.3f", log_ms, log_worst_ms, late_count, late_worst_ms, slow_total_ms);
    for (int step_index = 0; step_index < PERF_STEP_COUNT; ++step_index) {
        const unsigned runs = static_cast<unsigned>(window.step_runs(static_cast<PerfStep>(step_index)));
        line.add("\t%u", runs);
    }

    const char* const commit_text = known_text(commit);
    line.add("\t%s\n", commit_text);
    return line.whole();
}

bool perf_screen(char* out_buffer, std::size_t size, const PerfScreen& screen)
{
    TextBuffer text(out_buffer, size);
    text.add("SERVER PERFORMANCE\n\r\n\r");
    add_now(text, screen);
    add_last_minute(text, screen);

    char since[SHORT_TEXT_SIZE];
    format_time(since, screen.since, "%a %b %d %H:%M");
    const char* const build_text = known_text(screen.build);
    text.add("\n\rThis boot: since %s\n\r  Build         %s", since, build_text);
    if (screen.commit != nullptr) {
        text.add(" (%s)", screen.commit);
    }

    text.add("\n\r");
    if (screen.boot != nullptr) {
        add_boot_pulses(text, *screen.boot, screen.worst);
        add_boot_steps(text, *screen.boot);
    }

    return text.whole();
}

void perf_add_row_to_day(PerfDay& out_day, char* header, char* row)
{
    if (header == nullptr || row == nullptr) {
        return;
    }

    const HistoryRow values(header, row);
    const double pulses = values.read("pulses").value_or(0.0);
    const double slow = values.read("slow").value_or(0.0);

    // An hour counts by how much of it was timed. Averages of pulses leave the slow ones out.
    values.add_to(out_day.players, "players_avg", "players_most", pulses);
    values.add_to(out_day.server_cpu, "server_cpu_avg", "server_cpu_worst", pulses);
    values.add_to(out_day.game_cpu, "game_cpu_avg", "game_cpu_worst", pulses);
    values.add_to(out_day.memory_kb, "memory_kb", "memory_kb", pulses);
    values.add_to(out_day.network, "net_typical_ms", "net_worst_ms", pulses);
    values.add_to(out_day.pulses, "avg_ms", "worst_ms", pulses - slow);
    values.add_worst_to(out_day.log_writes, "log_write_worst_ms");
    for (std::size_t step_index = 0; step_index < static_cast<std::size_t>(PERF_STEP_COUNT); ++step_index) {
        char average_name[SHORT_TEXT_SIZE];
        char worst_name[SHORT_TEXT_SIZE];
        char runs_name[SHORT_TEXT_SIZE];
        std::snprintf(average_name, sizeof(average_name), "%s_avg_ms", STEP_NAMES[step_index]);
        std::snprintf(worst_name, sizeof(worst_name), "%s_worst_ms", STEP_NAMES[step_index]);
        std::snprintf(runs_name, sizeof(runs_name), "%s_runs", STEP_NAMES[step_index]);
        const double runs = values.read(runs_name).value_or(0.0);
        values.add_to(out_day.steps[step_index], average_name, worst_name, runs);
    }

    values.add_total_to(out_day.slow, "slow");
    values.add_total_to(out_day.late, "late", "late_worst_ms");
    values.add_total_to(out_day.hangs, "hangs", "longest_hang_ms");
    values.add_total_to(out_day.host_took, "host_took_ms");
    values.add_total_to(out_day.disk_wait, "disk_wait_least_ms");
}

bool perf_days_screen(char* out_buffer, std::size_t size, const std::array<PerfDay, PERF_DAYS>& days)
{
    TextBuffer screen(out_buffer, size);
    // Text of each day on the line being written.
    char cells[PERF_DAYS][SHORT_TEXT_SIZE];
    screen.add("LAST %d DAYS                (average / worst)\n\r\n\r", PERF_DAYS);
    for (int day_index = 0; day_index < PERF_DAYS - 1; ++day_index) {
        format_time(cells[day_index], days[static_cast<std::size_t>(day_index)].when, "%a %b %d");
    }

    std::snprintf(cells[PERF_DAYS - 1], sizeof(cells[0]), "Today so far");
    add_day_line(screen, "", cells);

    constexpr DayLine LINES[] = {
        { "Players", &PerfDay::players, DayFormat::COUNT },
        { "Server CPU", &PerfDay::server_cpu, DayFormat::PERCENT },
        { "Game CPU", &PerfDay::game_cpu, DayFormat::PERCENT },
        { "Game memory", &PerfDay::memory_kb, DayFormat::MEGABYTES },
        { "Network", &PerfDay::network, DayFormat::MILLISECONDS },
        { "Pulses", &PerfDay::pulses, DayFormat::MILLISECONDS },
        { "Log writes", &PerfDay::log_writes, DayFormat::WORST },
        { "Slow pulses", &PerfDay::slow, DayFormat::TOTAL },
        { "Late wake-ups", &PerfDay::late, DayFormat::TOTAL },
        { "Hangs", &PerfDay::hangs, DayFormat::TOTAL },
        { "Host took", &PerfDay::host_took, DayFormat::SECONDS },
        { "Disk wait", &PerfDay::disk_wait, DayFormat::SECONDS },
    };
    for (const DayLine& line : LINES) {
        for (int day_index = 0; day_index < PERF_DAYS; ++day_index) {
            const PerfDay& day = days[static_cast<std::size_t>(day_index)];
            format_day_figure(cells[day_index], day.*line.figure, line.format);
        }

        add_day_line(screen, line.label, cells);
    }

    const double slow_ms = to_ms(PERF_SLOW_US);
    bool any_step = false;
    for (std::size_t step_index = 0; step_index < static_cast<std::size_t>(PERF_STEP_COUNT); ++step_index) {
        bool was_slow = false;
        for (int day_index = 0; day_index < PERF_DAYS; ++day_index) {
            const PerfDayFigure& step = days[static_cast<std::size_t>(day_index)].steps[step_index];
            cells[day_index][0] = '\0';
            if (step.worst >= slow_ms) {
                was_slow = true;
                format_day_figure(cells[day_index], step, DayFormat::MILLISECONDS);
            }
        }

        if (!was_slow) {
            continue;
        }

        if (!any_step) {
            screen.add("\n\r  Slow steps\n\r");
            any_step = true;
        }

        add_day_line(screen, STEP_NAMES[step_index], cells);
    }

    return screen.whole();
}

} // namespace rots::pulse_timing
