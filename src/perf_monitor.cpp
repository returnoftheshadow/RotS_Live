/* perf_monitor.cpp */

#include "perf_monitor.h"

#include "platdef.h"

#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <unistd.h>

#include "comm.h"
#include "game_boot_options.h"
#include "input_command_list.h"
#include "interpre.h"
#include "rots_net.h"
#include "signal_requests.h"
#include "structs.h"
#include "utils.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <iterator>

extern struct descriptor_data* descriptor_list;
extern int has_proxy;
extern long boot_time;

namespace {
constexpr int64_t US_PER_SECOND = 1000000;
constexpr int64_t NS_PER_US = 1000;
// At most one slow pulse is logged in this long.
constexpr int64_t SLOW_LINE_GAP_US = 10 * US_PER_SECOND;
constexpr unsigned int HANG_SECONDS = static_cast<unsigned int>(PERF_HANG_US / US_PER_SECOND);
static_assert(HANG_SECONDS == 5, "perf_stuck_line() says 5 seconds");

constexpr int64_t MINUTE_US = 60 * US_PER_SECOND;
constexpr int SECONDS_PER_HOUR = 3600;
// A pulse is a quarter of a second.
constexpr uint32_t PULSES_PER_MINUTE = 240;

// The history file, in lib/ beside the other data the running game writes.
constexpr char HISTORY_PATH[] = "perf_history";
// The timer's log lines, kept here too because the game log is deleted after a few days.
constexpr char LOG_PATH[] = "perf_log";

// A slow network is logged at most once in this long.
constexpr int64_t NETWORK_LINE_GAP_US = 10 * MINUTE_US;
// A player this far above their usual round trip is slowed.
constexpr int SLOWED_ABOVE_USUAL_MS = 100;
// A player's usual round trip is trusted from this many readings on.
constexpr int READINGS_TO_KNOW_USUAL = 5;
// The network is blamed only when at least this many players are slowed.
constexpr int LEAST_SLOWED_PLAYERS = 3;
// Each reading moves a player's usual round trip by one part in this many.
constexpr int USUAL_WEIGHT = 8;
// More players than one server can hold connections for.
constexpr int MAX_READINGS = 256;

// Room for the line perf_stuck_alarm() writes.
constexpr size_t STUCK_LINE_SIZE = 256;
// Room for a build time.
constexpr size_t BUILD_TEXT_SIZE = 32;
// Room for a log line's date, time and separator.
constexpr size_t DATE_TEXT_SIZE = 32;

// Where the game is, for perf_stuck_alarm(): the only state it shares with the game loop. Each is
// one lock-free atomic number, so the handler can never see half of one, even when it runs on
// another thread, as it can under the integration harness (see signal_requests.cpp).
static_assert(std::atomic<int>::is_always_lock_free, "a signal handler needs a lock-free int");
std::atomic<int> place_watched(0);
std::atomic<int> place_step(0);
std::atomic<int> place_utc_offset(0);
std::atomic<int> place_command(0);
std::atomic<int> place_script_kind(0);
std::atomic<int> place_script_number(0);
std::atomic<int> place_script_line(0);

int64_t read_steady_us()
{
    const std::chrono::steady_clock::duration since_start = std::chrono::steady_clock::now().time_since_epoch();
    return std::chrono::duration_cast<std::chrono::microseconds>(since_start).count();
}

// std::clock() is not used: on the 32-bit server its count wraps after about 36 minutes of
// processor time.
int64_t read_cpu_us()
{
    struct timespec used;
    if (clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &used) != 0) {
        return -1;
    }
    return static_cast<int64_t>(used.tv_sec) * US_PER_SECOND + used.tv_nsec / NS_PER_US;
}

time_t read_wall()
{
    return time(nullptr);
}

const PerfClock REAL_CLOCK = { read_steady_us, read_cpu_us, read_wall };
const PerfClock* active_clock = &REAL_CLOCK;
const char* history_path = HISTORY_PATH;
const char* log_path = LOG_PATH;
bool (*read_quality)(SocketType, rots_net::ConnectionQuality*) = rots_net::read_connection_quality;

// Everything the timer remembers. Its size is fixed, so timing a pulse never allocates.
struct MonitorState {
    // The pulse being timed.
    bool pulse_open = false;
    PulseSample sample = {};
    int64_t pulse_start_us = 0;
    int64_t pulse_start_cpu_us = 0;
    int64_t last_boundary_us = 0;

    // The typed line being timed, and the slowest one of this pulse. Command number 0 is a line
    // that was not a command.
    bool command_open = false;
    int64_t command_start_us = 0;
    int command_number = 0;
    int64_t slowest_command_us = -1;
    int slowest_command_number = 0;

    PerfWindow since_boot;
    LogLimiter slow_lines { SLOW_LINE_GAP_US };

    // The hour being filled, as hours since 1970.
    bool hour_known = false;
    int64_t hour = 0;
    PerfWindow this_hour;
    bool finished = false;
    bool history_failure_logged = false;
    bool log_failure_logged = false;

    // Once a minute: the last time, and the hour's sums of what was read.
    bool minute_known = false;
    int64_t last_minute_us = 0;
    int player_readings = 0;
    int64_t player_sum = 0;
    int player_most = 0;
    PerfNetwork network = {};
    int network_readings = 0;
    int64_t typical_sum_ms = 0;
    int hour_worst_ms = 0;
    uint32_t hour_resent = 0;
    LogLimiter network_lines { NETWORK_LINE_GAP_US };
};
MonitorState state;

// How many players are in the game now.
int count_playing()
{
    int playing = 0;
    for (const descriptor_data* connection = descriptor_list; connection != nullptr;
         connection = connection->next) {
        if (connection->descriptor && connection->connected == CON_PLYNG) {
            ++playing;
        }
    }
    return playing;
}

// The running program's build time in the given strftime format, or "unknown".
void format_build_time(char* out_text, size_t size, const char* format)
{
    struct stat program;
    const struct tm* parts = nullptr;
    if (stat("/proc/self/exe", &program) == 0) {
        parts = localtime(&program.st_mtime);
    }
    if (parts == nullptr || strftime(out_text, size, format, parts) == 0) {
        snprintf(out_text, size, "unknown");
    }
}

// Adds one whole line to the end of the timer's log file. Safe to call from a signal handler.
bool append_to_log_file(const char* line, size_t length)
{
    const int file = open(log_path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0666);
    if (file < 0) {
        return false;
    }
    const bool written = write(file, line, length) == static_cast<ssize_t>(length);
    const bool closed = close(file) == 0;
    return written && closed;
}

// Writes one of the timer's lines to the game log and, with its date, to the timer's own file.
void log_perf_line(const char* text)
{
    log(text);

    const time_t now = active_clock->wall();
    const struct tm* parts = localtime(&now);
    char date[DATE_TEXT_SIZE];
    if (parts == nullptr || strftime(date, sizeof(date), "%Y-%m-%d %H:%M:%S", parts) == 0) {
        date[0] = '\0';
    }
    char line[PERF_TEXT_SIZE + DATE_TEXT_SIZE];
    snprintf(line, sizeof(line), "%s :: %s\n", date, text);
    if (!append_to_log_file(line, strlen(line)) && !state.log_failure_logged) {
        state.log_failure_logged = true;
        log("SYSERR: perf_log cannot be written; the timer's lines are only in this log.");
    }
}

// Adds text to the end of the history file, under a header if the file is new.
bool append_history(const char* row)
{
    FILE* file = fopen(history_path, "a");
    if (file == nullptr) {
        return false;
    }

    bool written = true;
    if (fseek(file, 0, SEEK_END) == 0 && ftell(file) == 0) {
        char header[PERF_TEXT_SIZE];
        written = perf_history_header(header, sizeof(header)) && fputs(header, file) >= 0;
    }
    written = written && fputs(row, file) >= 0;
    // The text can wait in memory until the close, so only the close shows a full disk.
    const bool closed = fclose(file) == 0;
    return written && closed;
}

// Writes the hour's row, if anything was timed in it, and starts a new hour.
void close_hour()
{
    if (state.this_hour.pulses() > 0 || state.this_hour.hangs() > 0) {
        PerfPlayers players = {};
        players.most = state.player_most;
        if (state.player_readings > 0) {
            players.average = static_cast<double>(state.player_sum) / state.player_readings;
        }
        PerfNetwork network = {};
        if (state.network_readings > 0) {
            network.available = true;
            network.typical_ms = static_cast<int>(state.typical_sum_ms / state.network_readings);
            network.worst_ms = state.hour_worst_ms;
            network.resent = state.hour_resent;
        }
        const int minutes = static_cast<int>(
            (state.this_hour.pulses() + PULSES_PER_MINUTE / 2) / PULSES_PER_MINUTE);
        char build[BUILD_TEXT_SIZE];
        format_build_time(build, sizeof(build), "%Y-%m-%d %H:%M");

        char row[PERF_TEXT_SIZE];
        const bool written = perf_history_row(row, sizeof(row),
                                 static_cast<time_t>(state.hour * SECONDS_PER_HOUR), build, minutes,
                                 state.this_hour, players, perf_memory_kb(), network)
            && append_history(row);
        if (!written && !state.history_failure_logged) {
            state.history_failure_logged = true;
            log("SYSERR: perf_history cannot be written; the hourly performance numbers are lost.");
        }
    }

    state.this_hour.clear();
    state.player_readings = 0;
    state.player_sum = 0;
    state.player_most = 0;
    state.network_readings = 0;
    state.typical_sum_ms = 0;
    state.hour_worst_ms = 0;
    state.hour_resent = 0;
}

// Reads every player's connection. One that cannot be read, or is from this machine, is skipped.
void read_network(int64_t now_us)
{
    state.network = PerfNetwork {};
    if (has_proxy) {
        return; // Every connection would be the one to the proxy.
    }

    PlayerReading readings[MAX_READINGS];
    int count = 0;
    int unreadable = 0;
    uint32_t resent = 0;
    for (descriptor_data* connection = descriptor_list;
         connection != nullptr && count < MAX_READINGS; connection = connection->next) {
        if (!connection->descriptor || connection->connected != CON_PLYNG) {
            continue;
        }
        rots_net::ConnectionQuality quality;
        if (!read_quality(connection->descriptor, &quality)) {
            ++unreadable;
            continue;
        }
        if (quality.same_machine) {
            continue;
        }

        PlayerReading& reading = readings[count];
        reading.now_ms = static_cast<int>(quality.round_trip_us / 1000);
        reading.usual_ms = connection->perf_usual_ms;
        reading.readings = connection->perf_readings;
        if (reading.readings == 0) {
            reading.usual_ms = reading.now_ms;
        }
        ++count;

        // Rounded to the nearest, so the usual time can settle on the time it moves toward.
        connection->perf_usual_ms = static_cast<int>(
            (static_cast<int64_t>(reading.usual_ms) * (USUAL_WEIGHT - 1) + reading.now_ms + USUAL_WEIGHT / 2)
            / USUAL_WEIGHT);
        if (connection->perf_readings < READINGS_TO_KNOW_USUAL) {
            ++connection->perf_readings;
        }
        // What was resent before a connection's first reading, as at login, is not counted.
        if (reading.readings > 0 && quality.total_resent > connection->perf_resent_seen) {
            resent += quality.total_resent - connection->perf_resent_seen;
        }
        connection->perf_resent_seen = quality.total_resent;
    }
    if (count == 0 && unreadable > 0) {
        return;
    }

    state.network = perf_judge_network(readings, count);
    state.network.resent = resent;
    state.hour_resent += resent;
    if (count > 0) {
        ++state.network_readings;
        state.typical_sum_ms += state.network.typical_ms;
        state.hour_worst_ms = std::max(state.hour_worst_ms, state.network.worst_ms);
    }
    if (perf_network_is_slow(state.network) && state.network_lines.allow(now_us, nullptr)) {
        char line[PERF_TEXT_SIZE];
        perf_network_line(line, sizeof(line), state.network);
        log_perf_line(line);
    }
}

// The work due once an hour and once a minute. It runs inside the pulse it is timed with, so the
// timer's own cost shows in its numbers.
void run_housekeeping(int64_t now_us)
{
    const int64_t hour = static_cast<int64_t>(active_clock->wall()) / SECONDS_PER_HOUR;
    if (state.hour_known && hour != state.hour) {
        close_hour();
    }
    state.hour_known = true;
    state.hour = hour;

    if (state.minute_known && now_us - state.last_minute_us < MINUTE_US) {
        return;
    }
    state.minute_known = true;
    state.last_minute_us = now_us;
    const time_t now = time(nullptr);
    const struct tm* parts = localtime(&now);
    if (parts != nullptr) {
        place_utc_offset = static_cast<int>(parts->tm_gmtoff);
    }
    const int playing = count_playing();
    ++state.player_readings;
    state.player_sum += playing;
    state.player_most = std::max(state.player_most, playing);
    read_network(now_us);
}

// The middle of count values, which it puts in order; 0 with none.
int middle_of(int* values, int count)
{
    if (count <= 0) {
        return 0;
    }
    std::sort(values, values + count);
    return values[count / 2];
}

// Logs a pulse that hung and then finished. Each one is logged: they are too long to flood the log.
void log_hang()
{
    char line[PERF_TEXT_SIZE];
    perf_hang_line(line, sizeof(line), state.sample,
        perf_command_name(state.slowest_command_number), count_playing());
    log_perf_line(line);
}

void log_slow_pulse(int64_t now_us)
{
    uint32_t skipped = 0;
    if (!state.slow_lines.allow(now_us, &skipped)) {
        return;
    }

    char line[PERF_TEXT_SIZE];
    perf_slow_line(line, sizeof(line), state.sample,
        perf_command_name(state.slowest_command_number), count_playing(), skipped);
    log_perf_line(line);
}
} // namespace

//============================================================================
void perf_begin_pulse()
{
    if (boot_option(BOOT_PERF_TIMER) == 0) {
        return;
    }

    state.pulse_open = true;
    state.sample = PulseSample {};
    state.pulse_start_us = active_clock->steady_us();
    state.pulse_start_cpu_us = active_clock->cpu_us();
    state.last_boundary_us = state.pulse_start_us;
    state.command_open = false;
    state.slowest_command_us = -1;
    state.slowest_command_number = 0;

    place_step = static_cast<int>(PerfStep::Other);
    place_watched = 1;
    alarm(HANG_SECONDS);

    run_housekeeping(state.pulse_start_us);
    // The timer's own work is not part of the first step.
    perf_end_step(PerfStep::Other);
}

//============================================================================
void perf_enter_step(PerfStep step)
{
    place_step = static_cast<int>(step);
}

//============================================================================
void perf_end_step(PerfStep step)
{
    const int index = static_cast<int>(step);
    if (!state.pulse_open || index < 0 || index >= PERF_STEP_COUNT) {
        return;
    }

    const int64_t now_us = active_clock->steady_us();
    state.sample.step_us[index] += now_us - state.last_boundary_us;
    state.sample.step_ran[index] = true;
    state.last_boundary_us = now_us;
    // Until the next step is entered, what runs is not part of one.
    place_step = static_cast<int>(PerfStep::Other);
}

//============================================================================
void perf_end_pulse()
{
    if (!state.pulse_open) {
        return;
    }

    alarm(0);
    place_watched = 0;
    state.pulse_open = false;
    const int64_t now_us = active_clock->steady_us();
    const int64_t now_cpu_us = active_clock->cpu_us();
    state.sample.total_us = now_us - state.pulse_start_us;
    state.sample.cpu_us = -1;
    if (now_cpu_us >= 0 && state.pulse_start_cpu_us >= 0) {
        state.sample.cpu_us = now_cpu_us - state.pulse_start_cpu_us;
    }

    const time_t when = active_clock->wall();
    state.since_boot.add(state.sample, when);
    state.this_hour.add(state.sample, when);
    if (state.sample.total_us >= PERF_HANG_US) {
        log_hang();
    } else if (state.sample.total_us >= PERF_SLOW_US) {
        log_slow_pulse(now_us);
    }
}

//============================================================================
void perf_begin_command()
{
    if (!state.pulse_open) {
        return;
    }
    state.command_open = true;
    state.command_number = 0;
    state.command_start_us = active_clock->steady_us();
}

//============================================================================
void perf_note_command(int command_number)
{
    if (state.command_open && state.command_number == 0) {
        state.command_number = command_number;
    }
}

//============================================================================
void perf_end_command()
{
    if (!state.command_open) {
        return;
    }

    state.command_open = false;
    const int64_t took_us = active_clock->steady_us() - state.command_start_us;
    if (took_us > state.slowest_command_us) {
        state.slowest_command_us = took_us;
        state.slowest_command_number = state.command_number;
    }
}

//============================================================================
PerfCommandScope::PerfCommandScope(int command_number)
    : outer_command(place_command)
{
    perf_note_command(command_number);
    place_command = command_number;
}

//============================================================================
PerfCommandScope::~PerfCommandScope()
{
    place_command = outer_command;
}

//============================================================================
PerfScriptScope::PerfScriptScope(PerfScriptKind kind, int number)
    : outer_kind(place_script_kind)
    , outer_number(place_script_number)
    , outer_line(place_script_line)
{
    place_script_kind = static_cast<int>(kind);
    place_script_number = number;
    place_script_line = 0;
}

//============================================================================
PerfScriptScope::~PerfScriptScope()
{
    place_script_kind = outer_kind;
    place_script_number = outer_number;
    place_script_line = outer_line;
}

//============================================================================
void PerfScriptScope::at_line(int line)
{
    place_script_line = line;
}

//============================================================================
void perf_stuck_alarm(int)
{
    if (place_watched == 0) {
        // Not the timer's alarm: as before, note it and carry on.
        record_ignored_signal();
        return;
    }
    place_watched = 0;

    const int saved_errno = errno;
    PerfPlace place;
    // time() is safe here; localtime() is not, so the offset was read earlier. A time that cannot
    // be read is left out of the line.
    const time_t now = time(nullptr);
    place.local_time = now < 0 ? -1 : static_cast<int64_t>(now) + place_utc_offset;
    place.step = place_step;
    place.command = perf_command_name(place_command);
    place.kind = static_cast<PerfScriptKind>(static_cast<int>(place_script_kind));
    place.number = place_script_number;
    place.line = place_script_line;
    char line[STUCK_LINE_SIZE];
    const size_t length = perf_stuck_line(line, sizeof(line), place);
    // A line that cannot be written is lost; there is nothing more to do from here.
    const ssize_t written = write(STDERR_FILENO, line, length);
    (void)written;
    append_to_log_file(line, length);
    errno = saved_errno;
}

//============================================================================
const char* perf_command_name(int command_number)
{
    // Entry 0 is command 1; the list ends with an entry that is a line break.
    const int count = static_cast<int>(std::size(COMMAND_NAMES));
    for (int i = 0; i < count && COMMAND_NAMES[i][0] != '\n'; ++i) {
        if (i + 1 == command_number) {
            return COMMAND_NAMES[i][0] == '\0' ? nullptr : COMMAND_NAMES[i];
        }
    }
    return nullptr;
}

//============================================================================
void perf_finish()
{
    if (state.finished) {
        return;
    }
    state.finished = true;
    close_hour();
}

//============================================================================
const char* perf_build_text()
{
    static char build[BUILD_TEXT_SIZE];
    format_build_time(build, sizeof(build), "%b %d %H:%M");
    return build;
}

//============================================================================
long perf_memory_kb()
{
    FILE* file = fopen("/proc/self/statm", "r");
    if (file == nullptr) {
        return 0;
    }
    long total_pages = 0;
    long used_pages = 0;
    const int fields = fscanf(file, "%ld %ld", &total_pages, &used_pages);
    fclose(file);
    const long page_bytes = sysconf(_SC_PAGESIZE);
    if (fields != 2 || used_pages < 0 || page_bytes <= 0) {
        return 0;
    }
    return used_pages * (page_bytes / 1024);
}

//============================================================================
PerfNetwork perf_judge_network(const PlayerReading* readings, int count)
{
    PerfNetwork network = {};
    network.available = true;
    if (readings == nullptr) {
        return network;
    }

    int now[MAX_READINGS];
    int usual[MAX_READINGS];
    const int players = std::max(0, std::min(count, MAX_READINGS));
    for (int i = 0; i < players; ++i) {
        now[i] = readings[i].now_ms;
        usual[i] = readings[i].usual_ms;
        network.worst_ms = std::max(network.worst_ms, now[i]);
        if (readings[i].readings >= READINGS_TO_KNOW_USUAL
            && now[i] - usual[i] >= SLOWED_ABOVE_USUAL_MS) {
            ++network.slowed;
        }
    }
    network.playing = players;
    network.typical_ms = middle_of(now, players);
    network.usual_ms = middle_of(usual, players);
    return network;
}

//============================================================================
bool perf_network_is_slow(const PerfNetwork& network)
{
    return network.available && network.slowed >= LEAST_SLOWED_PLAYERS
        && network.slowed * 2 >= network.playing;
}

//============================================================================
const PerfNetwork& perf_network_now()
{
    return state.network;
}

//============================================================================
ACMD(do_perf)
{
    if (IS_NPC(ch)) {
        return;
    }
    if (boot_option(BOOT_PERF_TIMER) == 0) {
        send_to_char("The performance timer is off (gameoptions perf_timer).\n\r", ch);
        return;
    }

    char screen[PERF_TEXT_SIZE];
    perf_screen(screen, sizeof(screen), static_cast<time_t>(boot_time), perf_build_text(),
        state.since_boot, count_playing(), perf_memory_kb(), state.network);
    send_to_char(screen, ch);
}

//============================================================================
const PerfWindow& perf_since_boot()
{
    return state.since_boot;
}

//============================================================================
void perf_set_clock_for_tests(const PerfClock* clock)
{
    active_clock = clock == nullptr ? &REAL_CLOCK : clock;
}

//============================================================================
void perf_set_history_path_for_tests(const char* path)
{
    history_path = path == nullptr ? HISTORY_PATH : path;
}

//============================================================================
void perf_set_log_path_for_tests(const char* path)
{
    log_path = path == nullptr ? LOG_PATH : path;
}

//============================================================================
void perf_set_quality_reader_for_tests(bool (*reader)(SocketType, rots_net::ConnectionQuality*))
{
    read_quality = reader == nullptr ? rots_net::read_connection_quality : reader;
}

//============================================================================
void perf_reset_for_tests()
{
    state = MonitorState();
    alarm(0);
    place_watched = 0;
}
