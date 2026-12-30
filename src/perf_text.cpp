/* perf_text.cpp */

#include "perf_text.h"

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {
constexpr int64_t US_PER_MS = 1000;
// Below this, times on the screen show a tenth of a millisecond.
constexpr int64_t SHOW_TENTHS_BELOW_US = 10 * US_PER_MS;
// Room for one time or date.
constexpr size_t SHORT_TEXT_SIZE = 32;
// Room for what a pulse's slowest step ran.
constexpr size_t CAUSE_TEXT_SIZE = 256;
// The slow line names at most this many steps.
constexpr int SLOW_STEPS_SHOWN = 2;
constexpr int SECONDS_PER_DAY = 24 * 60 * 60;
// The last second of the year 9999, after which a year has more than four digits.
constexpr int64_t LAST_TIME_SHOWN = 253402300799;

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
constexpr int64_t QUIET_STEP_US = 1000;
// The most columns read from a history file, and the largest number believed: a damaged file must
// not give a line too long for the screen.
constexpr int MOST_COLUMNS = 128;
constexpr double MOST_BELIEVED = 1e9;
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

    void add(const char* format, ...) __attribute__((format(printf, 2, 3)))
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
        unsigned int left = number < 0 ? 0u - static_cast<unsigned int>(number) : number;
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
// True when a run took long enough to show.
bool is_shown(int64_t took_us)
{
    return took_us >= US_PER_MS;
}

// Adds a script or program with its own time after separator, unless it was quick. A program is
// shown with its mob unless that is mob, already named.
void add_script(TextBuffer& line, const PerfScriptRun& script, int mob, const char* separator)
{
    if (script.kind == PerfScriptKind::None || !is_shown(script.took_us)) {
        return;
    }
    if (script.kind == PerfScriptKind::Script) {
        line.add("%sscript #%d", separator, script.number);
    } else if (script.number == mob) {
        line.add("%sprogram #%d", separator, script.program);
    } else {
        line.add("%sprogram #%d of mob #%d", separator, script.program, script.number);
    }
    line.add(" took %lldms", whole_ms(script.took_us));
}

// Adds what the action was and what it ran, each with its own time, such as
// " (mob #1234 took 306ms, script #567 took 300ms)". Adds nothing for an action that was not
// timed, was quick, or has nothing to name it by.
void add_action(TextBuffer& line, const PerfAction& action)
{
    const bool has_owner = action.zone >= 0 || action.mob >= 0;
    const bool script_shown = action.script.kind != PerfScriptKind::None && is_shown(action.script.took_us);
    const bool command_shown = action.command != nullptr && is_shown(action.command_us);
    if (!is_shown(action.took_us) || !(has_owner || script_shown || command_shown)) {
        return;
    }

    line.add(" (");
    const char* separator = "";
    if (has_owner) {
        if (action.zone >= 0) {
            line.add("zone #%d", action.zone);
        } else {
            line.add("mob #%d", action.mob);
        }
        if (action.program >= 0) {
            line.add(", program #%d", action.program);
        }
        line.add(" took %lldms", whole_ms(action.took_us));
        separator = ", ";
    }
    add_script(line, action.script, action.mob, separator);
    if (script_shown) {
        separator = ", ";
    }
    if (command_shown) {
        line.add("%scommand %s took %lldms", separator, action.command, whole_ms(action.command_us));
    }
    line.add(")");
}

// Adds what the slowest typed line was and the script it ran.
void add_typed_line(TextBuffer& line, const PerfPulseReport& report)
{
    line.add(" (%s", report.command == nullptr ? "shaping, text or menu" : report.command);
    if (is_shown(report.command_us)) {
        line.add(" took %lldms", whole_ms(report.command_us));
    }
    add_script(line, report.command_script, -1, ", ");
    line.add(")");
}

// Adds what the server was doing around a slow pulse.
void add_server(TextBuffer& line, const PerfServerUse& server)
{
    if (!server.cpu_known && !server.disk_known) {
        line.add("; server unknown");
        return;
    }
    line.add("; server: ");
    if (server.cpu_known) {
        line.add("host took %lldms", static_cast<long long>(server.host_took_ms));
    } else {
        line.add("host unknown");
    }
    if (server.disk_known) {
        line.add(", disk wait %lldms or more", static_cast<long long>(server.disk_wait_ms));
    } else {
        line.add(", disk unknown");
    }
    line.add(" in %llds", static_cast<long long>(server.elapsed_us / (1000 * US_PER_MS)));
}

// Adds the slowest steps, at most this many, with what ran in them. separator goes before the first.
void add_slowest_steps(TextBuffer& line, const PerfPulseReport& report, int most, const char* separator)
{
    const PulseSample& sample = report.sample;
    int order[PERF_STEP_COUNT];
    order_steps(order, sample.step_us);
    for (int i = 0; i < most; ++i) {
        const int step = order[i];
        if (sample.step_us[step] < US_PER_MS) {
            break;
        }
        line.add("%s%s %lldms", separator, STEP_NAMES[step], whole_ms(sample.step_us[step]));
        if (step == static_cast<int>(PerfStep::Commands)) {
            if (i == 0 || is_shown(report.command_us)) {
                add_typed_line(line, report);
            }
        } else {
            add_action(line, report.actions[step]);
        }
        separator = ", ";
    }
}

// Adds what a slow or hung pulse spent its time on: processor time, the slowest steps with what
// ran in them, log writes, what the server was doing, and how many were playing.
void add_pulse_details(TextBuffer& line, const PerfPulseReport& report)
{
    const PulseSample& sample = report.sample;
    if (sample.cpu_us < 0) {
        line.add(" (cpu unknown)");
    } else {
        line.add(" (cpu %lldms)", whole_ms(sample.cpu_us));
    }

    add_slowest_steps(line, report, SLOW_STEPS_SHOWN, ": ");
    line.add("; log writes %lldms", whole_ms(sample.log_us));
    add_server(line, report.server);
    line.add("; %d playing", report.playing);
}

// Adds an average and a worst percentage as two columns.
void add_percent_columns(TextBuffer& line, const PerfPercent& percent)
{
    if (percent.count == 0) {
        line.add("\t-\t-");
        return;
    }
    line.add("\t%.1f\t%.1f", percent.sum / percent.count, percent.worst);
}

// Adds a whole number as a column, or "-" when it is not known.
void add_known_column(TextBuffer& line, bool known, int64_t value)
{
    if (known) {
        line.add("\t%lld", static_cast<long long>(value));
    } else {
        line.add("\t-");
    }
}

// Adds a time as a column of milliseconds, or "-" when there was nothing to measure. A 0 would pass
// for the best result there is.
void add_ms_column(TextBuffer& line, bool known, int64_t duration_us)
{
    if (known) {
        line.add("\t%.3f", to_ms(duration_us));
    } else {
        line.add("\t-");
    }
}

// Formats a time as format_duration does, or "-" when there was nothing to measure.
void format_known_duration(char (&out_text)[SHORT_TEXT_SIZE], bool known, int64_t duration_us,
    Rounding rounding = Rounding::Down)
{
    if (known) {
        format_duration(out_text, duration_us, rounding);
    } else {
        snprintf(out_text, sizeof(out_text), "-");
    }
}

constexpr long KB_PER_MB = 1024;
constexpr double KB_PER_GB = 1024.0 * 1024.0;

// Adds the players playing now and their connections.
void add_now(TextBuffer& out, const PerfScreen& screen)
{
    out.add("Right now\n\r  Players       %d playing\n\r  Network       ", screen.playing);
    if (!screen.network.available) {
        out.add("not available\n\r");
    } else if (screen.network.playing == 0) {
        out.add("nobody to read\n\r");
    } else {
        out.add("%dms typical, %dms worst\n\r", screen.network.typical_ms, screen.network.worst_ms);
    }
}

// Adds a percentage: whole, or with a decimal below 1 so that a small one does not read as none.
void add_percent(TextBuffer& out, bool known, double percent)
{
    if (!known) {
        out.add("unknown");
    } else {
        out.add("%.*f%%", percent > 0 && percent < 1 ? 1 : 0, percent);
    }
}

// Adds the hangs and late wake-ups of a minute, which its pulse times leave out. Adds nothing
// without any.
void add_freezes(TextBuffer& out, const PerfWindow& window)
{
    if (window.hangs() == 0 && window.late() == 0) {
        return;
    }
    char longest[SHORT_TEXT_SIZE];
    out.add("  Freezes       ");
    if (window.hangs() > 0) {
        format_duration(longest, window.longest_hang_us());
        out.add("%u hang%s, longest %s%s", static_cast<unsigned>(window.hangs()), window.hangs() == 1 ? "" : "s",
            longest, window.late() > 0 ? "; " : "");
    }
    if (window.late() > 0) {
        format_duration(longest, window.late_worst_us(), Rounding::Up);
        out.add("%u late wake-up%s, worst %s", static_cast<unsigned>(window.late()), window.late() == 1 ? "" : "s",
            longest);
    }
    out.add("\n\r");
}

// Adds the last whole minute of the server and the game.
void add_last_minute(TextBuffer& out, const PerfScreen& screen)
{
    out.add("\n\rLast minute\n\r");
    if (screen.minute == nullptr) {
        out.add("  The first minute is not over yet.\n\r");
        return;
    }

    out.add("  Whole server  CPU ");
    add_percent(out, screen.server.cpu_known, screen.server.cpu_percent);
    if (screen.server_memory_total_kb > 0) {
        out.add(", memory %.1f of %.1f GB", screen.server_memory_used_kb / KB_PER_GB,
            screen.server_memory_total_kb / KB_PER_GB);
    }
    if (screen.server_load >= 0) {
        out.add(", load %.2f", screen.server_load);
    }
    out.add("\n\r  Game          CPU ");
    add_percent(out, screen.game_cpu_percent >= 0, screen.game_cpu_percent);
    if (screen.game_memory_kb > 0) {
        out.add(", memory %ld MB", screen.game_memory_kb / KB_PER_MB);
    }

    char average[SHORT_TEXT_SIZE];
    char worst[SHORT_TEXT_SIZE];
    format_known_duration(average, screen.minute->averaged() > 0, screen.minute->average_us());
    format_known_duration(worst, screen.minute->pulses() > 0, screen.minute->worst_us(), Rounding::Up);
    out.add("\n\r  Pulses        %s average, %s worst\n\r", average, worst);
    add_freezes(out, *screen.minute);
    format_duration(average, screen.log_us);
    format_duration(worst, screen.log_worst_us); // Rounded as the total is, so never above it.
    out.add("  Log writes    %s in all, longest %s\n\r", average, worst);
    out.add("  Stalls        ");
    if (screen.server.cpu_known) {
        out.add("host took %lldms", static_cast<long long>(screen.server.host_took_ms));
    } else {
        out.add("host unknown");
    }
    if (screen.server.disk_known) {
        out.add(", disk wait %lldms or more\n\r", static_cast<long long>(screen.server.disk_wait_ms));
    } else {
        out.add(", disk unknown\n\r");
    }
}

// Adds words after a line that is column wide so far, going on below at indent where one would pass
// the screen's edge. Returns how wide the last line is then.
size_t add_wrapped(TextBuffer& out, const char* words, size_t column, size_t indent)
{
    while (*words != '\0') {
        const size_t length = strcspn(words, " ");
        if (column > indent && column + 1 + length > SCREEN_WIDTH) {
            out.add("\n\r%*s", static_cast<int>(indent), "");
            column = indent;
        } else if (column > indent) {
            out.add(" ");
            ++column;
        }
        out.add("%.*s", static_cast<int>(length), words);
        column += length;
        words += length;
        words += strspn(words, " ");
    }
    return column;
}

// Adds when the longest pulse was and what it spent its time on.
void add_worst_pulse(TextBuffer& out, time_t when, const PerfPulseReport* worst)
{
    constexpr size_t LABEL_WIDTH = 16;
    char date[SHORT_TEXT_SIZE];
    format_time(date, when, "%b %d %H:%M");
    char cause[CAUSE_TEXT_SIZE] = "";
    char log_writes[SHORT_TEXT_SIZE] = "";
    if (worst != nullptr) {
        TextBuffer line(cause, sizeof(cause));
        add_slowest_steps(line, *worst, 1, "");
        // Without it, a zone or command that only waited for the log would seem slow itself.
        if (is_shown(worst->sample.log_us)) {
            snprintf(log_writes, sizeof(log_writes), "log writes %lldms", whole_ms(worst->sample.log_us));
        }
    }
    out.add("  Worst pulse   %s%s", date, cause[0] == '\0' ? "" : ",");
    const size_t column = add_wrapped(out, cause, LABEL_WIDTH + strlen(date) + 1, LABEL_WIDTH);
    if (log_writes[0] != '\0') {
        // Kept whole, on a line of its own when it does not fit on this one.
        if (column + 2 + strlen(log_writes) > SCREEN_WIDTH) {
            out.add(",\n\r%*s%s", static_cast<int>(LABEL_WIDTH), "", log_writes);
        } else {
            out.add(", %s", log_writes);
        }
    }
    out.add("\n\r");
}

// Adds how the pulses since boot went, without the steps.
void add_boot_pulses(TextBuffer& out, const PerfWindow& window, const PerfPulseReport* worst)
{
    char first[SHORT_TEXT_SIZE];
    char second[SHORT_TEXT_SIZE];
    char third[SHORT_TEXT_SIZE];
    if (window.pulses() == 0) {
        out.add("  Pulses        none timed yet\n\r");
    } else {
        format_known_duration(first, window.averaged() > 0, window.average_us());
        format_duration(second, window.percentile_99_us(), Rounding::Up);
        format_duration(third, window.worst_us(), Rounding::Up);
        out.add("  Pulses        %s average, %s for 99%% of pulses, %s worst\n\r", first, second, third);
        add_worst_pulse(out, window.worst_when(), worst);
        out.add("  Slow pulses   %u took %lldms or more, %u took over %lldms\n\r",
            static_cast<unsigned>(window.slow()), whole_ms(PERF_SLOW_US),
            static_cast<unsigned>(window.behind()), whole_ms(PERF_BEHIND_US));
    }
    if (window.late() > 0) {
        format_duration(first, window.late_worst_us(), Rounding::Up);
        out.add("  Late wake-ups %u, worst %s\n\r", static_cast<unsigned>(window.late()), first);
    } else {
        out.add("  Late wake-ups 0\n\r");
    }
    if (window.hangs() > 0) {
        format_duration(first, window.longest_hang_us());
        format_time(second, window.longest_hang_when(), "%b %d %H:%M");
        out.add("  Hangs         %u took %lld seconds or more, longest %s at %s\n\r",
            static_cast<unsigned>(window.hangs()), whole_ms(PERF_HANG_US) / 1000, first, second);
    } else {
        out.add("  Hangs         0\n\r");
    }
}

// Adds the steps that took 1 ms or more since boot, the worst first, and the names of the rest.
void add_boot_steps(TextBuffer& out, const PerfWindow& window)
{
    char first[SHORT_TEXT_SIZE];
    char second[SHORT_TEXT_SIZE];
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
            out.add("\n\r  Step         Average     Worst  What it does\n\r"
                    "  ---------------------------------------------------------------------------\n\r");
            any_row = true;
        }
        // A step that only ran in slow pulses has no average.
        format_known_duration(first, window.step_runs(step) > 0, window.step_average_us(step));
        format_duration(second, window.step_worst_us(step));
        out.add("  %-12s %7s %9s  %s\n\r", STEP_NAMES[index], first, second, STEP_WORK[index]);
    }

    const char* const label = "  Under 1ms: ";
    size_t column = 0;
    for (const int index : order) {
        if (!window.step_ever_ran(static_cast<PerfStep>(index)) || worst[index] >= QUIET_STEP_US) {
            continue;
        }
        const size_t length = strlen(STEP_NAMES[index]);
        if (column == 0) {
            out.add("\n\r%s%s", label, STEP_NAMES[index]);
            column = strlen(label) + length;
        } else if (column + 2 + length + 1 > SCREEN_WIDTH) { // the 1 is a comma that may follow
            out.add(",\n\r%*s%s", static_cast<int>(strlen(label)), "", STEP_NAMES[index]);
            column = strlen(label) + length;
        } else {
            out.add(", %s", STEP_NAMES[index]);
            column += 2 + length;
        }
    }
    if (column > 0) {
        out.add("\n\r");
    }
}

// Cuts text up at its tabs and line end, and points fields at the parts. Returns how many.
int split_fields(char* text, const char* (&fields)[MOST_COLUMNS])
{
    text[strcspn(text, "\r\n")] = '\0';
    int count = 0;
    while (count < MOST_COLUMNS) {
        fields[count] = text;
        ++count;
        char* const tab = strchr(text, '\t');
        if (tab == nullptr) {
            break;
        }
        *tab = '\0';
        text = tab + 1;
    }
    return count;
}

// One row of a history file, read by its columns' names.
class HistoryRow {
public:
    HistoryRow(char* header, char* row)
        : count(std::min(split_fields(header, names), split_fields(row, values)))
    {
    }

    // Reads the number in a column. False when there is none.
    bool read(const char* name, double& out_value) const
    {
        for (int i = 0; i < count; ++i) {
            if (strcmp(names[i], name) != 0) {
                continue;
            }
            char* end = nullptr;
            const double value = strtod(values[i], &end);
            if (end == values[i] || *end != '\0' || !(value >= 0 && value <= MOST_BELIEVED)) {
                return false;
            }
            out_value = value;
            return true;
        }
        return false;
    }

    // Adds an average, which counts weight times, and a worst to a day's figure.
    void add_to(PerfDayFigure& figure, const char* average_name, const char* worst_name, double weight) const
    {
        double value = 0;
        if (weight > 0 && read(average_name, value)) {
            figure.known = true;
            figure.sum += value * weight;
            figure.weight += weight;
        }
        if (read(worst_name, value)) {
            figure.known = true;
            figure.worst = std::max(figure.worst, value);
        }
    }

    // Adds a total, and the longest of what it counts if worst_name is not null, to a day's figure.
    void add_total_to(PerfDayFigure& figure, const char* name, const char* worst_name = nullptr) const
    {
        double value = 0;
        if (worst_name != nullptr && read(worst_name, value)) {
            figure.worst = std::max(figure.worst, value);
        }
        if (read(name, value)) {
            figure.known = true;
            figure.sum += value;
        }
    }

private:
    const char* names[MOST_COLUMNS];
    const char* values[MOST_COLUMNS];
    int count;
};

// How a day's figure is written.
enum class DayFormat { Count,
    Worst,
    Percent,
    Megabytes,
    Milliseconds,
    Total,
    Seconds };

// Writes milliseconds without a unit: a tenth below 10, whole above.
void format_ms(char (&out_text)[SHORT_TEXT_SIZE], double ms)
{
    snprintf(out_text, sizeof(out_text), "%.*f", ms < 9.95 ? 1 : 0, ms);
}

void format_day_figure(char (&out_text)[SHORT_TEXT_SIZE], const PerfDayFigure& figure, DayFormat format)
{
    if (!figure.known) {
        snprintf(out_text, sizeof(out_text), "-");
        return;
    }
    if (format == DayFormat::Total) {
        if (figure.sum <= 0 || figure.worst <= 0) {
            snprintf(out_text, sizeof(out_text), "%.0f", figure.sum);
        } else if (figure.worst < 9999.5) {
            snprintf(out_text, sizeof(out_text), "%.0f, worst %.0fms", figure.sum, figure.worst);
        } else {
            snprintf(out_text, sizeof(out_text), "%.0f, worst %.0fs", figure.sum, figure.worst / 1000);
        }
        return;
    }
    if (format == DayFormat::Worst) {
        char longest[SHORT_TEXT_SIZE];
        format_ms(longest, figure.worst);
        snprintf(out_text, sizeof(out_text), "worst %.10sms", longest);
        return;
    }
    if (format == DayFormat::Seconds) {
        snprintf(out_text, sizeof(out_text), "%.1fs", figure.sum / 1000);
        return;
    }

    char average[SHORT_TEXT_SIZE] = "-";
    char worst[SHORT_TEXT_SIZE];
    const bool has_average = figure.weight > 0;
    const double mean = has_average ? figure.sum / figure.weight : 0;
    const char* unit = "";
    if (format == DayFormat::Milliseconds) {
        unit = "ms";
        format_ms(worst, figure.worst);
        if (has_average) {
            format_ms(average, mean);
        }
    } else {
        double scale = 1;
        if (format == DayFormat::Megabytes) {
            unit = " MB";
            scale = KB_PER_MB;
        } else if (format == DayFormat::Percent) {
            unit = "%";
        }
        snprintf(worst, sizeof(worst), "%.0f", figure.worst / scale);
        if (has_average) {
            const bool small = format == DayFormat::Percent && mean > 0 && mean < 1;
            snprintf(average, sizeof(average), "%.*f%s", small ? 1 : 0, mean / scale,
                format == DayFormat::Percent ? "%" : "");
        }
    }
    snprintf(out_text, sizeof(out_text), "%.10s / %.10s%s", average, worst, unit);
}

// Adds one line of perf days, without spaces at its end.
void add_day_line(TextBuffer& out, const char* label, const char (&cells)[PERF_DAYS][SHORT_TEXT_SIZE])
{
    int last = PERF_DAYS - 1;
    while (last > 0 && cells[last][0] == '\0') {
        --last;
    }
    out.add("  %-13s ", label);
    for (int day = 0; day < last; ++day) {
        out.add("%-18s", cells[day]);
    }
    out.add("%s\n\r", cells[last]);
}
} // namespace

//============================================================================
LogLimiter::LogLimiter(int64_t gap)
    : gap_us(gap)
{
}

//============================================================================
bool LogLimiter::allow(int64_t now_us, uint32_t* skipped_before, int64_t length_us)
{
    const bool much_longer = length_us > 0 && length_us >= 2 * last_length_us;
    if (any_allowed && now_us - last_allowed_us < gap_us && !much_longer) {
        ++skipped;
        return false;
    }

    if (skipped_before != nullptr) {
        *skipped_before = skipped;
    }
    skipped = 0;
    any_allowed = true;
    last_allowed_us = now_us;
    last_length_us = length_us;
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
bool perf_hang_line(char* out, size_t size, const PerfPulseReport& report)
{
    TextBuffer line(out, size);
    line.add("PERF: game was stuck for %lldms, then carried on", whole_ms(report.sample.total_us));
    add_pulse_details(line, report);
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
    if (place.kind == PerfScriptKind::Script) {
        line.add("script #");
        line.add_number(place.number);
        line.add(" line ");
        line.add_number(place.line);
        line.add(", ");
    } else if (place.kind == PerfScriptKind::MobProgram) {
        line.add("mob ");
        line.add_number(place.number);
        line.add(" program ");
        line.add_number(place.line);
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
bool perf_slow_line(char* out, size_t size, const PerfPulseReport& report)
{
    TextBuffer line(out, size);
    line.add("PERF: slow pulse %lldms", whole_ms(report.sample.total_us));
    add_pulse_details(line, report);
    if (report.skipped > 0) {
        line.add("; %u more slow pulses not logged", static_cast<unsigned>(report.skipped));
    }
    return line.whole();
}

//============================================================================
bool perf_late_line(char* out, size_t size, int64_t late_us, const PerfServerUse& server,
    int playing, uint32_t skipped)
{
    TextBuffer line(out, size);
    line.add("PERF: woke %lldms late", whole_ms(late_us));
    add_server(line, server);
    line.add("; %d playing", playing);
    if (skipped > 0) {
        line.add("; %u more late wake-ups not logged", static_cast<unsigned>(skipped));
    }
    return line.whole();
}

//============================================================================
bool perf_own_line(char* out, size_t size, int64_t took_us, const PerfServerUse& server, int playing)
{
    TextBuffer line(out, size);
    line.add("PERF: writing the timer's own line took %lldms", whole_ms(took_us));
    add_server(line, server);
    line.add("; %d playing", playing);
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
    line.add("\tserver_cpu_avg\tserver_cpu_worst\tgame_cpu_avg\tgame_cpu_worst\thost_took_ms"
             "\tdisk_wait_least_ms\tlog_write_ms\tlog_write_worst_ms\tlate\tlate_worst_ms\tslow_total_ms");
    for (const char* name : STEP_NAMES) {
        line.add("\t%s_runs", name);
    }
    line.add("\tcommit");
    line.add("\n");
    return line.whole();
}

//============================================================================
bool perf_history_row(char* out, size_t size, time_t when, const char* build,
    const char* commit, const PerfWindow& window, const PerfHour& hour)
{
    char time_text[SHORT_TEXT_SIZE];
    format_time(time_text, when, "%Y-%m-%d %H:%M");

    TextBuffer line(out, size);
    line.add("%s\t%s\t%d\t%.1f\t%d", time_text, known_text(build), hour.minutes,
        hour.players.average, hour.players.most);
    line.add("\t%u", static_cast<unsigned>(window.pulses()));
    add_ms_column(line, window.averaged() > 0, window.average_us());
    add_ms_column(line, window.pulses() > 0, window.percentile_99_us());
    add_ms_column(line, window.pulses() > 0, window.worst_us());
    line.add("\t%u\t%u\t%u\t%.3f\t%ld",
        static_cast<unsigned>(window.slow()), static_cast<unsigned>(window.behind()),
        static_cast<unsigned>(window.hangs()), to_ms(window.longest_hang_us()), hour.memory_kb);
    const PerfNetwork& network = hour.network;
    if (network.available) {
        line.add("\t%d\t%d\t%u", network.typical_ms, network.worst_ms,
            static_cast<unsigned>(network.resent));
    } else {
        line.add("\t-\t-\t-");
    }
    for (int i = 0; i < PERF_STEP_COUNT; ++i) {
        const PerfStep step = static_cast<PerfStep>(i);
        add_ms_column(line, window.step_runs(step) > 0, window.step_average_us(step));
        line.add("\t%.3f", to_ms(window.step_worst_us(step)));
    }
    add_percent_columns(line, hour.server_cpu);
    add_percent_columns(line, hour.game_cpu);
    add_known_column(line, hour.host_known, hour.host_took_ms);
    add_known_column(line, hour.disk_known, hour.disk_wait_ms);
    line.add("\t%.3f\t%.3f\t%u\t%.3f\t%.3f", to_ms(hour.log_us), to_ms(hour.log_worst_us),
        static_cast<unsigned>(window.late()), to_ms(window.late_worst_us()), to_ms(window.slow_total_us()));
    for (int i = 0; i < PERF_STEP_COUNT; ++i) {
        line.add("\t%u", static_cast<unsigned>(window.step_runs(static_cast<PerfStep>(i))));
    }
    line.add("\t%s", known_text(commit));
    line.add("\n");
    return line.whole();
}

//============================================================================
bool perf_screen(char* out, size_t size, const PerfScreen& screen)
{
    TextBuffer text(out, size);
    text.add("SERVER PERFORMANCE\n\r\n\r");
    add_now(text, screen);
    add_last_minute(text, screen);

    char since[SHORT_TEXT_SIZE];
    format_time(since, screen.since, "%a %b %d %H:%M");
    text.add("\n\rThis boot: since %s\n\r  Build         %s", since, known_text(screen.build));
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

//============================================================================
void perf_add_row_to_day(PerfDay& day, char* header, char* row)
{
    if (header == nullptr || row == nullptr) {
        return;
    }
    const HistoryRow values(header, row);
    double pulses = 0;
    double slow = 0;
    values.read("pulses", pulses);
    values.read("slow", slow);

    // An hour counts by how much of it was timed. Averages of pulses leave the slow ones out.
    values.add_to(day.players, "players_avg", "players_most", pulses);
    values.add_to(day.server_cpu, "server_cpu_avg", "server_cpu_worst", pulses);
    values.add_to(day.game_cpu, "game_cpu_avg", "game_cpu_worst", pulses);
    values.add_to(day.memory_kb, "memory_kb", "memory_kb", pulses);
    values.add_to(day.network, "net_typical_ms", "net_worst_ms", pulses);
    values.add_to(day.pulses, "avg_ms", "worst_ms", pulses - slow);
    double log_worst_ms = 0;
    if (values.read("log_write_worst_ms", log_worst_ms)) {
        day.log_writes.known = true;
        day.log_writes.worst = std::max(day.log_writes.worst, log_worst_ms);
    }
    for (int i = 0; i < PERF_STEP_COUNT; ++i) {
        char average_name[SHORT_TEXT_SIZE];
        char worst_name[SHORT_TEXT_SIZE];
        char runs_name[SHORT_TEXT_SIZE];
        snprintf(average_name, sizeof(average_name), "%s_avg_ms", STEP_NAMES[i]);
        snprintf(worst_name, sizeof(worst_name), "%s_worst_ms", STEP_NAMES[i]);
        snprintf(runs_name, sizeof(runs_name), "%s_runs", STEP_NAMES[i]);
        double runs = 0;
        values.read(runs_name, runs);
        values.add_to(day.steps[i], average_name, worst_name, runs);
    }
    values.add_total_to(day.slow, "slow");
    values.add_total_to(day.late, "late", "late_worst_ms");
    values.add_total_to(day.hangs, "hangs", "longest_hang_ms");
    values.add_total_to(day.host_took, "host_took_ms");
    values.add_total_to(day.disk_wait, "disk_wait_least_ms");
}

//============================================================================
bool perf_days_screen(char* out, size_t size, const PerfDay (&days)[PERF_DAYS])
{
    TextBuffer text(out, size);
    char cells[PERF_DAYS][SHORT_TEXT_SIZE];
    text.add("LAST %d DAYS                (average / worst)\n\r\n\r", PERF_DAYS);
    for (int day = 0; day < PERF_DAYS - 1; ++day) {
        format_time(cells[day], days[day].when, "%a %b %d");
    }
    snprintf(cells[PERF_DAYS - 1], sizeof(cells[0]), "Today so far");
    add_day_line(text, "", cells);

    const struct {
        const char* label;
        PerfDayFigure PerfDay::*figure;
        DayFormat format;
    } lines[] = {
        { "Players", &PerfDay::players, DayFormat::Count },
        { "Server CPU", &PerfDay::server_cpu, DayFormat::Percent },
        { "Game CPU", &PerfDay::game_cpu, DayFormat::Percent },
        { "Game memory", &PerfDay::memory_kb, DayFormat::Megabytes },
        { "Network", &PerfDay::network, DayFormat::Milliseconds },
        { "Pulses", &PerfDay::pulses, DayFormat::Milliseconds },
        { "Log writes", &PerfDay::log_writes, DayFormat::Worst },
        { "Slow pulses", &PerfDay::slow, DayFormat::Total },
        { "Late wake-ups", &PerfDay::late, DayFormat::Total },
        { "Hangs", &PerfDay::hangs, DayFormat::Total },
        { "Host took", &PerfDay::host_took, DayFormat::Seconds },
        { "Disk wait", &PerfDay::disk_wait, DayFormat::Seconds },
    };
    for (const auto& line : lines) {
        for (int day = 0; day < PERF_DAYS; ++day) {
            format_day_figure(cells[day], days[day].*line.figure, line.format);
        }
        add_day_line(text, line.label, cells);
    }

    bool any_step = false;
    for (int i = 0; i < PERF_STEP_COUNT; ++i) {
        bool was_slow = false;
        for (int day = 0; day < PERF_DAYS; ++day) {
            const PerfDayFigure& step = days[day].steps[i];
            cells[day][0] = '\0';
            if (step.worst >= to_ms(PERF_SLOW_US)) {
                was_slow = true;
                format_day_figure(cells[day], step, DayFormat::Milliseconds);
            }
        }
        if (!was_slow) {
            continue;
        }
        if (!any_step) {
            text.add("\n\r  Slow steps\n\r");
            any_step = true;
        }
        add_day_line(text, STEP_NAMES[i], cells);
    }
    return text.whole();
}
