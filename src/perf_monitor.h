#ifndef PERF_MONITOR_H
#define PERF_MONITOR_H

#include "interpre.h"
#include "rots/net/rots_net.h"
#include "rots/pulse_timing/perf_stats.h"
#include "rots/pulse_timing/perf_text.h"

#include <cstdint>
#include <ctime>

using rots::pulse_timing::PerfNetwork;
using rots::pulse_timing::PerfStep;
using rots::pulse_timing::PerfWindow;

// The performance timer: times each game-loop pulse by step and logs the slow ones. The
// perf_timer game option switches it on and off at once. Its log lines go to the game log and, with
// their date, to lib/perf_log, which the game never deletes.
//
// A pulse that takes 5 seconds or more is a hang. It is logged and counted on its own, and left
// out of every average. While the game is still stuck, an alarm writes one line saying where, so
// a hang that never ends is identified too.
//
// The timer must never be able to crash the game, so it keeps no pointer to a character, object
// or connection, allocates nothing, and treats every failure as a reading to skip. Except for
// perf_stuck_alarm(), call it from the game loop only, never from a signal handler.

// Starts timing a pulse. Call it when the sleep before the pulse ends. Does nothing, for the
// whole pulse, while the timer is switched off.
void perf_begin_pulse();

// Says which step is starting, so that a hang can name it. It times nothing.
void perf_enter_step(PerfStep step);

// Charges the time since the last boundary (the pulse's start or the previous call) to step.
// Ignored when no pulse is being timed, or for a value that is no step.
void perf_end_step(PerfStep step);

// Finishes the pulse: counts it, and logs it if it was slow.
void perf_end_pulse();

// Times one typed line. Between these two calls the first perf_note_command() names the command
// the line ran, so a command that runs others (force, order) keeps its own name. A line that is
// not a command (shaping, editor text, a login answer) is never noted, so never named.
void perf_begin_command();
void perf_note_command(int command_number);
void perf_end_command();

// Says, for as long as it lives, that a command is running: one a player typed, a delayed one, or
// one a mob's program gives. Scopes nest: the end of one gives the outer one's command back.
class PerfCommandScope {
public:
    explicit PerfCommandScope(int command_number);
    ~PerfCommandScope();
    PerfCommandScope(const PerfCommandScope&) = delete;
    PerfCommandScope& operator=(const PerfCommandScope&) = delete;

private:
    int outer_command;
};

// The SIGALRM handler. A pulse sets the alarm when it starts and cancels it when it ends, so it
// goes off only when the game is stuck. It only reads numbers and writes one
// line, to the game log and to lib/perf_log.
void perf_stuck_alarm(int signal_number);

// The name of the command with this number, or null when there is none.
const char* perf_command_name(int command_number);

// Writes the part hour to the history file, the first time it is called. Call it when the server
// stops, after the players are saved.
void perf_finish();

// When the running program was built, such as "Dec 12 21:40"; "unknown" if it cannot be read.
const char* perf_build_text();
// The memory the server uses now, in kilobytes; 0 if it cannot be read.
long perf_memory_kb();

// One player's connection at one reading.
struct PlayerReading {
    int now_ms;
    // Their usual round trip before this reading, and how many readings it comes from.
    int usual_ms;
    int readings;
};
// Sums up a reading of count players.
PerfNetwork perf_judge_network(const PlayerReading* readings, int count);
// True when enough players are well above their usual time together to blame the network.
bool perf_network_is_slow(const PerfNetwork& network);
// The latest reading, taken once a minute.
const PerfNetwork& perf_network_now();

// The perf command (LEVEL_GOD and up): shows the numbers since boot.
ACMD(do_perf);

// Every pulse timed since boot.
const PerfWindow& perf_since_boot();

// Where the timer reads the time.
struct PerfClock {
    // Microseconds on a clock that never goes back.
    int64_t (*steady_us)();
    // Microseconds of processor time the server has used; -1 when the system cannot say.
    int64_t (*cpu_us)();
    // The calendar time.
    time_t (*wall)();
};

// Test helpers: replace the clock, the connection reader or a file's path (null restores the real
// one), and forget everything timed. A path must outlive its use.
void perf_set_history_path_for_tests(const char* path);
void perf_set_log_path_for_tests(const char* path);
void perf_set_clock_for_tests(const PerfClock* clock);
void perf_set_quality_reader_for_tests(bool (*reader)(SocketType, rots_net::ConnectionQuality*));
void perf_reset_for_tests();

#endif /* PERF_MONITOR_H */
