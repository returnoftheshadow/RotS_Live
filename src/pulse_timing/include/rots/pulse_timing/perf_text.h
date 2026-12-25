#ifndef ROTS_PULSE_TIMING_PERF_TEXT_H
#define ROTS_PULSE_TIMING_PERF_TEXT_H

#include "rots/pulse_timing/perf_stats.h"
#include "rots/pulse_timing/script_place.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <ctime>

namespace rots::pulse_timing {

// Allocation-free formatters for pulse timing log lines, TSV history rows, and the perf screens.

// Buffer capacity guaranteed to hold any formatted output from the functions below.
inline constexpr std::size_t PERF_TEXT_SIZE = 4096;

// Snapshot of active player network latency metrics.
struct PerfNetwork {
    // False when platform round-trip metrics are unavailable; all other fields are then 0.
    bool available = false;
    // Number of players included in this network sample.
    int playing = 0;
    // Number of sampled players whose current latency is significantly above their baseline.
    int slowed = 0;
    // Median current round-trip time across sampled players, in milliseconds.
    int typical_ms = 0;
    // Highest current round-trip time across sampled players, in milliseconds.
    int worst_ms = 0;
    // Median baseline round-trip time across sampled players, in milliseconds.
    int usual_ms = 0;
    // Total TCP packet retransmissions observed since the reporting window began.
    std::uint32_t resent = 0;
};

// Player-count summary across a reporting window.
struct PerfPlayers {
    // Peak concurrent player count observed during the window.
    int most = 0;
    // Mean concurrent player count across the window.
    double average = 0.0;
};

// One timed run of a script or mob program.
struct PerfScriptRun {
    // Kind of script that ran, or PerfScriptKind::NONE when none did.
    PerfScriptKind kind = PerfScriptKind::NONE;
    // Script number (for SCRIPT) or mob number (for MOB_PROGRAM), or -1 for none.
    int number = -1;
    // Mob program number (for MOB_PROGRAM), or -1 for none.
    int program = -1;
    // Duration of the run in microseconds, or -1 when nothing was timed.
    std::int64_t took_us = -1;
};

// One thing the game did within a pulse: a zone reset, a delayed action, or a mob's script, program
// or command. Only numbers are kept, so whoever did it may be gone by the time it is reported.
struct PerfAction {
    // Step the action ran in.
    PerfStep step = PerfStep::OTHER;
    // Duration of the action in microseconds, or -1 when nothing was timed.
    std::int64_t took_us = -1;
    // Number of the zone that was reset, or -1 for none.
    int zone = -1;
    // Number of the mob that acted, or -1 for none.
    int mob = -1;
    // Number of the mob's special procedure, or -1 for none.
    int program = -1;
    // Slowest script or mob program the action ran.
    PerfScriptRun script { };
    // Name of the slowest command the action ran, or nullptr for none.
    const char* command = nullptr;
    // Duration of that command in microseconds, or -1 for none.
    std::int64_t command_us = -1;
};

// What the whole server did over a stretch of time, whichever program did it.
struct PerfServerUse {
    // Length of the stretch, in microseconds.
    std::int64_t elapsed_us = 0;
    // False when processor times cannot be read; cpu_percent and host_took_ms are then 0.
    bool cpu_known = false;
    // Share of all processor time in use by any program, as a percentage.
    double cpu_percent = 0.0;
    // Processor time the host took, summed over the processors, in milliseconds.
    std::int64_t host_took_ms = 0;
    // False when disk waits cannot be read; disk_wait_ms is then 0.
    bool disk_known = false;
    // Least time some program was waiting on the disk, in milliseconds. Linux averages it over the
    // processors, so it reads low while others are busy.
    std::int64_t disk_wait_ms = 0;
};

// A slow or hung pulse, as its log line tells it.
struct PerfPulseReport {
    // The pulse's timing measurements.
    PulseSample sample { };
    // Name of the slowest typed line's command, or nullptr when that line was not a command.
    const char* command = nullptr;
    // Duration of the slowest typed line in microseconds, or -1 when nobody typed.
    std::int64_t command_us = -1;
    // Slowest script the slowest typed line ran.
    PerfScriptRun command_script { };
    // Slowest single action of each step, indexed by PerfStep.
    std::array<PerfAction, PERF_STEP_COUNT> actions { };
    // What the server did around the pulse.
    PerfServerUse server { };
    // Number of players in the game.
    int playing = 0;
    // Suppressed count from LogLimiter: the slow pulses not logged before this one.
    std::uint32_t skipped = 0;
};

// Average and worst percentage over an hour; both are unknown while count is 0.
struct PerfPercent {
    // Number of readings taken.
    int count = 0;
    // Sum of the readings, used to compute the average.
    double sum = 0.0;
    // Highest reading.
    double worst = 0.0;
};

// What an hour's history row holds beside its pulses.
struct PerfHour {
    // Number of minutes that were timed.
    int minutes = 0;
    // Player counts across the hour.
    PerfPlayers players { };
    // Memory the game uses, in kilobytes, or 0 when unknown.
    long memory_kb = 0;
    // Player network latency across the hour.
    PerfNetwork network { };
    // Processor use of the whole server.
    PerfPercent server_cpu { };
    // Processor use of the game, as a share of one processor.
    PerfPercent game_cpu { };
    // False when host_took_ms was never read.
    bool host_known = false;
    // Processor time the host took from the server, in milliseconds.
    std::int64_t host_took_ms = 0;
    // False when disk_wait_ms was never read.
    bool disk_known = false;
    // Least time some program was waiting on the disk, in milliseconds.
    std::int64_t disk_wait_ms = 0;
    // Total duration of the game log's writes, in microseconds.
    std::int64_t log_us = 0;
    // Longest single write to the game log, in microseconds.
    std::int64_t log_worst_us = 0;
};

// What the perf command shows.
struct PerfScreen {
    // When the game booted.
    std::time_t since = 0;
    // When the program was built, or nullptr when unknown.
    const char* build = nullptr;
    // Commit the program was built from, or nullptr when unknown.
    const char* commit = nullptr;
    // Number of players in the game.
    int playing = 0;
    // Latest network reading.
    PerfNetwork network { };
    // Every pulse since boot, or nullptr for none.
    const PerfWindow* boot = nullptr;
    // Pulses of the last whole minute, or nullptr before the first one is over.
    const PerfWindow* minute = nullptr;
    // Longest pulse since boot with what it ran, or nullptr for none.
    const PerfPulseReport* worst = nullptr;
    // Total duration of the game log's writes in the last whole minute, in microseconds.
    std::int64_t log_us = 0;
    // Longest single write to the game log in that minute, in microseconds.
    std::int64_t log_worst_us = 0;
    // What the server did in that minute.
    PerfServerUse server { };
    // The game's share of one processor in that minute, as a percentage; negative when unknown.
    double game_cpu_percent = -1.0;
    // Memory the game uses now, in kilobytes, or 0 when unknown.
    long game_memory_kb = 0;
    // Memory all programs use now, in kilobytes, or 0 when unknown.
    long server_memory_used_kb = 0;
    // Memory the server has, in kilobytes, or 0 when unknown.
    long server_memory_total_kb = 0;
    // The server's load over the last minute; negative when unknown.
    double server_load = -1.0;
};

// Number of days the perf days screen shows.
inline constexpr int PERF_DAYS = 3;

// One figure's average and worst over a day.
struct PerfDayFigure {
    // False until a history row gives a value.
    bool known = false;
    // Sum of the values, each times its weight; a plain sum for a figure shown as a total.
    double sum = 0.0;
    // Sum of the weights. The average is unknown while it is 0.
    double weight = 0.0;
    // Highest value.
    double worst = 0.0;
};

// A day of history rows, added together. Times are in milliseconds.
struct PerfDay {
    // Any time within the day.
    std::time_t when = 0;
    // Number of players in the game.
    PerfDayFigure players { };
    // Processor use of the whole server, as a percentage.
    PerfDayFigure server_cpu { };
    // Processor use of the game, as a percentage of one processor.
    PerfDayFigure game_cpu { };
    // Memory the game uses, in kilobytes.
    PerfDayFigure memory_kb { };
    // Players' network round trips.
    PerfDayFigure network { };
    // Duration of a pulse.
    PerfDayFigure pulses { };
    // Duration of each step, indexed by PerfStep.
    std::array<PerfDayFigure, PERF_STEP_COUNT> steps { };
    // Writes to the game log: only the worst is kept, the longest single write.
    PerfDayFigure log_writes { };
    // Total number of slow pulses.
    PerfDayFigure slow { };
    // Total number of late wake-ups; the worst is the longest one.
    PerfDayFigure late { };
    // Total number of hangs; the worst is the longest one.
    PerfDayFigure hangs { };
    // Total processor time the host took.
    PerfDayFigure host_took { };
    // Total least time some program was waiting on the disk.
    PerfDayFigure disk_wait { };
};

// Execution location snapshot captured for a hang report.
struct PerfPlace {
    // Local wall-clock timestamp in seconds since 1970, or negative when unknown.
    std::int64_t local_time = 0;
    // Active pulse phase index corresponding to a PerfStep value.
    int step = 0;
    // Name of the active player command, or nullptr if none.
    const char* command = nullptr;
    // Active script or mob program location.
    RunningScript script { };
};

// Returns step's display name for logs, history files, and the perf screen, or "?" if invalid.
const char* perf_step_name(PerfStep step);

// Each bool-returning formatter below writes a NUL-terminated string into out_buffer[0..size) and
// returns false if out_buffer is null, size is 0, or the formatted text did not fit.

// Formats the log line for a slow pulse.
bool perf_slow_line(char* out_buffer, std::size_t size, const PerfPulseReport& report);

// Formats the log line for a pulse that exceeded PERF_HANG_US and subsequently finished.
bool perf_hang_line(char* out_buffer, std::size_t size, const PerfPulseReport& report);

// Formats the log line for a pulse that started late_us after it was due. skipped is the suppressed
// count from LogLimiter.
bool perf_late_line(char* out_buffer, std::size_t size, std::int64_t late_us, const PerfServerUse& server,
    int playing, std::uint32_t skipped);

// Formats the log line reporting that the timer's own log line took took_us to write.
bool perf_own_line(char* out_buffer, std::size_t size, std::int64_t took_us, const PerfServerUse& server,
    int playing);

// Formats the signal-handler-safe log line (including trailing newline) while the server is hung.
// Truncates safely to fit size bytes and returns the written length excluding NUL.
std::size_t perf_stuck_line(char* out_buffer, std::size_t size, const PerfPlace& place);

// Formats the log line reporting widespread player network slowdown.
bool perf_network_line(char* out_buffer, std::size_t size, const PerfNetwork& network);

// Formats the tab-separated column header line for the performance history file.
bool perf_history_header(char* out_buffer, std::size_t size);

// Formats one tab-separated summary row for the performance history file. build and commit may be
// nullptr when unknown.
bool perf_history_row(char* out_buffer, std::size_t size, std::time_t when, const char* build,
    const char* commit, const PerfWindow& window, const PerfHour& hour);

// Formats the immortal perf command screen (LEVEL_GOD).
bool perf_screen(char* out_buffer, std::size_t size, const PerfScreen& screen);

// Adds one history file row to out_day. header is the file's line that names the columns; a column
// it does not have, or that holds no number, is left out. Both texts are cut up in the process.
void perf_add_row_to_day(PerfDay& out_day, char* header, char* row);

// Formats the perf days screen: the oldest day first and today last.
bool perf_days_screen(char* out_buffer, std::size_t size, const std::array<PerfDay, PERF_DAYS>& days);

} // namespace rots::pulse_timing

#endif // ROTS_PULSE_TIMING_PERF_TEXT_H
