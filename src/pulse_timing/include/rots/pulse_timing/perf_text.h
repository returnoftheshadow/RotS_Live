#ifndef ROTS_PULSE_TIMING_PERF_TEXT_H
#define ROTS_PULSE_TIMING_PERF_TEXT_H

#include "rots/pulse_timing/perf_stats.h"
#include "rots/pulse_timing/script_place.h"

#include <cstddef>
#include <cstdint>
#include <ctime>

namespace rots::pulse_timing {

// Allocation-free formatters for pulse timing log lines, TSV history rows, and the perf screen.

// Buffer capacity guaranteed to hold any formatted output from the functions below.
inline constexpr size_t PERF_TEXT_SIZE = 4096;

// Snapshot of active player network latency metrics.
struct PerfNetwork {
    // False when platform round-trip metrics are unavailable; all other fields are then 0.
    bool available;
    // Number of players included in this network sample.
    int playing;
    // Number of sampled players whose current latency is significantly above their baseline.
    int slowed;
    // Median current round-trip time across sampled players, in milliseconds.
    int typical_ms;
    // Highest current round-trip time across sampled players, in milliseconds.
    int worst_ms;
    // Median baseline round-trip time across sampled players, in milliseconds.
    int usual_ms;
    // Total TCP packet retransmissions observed since the reporting window began.
    uint32_t resent;
};

// Player-count summary across a reporting window.
struct PerfPlayers {
    // Peak concurrent player count observed during the window.
    int most;
    // Mean concurrent player count across the window.
    double average;
};

// Execution location snapshot captured for a hang report.
struct PerfPlace {
    // Local wall-clock timestamp in seconds since 1970, or negative when unknown.
    int64_t local_time;
    // Active pulse phase index corresponding to a PerfStep value.
    int step;
    // Name of the active player command, or nullptr if none.
    const char* command;
    // Active script or mob program location.
    RunningScript script;
};

// Rate-limits log emission to at most one entry per configured monotonic microsecond interval.
class LogLimiter {
public:
    // Creates a limiter requiring at least gap_us microseconds between allowed entries.
    explicit LogLimiter(int64_t gap_us);

    // Returns true when an entry is permitted at monotonic timestamp now_us; on true, writes the
    // suppressed count since the last allowed entry into *out_skipped_before when non-null.
    bool allow(int64_t now_us, uint32_t* out_skipped_before);

private:
    // Minimum required spacing between allowed log entries, in microseconds.
    int64_t gap_us;
    // Monotonic timestamp of the most recent allowed entry, in microseconds.
    int64_t last_allowed_us = 0;
    // True once allow() has permitted at least one entry.
    bool any_allowed = false;
    // Number of entries rejected since the last allowed entry.
    uint32_t skipped = 0;
};

// Returns step's display name for logs, history files, and the perf screen, or "?" if invalid.
const char* perf_step_name(PerfStep step);

// Each bool-returning formatter below writes a NUL-terminated string into out_buffer[0..size) and
// returns false if out_buffer is null, size is 0, or the formatted text did not fit.

// Formats the log line for a slow pulse. command is the slowest command name (or nullptr when
// non-command input dominated); skipped is the suppressed count from LogLimiter.
bool perf_slow_line(char* out_buffer, size_t size, const PulseSample& sample, const char* command,
    int playing, uint32_t skipped);

// Formats the log line for a pulse that exceeded PERF_HANG_US and subsequently finished.
bool perf_hang_line(char* out_buffer, size_t size, const PulseSample& sample, const char* command,
    int playing);

// Formats the signal-handler-safe log line (including trailing newline) while the server is hung.
// Truncates safely to fit size bytes and returns the written length excluding NUL.
size_t perf_stuck_line(char* out_buffer, size_t size, const PerfPlace& place);

// Formats the log line reporting widespread player network slowdown.
bool perf_network_line(char* out_buffer, size_t size, const PerfNetwork& network);

// Formats the tab-separated column header line for the performance history file.
bool perf_history_header(char* out_buffer, size_t size);

// Formats one tab-separated summary row for the performance history file.
bool perf_history_row(char* out_buffer, size_t size, time_t when, const char* build, int minutes,
    const PerfWindow& window, const PerfPlayers& players, long memory_kb,
    const PerfNetwork& network);

// Formats the immortal perf command screen (LEVEL_GOD). memory_kb is 0 when unknown.
bool perf_screen(char* out_buffer, size_t size, time_t since, const char* build,
    const PerfWindow& window, int playing, long memory_kb, const PerfNetwork& network);

} // namespace rots::pulse_timing

#endif // ROTS_PULSE_TIMING_PERF_TEXT_H
