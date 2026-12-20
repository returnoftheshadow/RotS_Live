/* perf_text.h */

#ifndef PERF_TEXT_H
#define PERF_TEXT_H

#include "perf_stats.h"

#include <cstddef>
#include <cstdint>
#include <ctime>

// The text the performance timer writes: its log lines, its history file and the perf screen.
// Like the counters, it knows nothing about the game and never allocates.

// Room for the longest text below.
constexpr size_t PERF_TEXT_SIZE = 4096;

// The players' connections at one reading.
struct PerfNetwork {
    // False when round-trip times cannot be read here; the rest is then 0.
    bool available;
    // Players read, and how many were well above their own usual time.
    int playing;
    int slowed;
    // The middle and the worst round trip now, and the middle of the players' usual ones.
    int typical_ms;
    int worst_ms;
    int usual_ms;
    // Packets sent again since the window the reading is shown for began.
    uint32_t resent;
};

// How many players were playing during a window.
struct PerfPlayers {
    int most;
    double average;
};

// The two kinds of program a mob, object or room can run.
enum class PerfScriptKind { None,
    Script,
    MobProgram };

// Where the game is in its work, for the report of a hang.
struct PerfPlace {
    // Seconds since midnight, local time; any value outside a day when unknown.
    int second_of_day;
    // The step being run, as a PerfStep's number.
    int step;
    // The command being run, or null.
    const char* command;
    // The script being run: its number and line, or the mob's number and its program's.
    PerfScriptKind kind;
    int number;
    int line;
};

// Lets one line through per gap, so a bad stretch cannot flood the log. Times are from a clock
// that never goes back, so setting the system clock does not affect it.
class LogLimiter {
public:
    explicit LogLimiter(int64_t gap_us);

    // True when a line may be written at now_us. Then *skipped_before, unless null, receives how
    // many were refused since the last one allowed.
    bool allow(int64_t now_us, uint32_t* skipped_before);

private:
    int64_t gap_us;
    int64_t last_allowed_us = 0;
    bool any_allowed = false;
    uint32_t skipped = 0;
};

// The step's name in logs, the history file and the screen; "?" for a value that is no step.
const char* perf_step_name(PerfStep step);

// Each function below writes its text to out, which holds size bytes, always ending it with a
// NUL. Each returns false when the text did not fit, or when out is null or size is 0.

// The log line for a slow pulse. command is the slowest command's name, or null when the typed
// line was not a command; skipped is how many slow pulses went unlogged before this one.
bool perf_slow_line(char* out, size_t size, const PulseSample& sample, const char* command,
    int playing, uint32_t skipped);

// The log line for a pulse that hung and then finished.
bool perf_hang_line(char* out, size_t size, const PulseSample& sample, const char* command,
    int playing);

// The line written while the game is still stuck, line break included. Returns its length; text
// that does not fit is cut. Safe to call from a signal handler: it calls no library function.
size_t perf_stuck_line(char* out, size_t size, const PerfPlace& place);

// The log line for many players' connections slowing down together.
bool perf_network_line(char* out, size_t size, const PerfNetwork& network);

// The history file's first line, and one window's line. Columns are separated by tabs.
bool perf_history_header(char* out, size_t size);
bool perf_history_row(char* out, size_t size, time_t when, const char* build, int minutes,
    const PerfWindow& window, const PerfPlayers& players, long memory_kb,
    const PerfNetwork& network);

// The perf command's screen. memory_kb is 0 when unknown.
bool perf_screen(char* out, size_t size, time_t since, const char* build,
    const PerfWindow& window, int playing, long memory_kb, const PerfNetwork& network);

#endif /* PERF_TEXT_H */
