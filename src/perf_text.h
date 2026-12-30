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

// One run of a script or mob program, with its own time.
struct PerfScriptRun {
    PerfScriptKind kind = PerfScriptKind::None;
    // The script's number, or the mob's and its program's.
    int number = -1;
    int program = -1;
    int64_t took_us = -1;
};

// One thing the game did within a pulse: a zone reset, a delayed action, or a mob's script, program
// or command. Only numbers are kept, so whoever did it may be gone by the time it is reported.
struct PerfAction {
    // The step it ran in, and how long it took; -1 when nothing was timed.
    PerfStep step = PerfStep::Other;
    int64_t took_us = -1;
    // The zone's, the mob's and its special procedure's number; -1 for none.
    int zone = -1;
    int mob = -1;
    int program = -1;
    // The slowest script or mob program it ran.
    PerfScriptRun script;
    // The slowest command it ran, or null for none, with that command's own time.
    const char* command = nullptr;
    int64_t command_us = -1;
};

// What the whole server did over a stretch of time, whichever program did it.
struct PerfServerUse {
    // How long the stretch was, in microseconds.
    int64_t elapsed_us = 0;
    // False when the processor times cannot be read; the next two are then 0. The time the host
    // took is summed over the processors.
    bool cpu_known = false;
    double cpu_percent = 0;
    int64_t host_took_ms = 0;
    // False when disk waits cannot be read. The least time some program was waiting on the disk:
    // Linux averages it over the processors, so it reads low while others are busy.
    bool disk_known = false;
    int64_t disk_wait_ms = 0;
};

// A slow or hung pulse, as its log line tells it.
struct PerfPulseReport {
    PulseSample sample = {};
    // The slowest typed line: its command's name, or null when it was not a command, its time, or
    // -1 when nobody typed, and the slowest script it ran.
    const char* command = nullptr;
    int64_t command_us = -1;
    PerfScriptRun command_script;
    // The slowest single action of each step.
    PerfAction actions[PERF_STEP_COUNT];
    PerfServerUse server;
    int playing = 0;
    // How many slow pulses went unlogged before this one.
    uint32_t skipped = 0;
};

// An average and a worst over an hour; both unknown until something is counted.
struct PerfPercent {
    int count = 0;
    double sum = 0;
    double worst = 0;
};

// What an hour's history row holds beside its pulses.
struct PerfHour {
    int minutes = 0;
    PerfPlayers players = {};
    long memory_kb = 0;
    PerfNetwork network = {};
    PerfPercent server_cpu;
    PerfPercent game_cpu;
    // Totals for the whole server; false when they were never read.
    bool host_known = false;
    int64_t host_took_ms = 0;
    bool disk_known = false;
    int64_t disk_wait_ms = 0;
    // Writing to the game log: the total and the longest write.
    int64_t log_us = 0;
    int64_t log_worst_us = 0;
};

// What the perf command shows.
struct PerfScreen {
    time_t since = 0;
    // When the program was built, and from which commit; null when unknown.
    const char* build = nullptr;
    const char* commit = nullptr;
    int playing = 0;
    PerfNetwork network = {};
    // Every pulse since boot, and those of the last whole minute; null for none.
    const PerfWindow* boot = nullptr;
    const PerfWindow* minute = nullptr;
    // The longest pulse since boot, with what it ran; null for none.
    const PerfPulseReport* worst = nullptr;
    // Writing to the game log in that minute: the total and the longest write.
    int64_t log_us = 0;
    int64_t log_worst_us = 0;
    // What the server did in that minute, and the game's share of one processor; negative when
    // unknown.
    PerfServerUse server;
    double game_cpu_percent = -1;
    // Memory now; 0 when unknown. The server's load over the last minute; negative when unknown.
    long game_memory_kb = 0;
    long server_memory_used_kb = 0;
    long server_memory_total_kb = 0;
    double server_load = -1;
};

// How many days perf days shows.
constexpr int PERF_DAYS = 3;

// One figure's average and worst over a day. The average is unknown while weight is 0.
struct PerfDayFigure {
    bool known = false;
    double sum = 0;
    double weight = 0;
    double worst = 0;
};

// A day of history rows, added together. Times are milliseconds.
struct PerfDay {
    // Any time within the day.
    time_t when = 0;
    PerfDayFigure players;
    PerfDayFigure server_cpu;
    PerfDayFigure game_cpu;
    PerfDayFigure memory_kb;
    PerfDayFigure network;
    PerfDayFigure pulses;
    PerfDayFigure steps[PERF_STEP_COUNT];
    // The game log's writes: only the worst is kept, the longest single write.
    PerfDayFigure log_writes;
    // Totals, kept in sum. The worst is the longest late wake-up and the longest hang.
    PerfDayFigure slow;
    PerfDayFigure late;
    PerfDayFigure hangs;
    PerfDayFigure host_took;
    PerfDayFigure disk_wait;
};

// Where the game is in its work, for the report of a hang.
struct PerfPlace {
    // Seconds since 1970, moved to local time; negative when unknown.
    int64_t local_time;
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
    // many were refused since the last one allowed. length_us is how long the pause the line tells
    // of was: one at least twice as long as the last allowed need not wait for the gap, so that a
    // short pause cannot hide a long one. 0 always waits.
    bool allow(int64_t now_us, uint32_t* skipped_before, int64_t length_us = 0);

private:
    int64_t gap_us;
    int64_t last_allowed_us = 0;
    int64_t last_length_us = 0;
    bool any_allowed = false;
    uint32_t skipped = 0;
};

// The step's name in logs, the history file and the screen; "?" for a value that is no step.
const char* perf_step_name(PerfStep step);

// Each function below writes its text to out, which holds size bytes, always ending it with a
// NUL. Each returns false when the text did not fit, or when out is null or size is 0.

// The log line for a slow pulse.
bool perf_slow_line(char* out, size_t size, const PerfPulseReport& report);

// The log line for a pulse that hung and then finished.
bool perf_hang_line(char* out, size_t size, const PerfPulseReport& report);

// The log line for a pulse that started late_us after it was due. skipped is how many late ones
// went unlogged before it.
bool perf_late_line(char* out, size_t size, int64_t late_us, const PerfServerUse& server,
    int playing, uint32_t skipped);

// The log line for the timer's own log line having taken took_us to write.
bool perf_own_line(char* out, size_t size, int64_t took_us, const PerfServerUse& server, int playing);

// The line written while the game is still stuck, line break included. Returns its length; text
// that does not fit is cut. Safe to call from a signal handler: it calls no library function.
size_t perf_stuck_line(char* out, size_t size, const PerfPlace& place);

// The log line for many players' connections slowing down together.
bool perf_network_line(char* out, size_t size, const PerfNetwork& network);

// The history file's first line, and one window's line. Columns are separated by tabs.
bool perf_history_header(char* out, size_t size);
bool perf_history_row(char* out, size_t size, time_t when, const char* build,
    const char* commit, const PerfWindow& window, const PerfHour& hour);

// The perf command's screen.
bool perf_screen(char* out, size_t size, const PerfScreen& screen);

// Adds a history file's row to the day. header is that file's first line; a column it does not
// have, or that holds no number, is left out. Both texts are cut up in the process.
void perf_add_row_to_day(PerfDay& day, char* header, char* row);

// The perf days screen: PERF_DAYS days, the oldest first and today last.
bool perf_days_screen(char* out, size_t size, const PerfDay (&days)[PERF_DAYS]);

#endif /* PERF_TEXT_H */
