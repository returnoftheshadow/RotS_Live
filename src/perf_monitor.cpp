#include "perf_monitor.h"

#include "platdef.h"

#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <unistd.h>

#include "comm.h"
#include "game_boot_options.h"
#include "interpre.h"
#include "rots/net/rots_net.h"
#include "rots/pulse_timing/log_limiter.h"
#include "rots/pulse_timing/script_place.h"
#include "rots/typed_commands/input_command_list.h"
#include "server_log.h"
#include "signal_requests.h"
#include "structs.h"
#include "utils.h"

// Written on the server by scripts/deploy.py, so a developer's build has none.
#if __has_include("build_commit.h")
#include "build_commit.h"
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <memory>
#include <optional>

extern struct descriptor_data* descriptor_list;
extern int has_proxy;
extern long boot_time;
extern int running_mob_vnum;

using namespace rots::pulse_timing;
using rots::boot_options::OptionId;
using rots::typed_commands::COMMAND_NAMES;

namespace {
constexpr int64_t US_PER_SECOND = 1000000;
constexpr int64_t NS_PER_US = 1000;
// At most one slow pulse is logged in this long, unless a much longer one follows.
constexpr int64_t SLOW_LINE_GAP_US = 10 * US_PER_SECOND;
constexpr unsigned int HANG_SECONDS = static_cast<unsigned int>(PERF_HANG_US / US_PER_SECOND);
static_assert(HANG_SECONDS == 5, "perf_stuck_line() says 5 seconds");

constexpr int64_t MINUTE_US = 60 * US_PER_SECOND;
constexpr int SECONDS_PER_HOUR = 3600;
// A pulse is a quarter of a second.
constexpr uint32_t PULSES_PER_MINUTE = 240;

// The history file, in lib/ beside the other data the running game writes.
constexpr char HISTORY_PATH[] = "perf_history";
// What its lines that name the columns begin with.
constexpr char HEADER_START[] = "time\tbuild\t";
// The timer's log lines, kept here too because the game log is deleted after a few days.
constexpr char LOG_PATH[] = "perf_log";
// Where Linux shows the server's own numbers.
constexpr char PROC_PATH[] = "/proc";
// Room for the start of one of those files, and for its name.
constexpr size_t PROC_TEXT_SIZE = 512;
constexpr size_t PROC_NAME_SIZE = 256;
// A percentage is only taken over at least this long.
constexpr int64_t SHORTEST_PERCENT_US = MINUTE_US / 2;

// perf days reads this much of the history file's end: about ten days of hourly rows.
constexpr long HISTORY_READ_SIZE = 256 * 1024;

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
// The commit the program was built from, or null when the build does not say.
#ifdef ROTS_BUILD_COMMIT
constexpr const char* BUILD_COMMIT = ROTS_BUILD_COMMIT;
#else
constexpr const char* BUILD_COMMIT = nullptr;
#endif
// Room for a build time.
constexpr size_t BUILD_TEXT_SIZE = 32;
// Room for a log line's date, time and separator.
constexpr size_t DATE_TEXT_SIZE = 32;

// Where the game is, for perf_stuck_alarm(): with running_script(), the only state it shares with
// the game loop. Each is one lock-free atomic number, so the handler can never see half of one,
// even when it runs on another thread, as it can under the integration harness (see
// signal_requests.cpp).
static_assert(std::atomic<int>::is_always_lock_free, "a signal handler needs a lock-free int");
std::atomic<int> place_watched(0);
std::atomic<int> place_step(0);
std::atomic<int> place_utc_offset(0);
std::atomic<int> place_command(0);

// What std::chrono::steady_clock reads on Linux, asked for directly: this runs hundreds of times a
// pulse, and the server is built without optimizing, where going through std::chrono costs more.
int64_t read_steady_us()
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return static_cast<int64_t>(now.tv_sec) * US_PER_SECOND + now.tv_nsec / NS_PER_US;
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
const char* proc_path = PROC_PATH;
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
    // The slowest script the typed line being timed ran, and the slowest line's.
    PerfScriptRun command_script;
    PerfScriptRun slowest_command_script;

    // The action being timed, if any, and the slowest one of each step of this pulse.
    bool action_open = false;
    int64_t action_start_us = 0;
    PerfAction action;
    std::array<PerfAction, PERF_STEP_COUNT> slowest_actions;

    PerfWindow since_boot;
    // The longest pulse of those, without what the server did.
    PerfPulseReport worst_pulse;
    LogLimiter slow_lines { SLOW_LINE_GAP_US };
    LogLimiter late_lines { SLOW_LINE_GAP_US };

    // The hour being filled, as hours since 1970.
    bool hour_known = false;
    int64_t hour = 0;
    PerfWindow this_hour;
    bool finished = false;
    bool history_failure_logged = false;
    // Where the history file's last header is; -1 until it is looked for.
    long header_place = -1;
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

    // The server's counters and the game's processor time at the last minute, and the hour's sums
    // of what they came to.
    bool server_known = false;
    int64_t server_when_us = 0;
    int64_t server_game_cpu_us = 0;
    PerfServerCounters server;
    PerfHour hour_use;

    // The minute being filled and the last whole one, with what the server did in it. The counters
    // are kept apart from those above, which are also read when an hour ends.
    PerfWindow this_minute;
    int64_t minute_log_us = 0;
    int64_t minute_log_worst_us = 0;
    int64_t last_minute_log_us = 0;
    int64_t last_minute_log_worst_us = 0;
    PerfWindow last_minute;
    bool last_minute_known = false;
    PerfServerCounters minute_server;
    int64_t minute_game_cpu_us = -1;
    PerfServerUse last_minute_use;
    double last_minute_game_cpu = -1;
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
void write_perf_line(const char* text)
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

// Counts a pulse that starts late_us after it was due.
void count_late(int64_t late_us)
{
    state.since_boot.add_late(late_us);
    state.this_hour.add_late(late_us);
    state.this_minute.add_late(late_us);
}

// What the server did since the last minute's reading.
PerfServerUse server_use_now(int64_t now_us)
{
    if (!state.server_known) {
        return PerfServerUse();
    }
    return perf_server_use(state.server, perf_read_server_counters(), now_us - state.server_when_us);
}

// Writes one of the timer's lines. Between pulses nothing else times the write, and the next pulse
// is due only after it, so one that stalls is counted as a late start and gets a line of its own.
void log_perf_line(const char* text)
{
    const int64_t start_us = active_clock->steady_us();
    write_perf_line(text);
    const int64_t end_us = active_clock->steady_us();
    if (state.pulse_open || end_us - start_us < PERF_LATE_US) {
        return;
    }
    count_late(end_us - start_us);

    char line[PERF_TEXT_SIZE];
    perf_own_line(line, sizeof(line), end_us - start_us, server_use_now(end_us), count_playing());
    write_perf_line(line);
    // That line's own stall is counted, but sets off no other.
    const int64_t again_us = active_clock->steady_us() - end_us;
    if (again_us >= PERF_LATE_US) {
        count_late(again_us);
    }
}

// True for a history file's line that names the columns.
bool is_header(const char* line)
{
    return strncmp(line, HEADER_START, strlen(HEADER_START)) == 0;
}

// Reads the last header of an open history file, which names the columns of the rows after it.
// The whole file is searched only the first time, or when it is not where it was. False if there
// is none.
bool read_last_header(FILE* file, char (&out_header)[PERF_TEXT_SIZE])
{
    if (state.header_place >= 0 && fseek(file, state.header_place, SEEK_SET) == 0
        && fgets(out_header, sizeof(out_header), file) != nullptr && is_header(out_header)) {
        return true;
    }

    state.header_place = -1;
    // Only as far as the file's size, so that what is no ordinary file cannot be read for ever.
    if (fseek(file, 0, SEEK_END) != 0) {
        return false;
    }
    const long end = ftell(file);
    rewind(file);
    char line[PERF_TEXT_SIZE];
    long place = 0;
    while (place < end && fgets(line, sizeof(line), file) != nullptr) {
        if (is_header(line)) {
            state.header_place = place;
            snprintf(out_header, sizeof(out_header), "%s", line);
        }
        place = ftell(file);
    }
    return state.header_place >= 0;
}

// True if the file's last line has no end, as when the disk filled up part way through it.
bool ends_mid_line(FILE* file)
{
    return fseek(file, -1, SEEK_END) == 0 && fgetc(file) != '\n';
}

// Adds a row to the end of the history file. A new header goes first when the file is new or its
// last one names other columns, as after a build that added some.
bool append_history(const char* row)
{
    FILE* file = fopen(history_path, "a+");
    if (file == nullptr) {
        return false;
    }

    char header[PERF_TEXT_SIZE];
    char last_header[PERF_TEXT_SIZE];
    bool written = perf_history_header(header, sizeof(header));
    const bool same_columns = read_last_header(file, last_header) && strcmp(header, last_header) == 0;
    const bool unfinished = ends_mid_line(file);
    written = fseek(file, 0, SEEK_END) == 0 && written;
    if (unfinished) {
        written = written && fputc('\n', file) != EOF;
    }
    if (!same_columns) {
        const long place = ftell(file);
        written = written && fputs(header, file) >= 0;
        state.header_place = place;
    }
    written = written && fputs(row, file) >= 0;
    // The text can wait in memory until the close, so only the close shows a full disk.
    const bool closed = fclose(file) == 0;
    return written && closed;
}

// Writes the row of the hour being filled to out_row. False if it does not fit.
bool write_hour_row(char (&out_row)[PERF_TEXT_SIZE])
{
    PerfHour hour = state.hour_use;
    PerfPlayers& players = hour.players;
    players.most = state.player_most;
    if (state.player_readings > 0) {
        players.average = static_cast<double>(state.player_sum) / state.player_readings;
    }
    PerfNetwork& network = hour.network;
    if (state.network_readings > 0) {
        network.available = true;
        network.typical_ms = static_cast<int>(state.typical_sum_ms / state.network_readings);
        network.worst_ms = state.hour_worst_ms;
        network.resent = state.hour_resent;
    }
    hour.memory_kb = perf_memory_kb();
    hour.minutes = static_cast<int>(
        (state.this_hour.pulses() + PULSES_PER_MINUTE / 2) / PULSES_PER_MINUTE);
    char build[BUILD_TEXT_SIZE];
    format_build_time(build, sizeof(build), "%Y-%m-%d %H:%M");

    return perf_history_row(out_row, sizeof(out_row), static_cast<time_t>(state.hour * SECONDS_PER_HOUR),
        build, BUILD_COMMIT, state.this_hour, hour);
}

// Writes the hour's row, if anything was timed in it, and starts a new hour.
void close_hour()
{
    if (state.this_hour.pulses() > 0 || state.this_hour.hangs() > 0) {
        char row[PERF_TEXT_SIZE];
        const bool written = write_hour_row(row) && append_history(row);
        if (!written && !state.history_failure_logged) {
            state.history_failure_logged = true;
            log("SYSERR: perf_history cannot be written; the hourly performance numbers are lost.");
        }
    }

    state.this_hour.clear();
    state.hour_use = PerfHour();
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

    if (perf_network_is_slow(state.network)) {
        const std::optional<std::uint32_t> skipped = state.network_lines.allow(now_us);
        if (skipped.has_value()) {
            char line[PERF_TEXT_SIZE];
            perf_network_line(line, sizeof(line), state.network);
            log_perf_line(line);
        }
    }
}

// Adds one reading to an hour's percentage.
void add_percent(PerfPercent& out_percent, double value)
{
    ++out_percent.count;
    out_percent.sum += value;
    out_percent.worst = std::max(out_percent.worst, value);
}

// Reads the server's counters and the game's processor time, and adds what they came to since the
// last reading to the hour.
void read_server(int64_t now_us, int64_t game_cpu_us)
{
    const PerfServerCounters latest = perf_read_server_counters();
    const int64_t elapsed_us = now_us - state.server_when_us;
    if (state.server_known && elapsed_us > 0) {
        const PerfServerUse use = perf_server_use(state.server, latest, elapsed_us);
        PerfHour& hour = state.hour_use;
        const bool long_enough = elapsed_us >= SHORTEST_PERCENT_US;
        if (use.cpu_known) {
            hour.host_known = true;
            hour.host_took_ms += use.host_took_ms;
            if (long_enough) {
                add_percent(hour.server_cpu, use.cpu_percent);
            }
        }
        if (use.disk_known) {
            hour.disk_known = true;
            hour.disk_wait_ms += use.disk_wait_ms;
        }
        if (long_enough && game_cpu_us >= 0 && state.server_game_cpu_us >= 0) {
            add_percent(hour.game_cpu, 100.0 * (game_cpu_us - state.server_game_cpu_us) / elapsed_us);
        }
    }
    state.server_known = true;
    state.server_when_us = now_us;
    state.server_game_cpu_us = game_cpu_us;
    state.server = latest;
}

// Ends the minute that perf shows, elapsed_us long, after read_server() has read the counters.
void close_minute(int64_t elapsed_us)
{
    state.last_minute = state.this_minute;
    state.last_minute_known = true;
    state.this_minute.clear();
    state.last_minute_log_us = state.minute_log_us;
    state.last_minute_log_worst_us = state.minute_log_worst_us;
    state.minute_log_us = 0;
    state.minute_log_worst_us = 0;
    state.last_minute_use = PerfServerUse();
    state.last_minute_game_cpu = -1;
    if (elapsed_us > 0) {
        state.last_minute_use = perf_server_use(state.minute_server, state.server, elapsed_us);
        if (state.minute_game_cpu_us >= 0 && state.server_game_cpu_us >= state.minute_game_cpu_us) {
            state.last_minute_game_cpu = 100.0 * (state.server_game_cpu_us - state.minute_game_cpu_us) / elapsed_us;
        }
    }
}

// False while the timer is off, and before the first pulse, when there is nothing to add them to.
bool counts_log_writes()
{
    return state.hour_known && game_boot_options.running(OptionId::PERF_TIMER) != 0;
}

// Adds writes to the game log to the hour and the minute being filled.
void count_log_writes(int64_t total_us, int64_t longest_us)
{
    state.hour_use.log_us += total_us;
    state.hour_use.log_worst_us = std::max(state.hour_use.log_worst_us, longest_us);
    state.minute_log_us += total_us;
    state.minute_log_worst_us = std::max(state.minute_log_worst_us, longest_us);
}

// Counts the server log's writes. One write is timed at a time.
class PerfLogWriteTimer final : public LogWriteTimer {
public:
    void start_write() override { timed_write.emplace(); }
    void end_write() override { timed_write.reset(); }

    void add_background_writes(
        std::chrono::microseconds total_time, std::chrono::microseconds longest_write) override
    {
        const int64_t total_us = total_time.count();
        const int64_t longest_us = longest_write.count();
        perf_add_background_log_writes(total_us, longest_us);
    }

private:
    // The write being timed, if any.
    std::optional<PerfLogWriteScope> timed_write;
};

// Drops the readings and the minute being filled when the timer is switched off, so that what
// happens until it is on again counts for nothing. Any other gap was a freeze, and counts.
void forget_readings()
{
    if (!state.minute_known) {
        return;
    }
    state.server_known = false;
    state.minute_known = false;
    state.last_minute_known = false;
    state.this_minute.clear();
    state.minute_log_us = 0;
    state.minute_log_worst_us = 0;
}

// Starts timing an action, unless one is being timed already. True if it did. Over a hundred mobs
// a pulse come through here and end_action(), so neither copies more than it must.
bool begin_action(int zone_number, int mob_number, int program_number)
{
    if (!state.pulse_open || state.action_open) {
        return false;
    }
    state.action_open = true;
    PerfAction& action = state.action;
    action.step = static_cast<PerfStep>(static_cast<int>(place_step));
    action.zone = zone_number;
    action.mob = mob_number;
    action.program = program_number;
    action.script.kind = PerfScriptKind::NONE;
    action.script.took_us = -1;
    action.command = nullptr;
    action.command_us = -1;
    state.action_start_us = active_clock->steady_us();
    return true;
}

// Finishes the action begin_action() started, and keeps it if it is its step's slowest.
void end_action()
{
    state.action_open = false;
    const int64_t took_us = active_clock->steady_us() - state.action_start_us;
    PerfAction& slowest = state.slowest_actions[static_cast<std::size_t>(state.action.step)];
    if (took_us > slowest.took_us) {
        state.action.took_us = took_us;
        slowest = state.action;
    }
}

// Starts timing a script or command that runs outside any other action: the work of the mob whose
// turn it is, if it is one's.
bool begin_action_of_running_mob()
{
    return begin_action(-1, running_mob_vnum, -1);
}

// The work due once an hour and once a minute. It runs inside the pulse it is timed with, so the
// timer's own cost shows in its numbers.
void run_housekeeping(int64_t now_us)
{
    const int64_t hour = static_cast<int64_t>(active_clock->wall()) / SECONDS_PER_HOUR;
    const bool hour_over = state.hour_known && hour != state.hour;
    const bool minute_due = !state.minute_known || now_us - state.last_minute_us >= MINUTE_US;
    // Read before anything below writes to the disk, and only once, so that a write that stalls
    // shows in what the server did since. Up to now that belongs to the hour that is ending.
    if (minute_due || (hour_over && state.server_known)) {
        read_server(now_us, state.pulse_start_cpu_us);
    }
    if (hour_over) {
        close_hour();
    }
    state.hour_known = true;
    state.hour = hour;

    if (!minute_due) {
        return;
    }
    const bool minute_over = state.minute_known;
    const int64_t elapsed_us = now_us - state.last_minute_us;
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
    if (minute_over) {
        close_minute(elapsed_us);
    }
    state.minute_server = state.server;
    state.minute_game_cpu_us = state.server_game_cpu_us;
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

// The pulse just timed and what ran in it.
PerfPulseReport report_what_ran()
{
    PerfPulseReport report;
    report.sample = state.sample;
    report.command = perf_command_name(state.slowest_command_number);
    report.command_us = state.slowest_command_us;
    report.command_script = state.slowest_command_script;
    report.actions = state.slowest_actions;
    return report;
}

// Everything the line for this slow or hung pulse shows.
PerfPulseReport report_pulse(int64_t now_us, uint32_t skipped)
{
    PerfPulseReport report = report_what_ran();
    report.server = server_use_now(now_us);
    report.playing = count_playing();
    report.skipped = skipped;
    return report;
}

// Logs a pulse that hung and then finished. Each one is logged: they are too long to flood the log.
void log_hang(int64_t now_us)
{
    char line[PERF_TEXT_SIZE];
    perf_hang_line(line, sizeof(line), report_pulse(now_us, 0));
    log_perf_line(line);
}

void log_slow_pulse(int64_t now_us)
{
    const std::optional<std::uint32_t> skipped = state.slow_lines.allow(now_us, state.sample.total_us);
    if (!skipped.has_value()) {
        return;
    }

    char line[PERF_TEXT_SIZE];
    perf_slow_line(line, sizeof(line), report_pulse(now_us, *skipped));
    log_perf_line(line);
}

// Reads the start of one of the server's own files as text. False if it cannot be read.
bool read_proc_text(const char* name, char (&out_text)[PROC_TEXT_SIZE])
{
    char path[PROC_NAME_SIZE];
    const int length = snprintf(path, sizeof(path), "%s/%s", proc_path, name);
    if (length < 0 || static_cast<size_t>(length) >= sizeof(path)) {
        return false;
    }
    const int file = open(path, O_RDONLY | O_CLOEXEC);
    if (file < 0) {
        return false;
    }
    const ssize_t used = read(file, out_text, sizeof(out_text) - 1);
    close(file);
    if (used <= 0) {
        return false;
    }
    out_text[used] = '\0';
    return true;
}

// Reads the server's memory and load as they are now. What cannot be read stays unknown.
void read_server_now(PerfScreen& out_screen)
{
    char text[PROC_TEXT_SIZE];
    long total_kb = 0;
    long available_kb = 0;
    if (read_proc_text("meminfo", text)
        && sscanf(text, "MemTotal: %ld kB MemFree: %*d kB MemAvailable: %ld kB", &total_kb, &available_kb) == 2
        && available_kb >= 0 && total_kb >= available_kb) {
        out_screen.server_memory_total_kb = total_kb;
        out_screen.server_memory_used_kb = total_kb - available_kb;
    }
    double load = 0;
    if (read_proc_text("loadavg", text) && sscanf(text, "%lf", &load) == 1) {
        out_screen.server_load = load;
    }
}

// Writes the perf screen.
void show_now(char (&out_text)[PERF_TEXT_SIZE])
{
    PerfScreen screen;
    screen.since = static_cast<time_t>(boot_time);
    screen.build = perf_build_text();
    screen.commit = BUILD_COMMIT;
    screen.playing = count_playing();
    screen.network = state.network;
    screen.boot = &state.since_boot;
    screen.worst = &state.worst_pulse;
    screen.log_us = state.last_minute_log_us;
    screen.log_worst_us = state.last_minute_log_worst_us;
    if (state.last_minute_known) {
        screen.minute = &state.last_minute;
    }
    screen.server = state.last_minute_use;
    screen.game_cpu_percent = state.last_minute_game_cpu;
    screen.game_memory_kb = perf_memory_kb();
    read_server_now(screen);
    perf_screen(out_text, sizeof(out_text), screen);
}

// Adds row to the day its date is of, if that is one of out_days. The text of row is cut up;
// header is copied first.
void add_row_to_days(std::array<PerfDay, PERF_DAYS>& out_days, const char (&dates)[PERF_DAYS][DATE_TEXT_SIZE],
    const char* header, char* row)
{
    for (int i = 0; i < PERF_DAYS; ++i) {
        const size_t length = strlen(dates[i]);
        if (length > 0 && strncmp(row, dates[i], length) == 0) {
            char names[PERF_TEXT_SIZE];
            snprintf(names, sizeof(names), "%s", header);
            perf_add_row_to_day(out_days[static_cast<std::size_t>(i)], names, row);
            return;
        }
    }
}

// Adds the rows at the end of the history file to out_days. No file yet is no history.
void read_history(std::array<PerfDay, PERF_DAYS>& out_days, const char (&dates)[PERF_DAYS][DATE_TEXT_SIZE])
{
    FILE* file = fopen(history_path, "r");
    if (file == nullptr) {
        return;
    }
    char header[PERF_TEXT_SIZE];
    char row[PERF_TEXT_SIZE];
    if (read_last_header(file, header)) {
        long start = 0;
        if (fseek(file, 0, SEEK_END) == 0) {
            start = std::max(0L, ftell(file) - HISTORY_READ_SIZE);
        }
        // Rows read before an earlier header is met go by the last one: columns are only ever added
        // at the end, so it is right for the columns they have.
        fseek(file, start, SEEK_SET);
        if (start > 0 && fgets(row, sizeof(row), file) == nullptr) {
            row[0] = '\0'; // That was the rest of a row that began earlier.
        }
        while (fgets(row, sizeof(row), file) != nullptr) {
            if (is_header(row)) {
                snprintf(header, sizeof(header), "%s", row);
            } else {
                add_row_to_days(out_days, dates, header, row);
            }
        }
    }
    fclose(file);
}

// Writes the perf days screen: the history file's last days and the hour being filled.
void show_days(char (&out_text)[PERF_TEXT_SIZE])
{
    std::array<PerfDay, PERF_DAYS> days;
    char dates[PERF_DAYS][DATE_TEXT_SIZE] = {};
    const time_t now = active_clock->wall();
    const struct tm* parts = localtime(&now);
    if (parts != nullptr) {
        const struct tm today = *parts;
        for (int i = 0; i < PERF_DAYS; ++i) {
            // Noon, so that a change of the clocks cannot move it to another day.
            struct tm day = today;
            day.tm_mday -= PERF_DAYS - 1 - i;
            day.tm_hour = 12;
            day.tm_isdst = -1;
            days[static_cast<std::size_t>(i)].when = mktime(&day);
            strftime(dates[i], sizeof(dates[i]), "%Y-%m-%d", &day);
        }
    }
    read_history(days, dates);

    char header[PERF_TEXT_SIZE];
    char row[PERF_TEXT_SIZE];
    if ((state.this_hour.pulses() > 0 || state.this_hour.hangs() > 0)
        && perf_history_header(header, sizeof(header)) && write_hour_row(row)) {
        add_row_to_days(days, dates, header, row);
    }
    perf_days_screen(out_text, sizeof(out_text), days);
}
} // namespace

//============================================================================
void perf_note_wake(std::chrono::steady_clock::time_point due)
{
    if (game_boot_options.running(OptionId::PERF_TIMER) == 0) {
        return;
    }
    const int64_t due_us = std::chrono::duration_cast<std::chrono::microseconds>(due.time_since_epoch()).count();
    const int64_t now_us = active_clock->steady_us();
    const int64_t late_us = now_us - due_us;
    if (late_us < PERF_LATE_US) {
        return;
    }

    count_late(late_us);
    const std::optional<std::uint32_t> skipped = state.late_lines.allow(now_us, late_us);
    if (!skipped.has_value()) {
        return;
    }
    char line[PERF_TEXT_SIZE];
    perf_late_line(line, sizeof(line), late_us, server_use_now(now_us), count_playing(), *skipped);
    log_perf_line(line);
}

//============================================================================
void perf_begin_pulse()
{
    if (game_boot_options.running(OptionId::PERF_TIMER) == 0) {
        forget_readings();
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
    state.slowest_command_script = PerfScriptRun();
    state.action_open = false;
    // One that took no time is not shown, whatever else it still says.
    for (PerfAction& slowest : state.slowest_actions) {
        slowest.took_us = -1;
    }

    place_step = static_cast<int>(PerfStep::OTHER);
    place_watched = 1;
    alarm(HANG_SECONDS);

    run_housekeeping(state.pulse_start_us);
    // The timer's own work is not part of the first step.
    perf_end_step(PerfStep::OTHER);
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
    const std::size_t slot = static_cast<std::size_t>(index);
    state.sample.step_us[slot] += now_us - state.last_boundary_us;
    state.sample.step_ran[slot] = true;
    state.last_boundary_us = now_us;
    // Until the next step is entered, what runs is not part of one.
    place_step = static_cast<int>(PerfStep::OTHER);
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
    const int64_t worst_before_us = state.since_boot.worst_us();
    state.since_boot.add(state.sample, when);
    if (state.since_boot.worst_us() > worst_before_us) {
        state.worst_pulse = report_what_ran();
    }
    state.this_hour.add(state.sample, when);
    state.this_minute.add(state.sample, when);
    if (state.sample.total_us >= PERF_HANG_US) {
        log_hang(now_us);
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
    state.command_script = PerfScriptRun();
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
        state.slowest_command_script = state.command_script;
    }
}

//============================================================================
PerfCommandScope::PerfCommandScope(int command_number)
    : outer_command(place_command)
    , started_us(-1)
    , owns_action(false)
{
    perf_note_command(command_number);
    if (outer_command == 0 && state.pulse_open) {
        owns_action = begin_action_of_running_mob();
        started_us = active_clock->steady_us();
    }
    place_command = command_number;
}

//============================================================================
PerfCommandScope::~PerfCommandScope()
{
    if (started_us >= 0 && state.action_open) {
        const int64_t took_us = active_clock->steady_us() - started_us;
        if (took_us > state.action.command_us) {
            state.action.command_us = took_us;
            state.action.command = perf_command_name(place_command);
        }
    }
    if (owns_action) {
        end_action();
    }
    place_command = outer_command;
}

//============================================================================
PerfTimedScriptScope::PerfTimedScriptScope(PerfScriptKind kind, int number)
    : is_timed(state.pulse_open && running_script().kind == PerfScriptKind::NONE)
    , owns_action(is_timed && begin_action_of_running_mob())
    , started_us(is_timed ? active_clock->steady_us() : -1)
    , place(kind, number)
{
}

//============================================================================
PerfTimedScriptScope::~PerfTimedScriptScope()
{
    if (!is_timed) {
        return;
    }

    // Still this scope's own: place gives the outer one's back only after this.
    const RunningScript script = running_script();
    PerfScriptRun run;
    run.kind = script.kind;
    run.number = script.number;
    run.program = script.kind == PerfScriptKind::MOB_PROGRAM ? script.line : -1;
    run.took_us = active_clock->steady_us() - started_us;
    if (state.command_open && run.took_us > state.command_script.took_us) {
        state.command_script = run;
    }
    if (state.action_open && run.took_us > state.action.script.took_us) {
        state.action.script = run;
    }
    // A program that is an action of its own is its mob's; within another it is not.
    if (owns_action && run.kind == PerfScriptKind::MOB_PROGRAM && state.action.mob < 0) {
        state.action.mob = run.number;
    }
    if (owns_action) {
        end_action();
    }
}

//============================================================================
void PerfTimedScriptScope::at_line(int line)
{
    place.at_line(line);
}

//============================================================================
PerfActionScope::PerfActionScope(int zone_number, int mob_number, int program_number)
    : owns_action(begin_action(zone_number, mob_number, program_number))
{
}

//============================================================================
PerfActionScope PerfActionScope::for_zone(int zone_number)
{
    return PerfActionScope(zone_number, -1, -1);
}

//============================================================================
PerfActionScope PerfActionScope::for_mob(int mob_number, int program_number)
{
    return PerfActionScope(-1, mob_number, program_number > 0 ? program_number : -1);
}

//============================================================================
PerfActionScope::~PerfActionScope()
{
    if (owns_action) {
        end_action();
    }
}

//============================================================================
PerfLogWriteScope::PerfLogWriteScope()
    : started_us(-1)
{
    if (counts_log_writes()) {
        started_us = active_clock->steady_us();
    }
}

//============================================================================
PerfLogWriteScope::~PerfLogWriteScope()
{
    if (started_us < 0) {
        return;
    }
    const int64_t took_us = active_clock->steady_us() - started_us;
    count_log_writes(took_us, took_us);
    if (state.pulse_open) {
        state.sample.log_us += took_us;
    }
}

//============================================================================
void perf_add_background_log_writes(int64_t total_us, int64_t longest_us)
{
    if (counts_log_writes()) {
        count_log_writes(total_us, longest_us);
    }
}

//============================================================================
LogWriteTimer& perf_log_write_timer()
{
    // Never destroyed: the log may still write while the program ends.
    static PerfLogWriteTimer& timer = *std::make_unique<PerfLogWriteTimer>().release();
    return timer;
}

//============================================================================
PerfServerCounters perf_read_server_counters()
{
    PerfServerCounters counters;
    char text[PROC_TEXT_SIZE];
    // The first line sums every processor: user, nice, system, idle, waiting for the disk, two
    // kinds of interrupt, and the time the host took.
    unsigned long long ticks[8] = {};
    if (read_proc_text("stat", text)
        && sscanf(text, "cpu %llu %llu %llu %llu %llu %llu %llu %llu", &ticks[0], &ticks[1], &ticks[2],
               &ticks[3], &ticks[4], &ticks[5], &ticks[6], &ticks[7])
            == 8) {
        counters.cpu_known = true;
        for (const unsigned long long tick_count : ticks) {
            counters.total_ticks += tick_count;
        }
        counters.host_ticks = ticks[7];
        counters.busy_ticks = counters.total_ticks - ticks[3] - ticks[4] - ticks[7];
    }
    unsigned long long waited_us = 0;
    if (read_proc_text("pressure/io", text)
        && sscanf(text, "some avg10=%*f avg60=%*f avg300=%*f total=%llu", &waited_us) == 1) {
        counters.disk_known = true;
        counters.disk_wait_us = waited_us;
    }
    return counters;
}

//============================================================================
PerfServerUse perf_server_use(const PerfServerCounters& before, const PerfServerCounters& after,
    int64_t elapsed_us)
{
    PerfServerUse use;
    use.elapsed_us = std::max<int64_t>(elapsed_us, 0);
    const long ticks_per_second = sysconf(_SC_CLK_TCK);
    if (before.cpu_known && after.cpu_known && ticks_per_second > 0
        && after.total_ticks >= before.total_ticks && after.busy_ticks >= before.busy_ticks
        && after.host_ticks >= before.host_ticks) {
        use.cpu_known = true;
        const uint64_t total = after.total_ticks - before.total_ticks;
        if (total > 0) {
            use.cpu_percent = 100.0 * (after.busy_ticks - before.busy_ticks) / total;
        }
        use.host_took_ms = static_cast<int64_t>(
            (after.host_ticks - before.host_ticks) * 1000 / ticks_per_second);
    }
    if (before.disk_known && after.disk_known && after.disk_wait_us >= before.disk_wait_us) {
        use.disk_known = true;
        use.disk_wait_ms = static_cast<int64_t>((after.disk_wait_us - before.disk_wait_us) / 1000);
    }
    return use;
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
    place.script = running_script();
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
    if (state.server_known) {
        read_server(active_clock->steady_us(), active_clock->cpu_us());
    }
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
    if (game_boot_options.running(OptionId::PERF_TIMER) == 0) {
        send_to_char("The performance timer is off (gameoptions perf_timer).\n\r", ch);
        return;
    }

    char word[MAX_INPUT_LENGTH];
    one_argument(argument, word);
    char text[PERF_TEXT_SIZE];
    if (*word == '\0') {
        show_now(text);
    } else if (is_abbrev(word, "days")) {
        show_days(text);
    } else {
        snprintf(text, sizeof(text), "Usage: perf\n\r       perf days\n\r");
    }
    send_to_char(text, ch);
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
void perf_set_proc_path_for_tests(const char* path)
{
    proc_path = path == nullptr ? PROC_PATH : path;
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
