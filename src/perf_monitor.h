/* perf_monitor.h */

#ifndef PERF_MONITOR_H
#define PERF_MONITOR_H

#include "perf_stats.h"
#include "perf_text.h"

#include <cstdint>
#include <ctime>

// The performance timer: times each game-loop pulse by step and logs the slow ones. The
// perf_timer game option switches it on and off at once.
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

// Says, for as long as it lives, that a script or mob program is running, so that a hang can name
// it. Scopes nest: the end of one gives the outer one's place back. Only numbers are kept, so the
// mob, object or script may be freed meanwhile.
class PerfScriptScope {
public:
    PerfScriptScope(PerfScriptKind kind, int number);
    ~PerfScriptScope();
    PerfScriptScope(const PerfScriptScope&) = delete;
    PerfScriptScope& operator=(const PerfScriptScope&) = delete;

    // The script line, or the mob's program number, being run now.
    void at_line(int line);

private:
    int outer_kind;
    int outer_number;
    int outer_line;
};

// The SIGALRM handler. A pulse sets the alarm when it starts and cancels it when it ends, so it
// goes off only when the game is stuck. It only reads numbers and writes one line.
void perf_stuck_alarm(int signal_number);

// The name of the command with this number, or null when there is none.
const char* perf_command_name(int command_number);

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

// Test helpers: replace the clock (null restores the real one), and forget everything timed.
void perf_set_clock_for_tests(const PerfClock* clock);
void perf_reset_for_tests();

#endif /* PERF_MONITOR_H */
