#ifndef PERF_MONITOR_H
#define PERF_MONITOR_H

#include "interpre.h"
#include "rots/net/rots_net.h"
#include "rots/pulse_timing/perf_stats.h"
#include "rots/pulse_timing/perf_text.h"
#include "rots/pulse_timing/script_place.h"

#include <chrono>
#include <cstdint>
#include <ctime>

class LogWriteTimer;

using rots::pulse_timing::PerfNetwork;
using rots::pulse_timing::PerfScriptKind;
using rots::pulse_timing::PerfServerUse;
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

// Says when the pulse about to begin was due, so that a freeze while the game slept is seen: counts
// the pulse, and logs it, if it is starting late. Call it just before perf_begin_pulse().
void perf_note_wake(std::chrono::steady_clock::time_point due);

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
    // The command running when this one started; 0 for none.
    int outer_command;
    // When the command started; -1 when it is not timed.
    int64_t started_us;
    // True when the command is an action of its own, which ends with it.
    bool owns_action;
};

// Times one action, a zone reset or a mob's turn or delayed action, for as long as it lives, so
// that a slow pulse can name the slowest. Within an action the scopes above and below only add
// the script or command it ran; outside one they are actions themselves. Only the numbers are
// kept, so the mob may be freed meanwhile.
class PerfActionScope {
public:
    // The action's zone or mob; program is the mob's special procedure, if it has a number.
    static PerfActionScope for_zone(int zone_number);
    static PerfActionScope for_mob(int mob_number, int program_number = -1);
    ~PerfActionScope();
    PerfActionScope(const PerfActionScope&) = delete;
    PerfActionScope& operator=(const PerfActionScope&) = delete;

private:
    PerfActionScope(int zone_number, int mob_number, int program_number);
    // False inside another action, which this one is then part of.
    bool owns_action;
};

// Times one write to the game log, for as long as it lives.
class PerfLogWriteScope {
public:
    PerfLogWriteScope();
    ~PerfLogWriteScope();
    PerfLogWriteScope(const PerfLogWriteScope&) = delete;
    PerfLogWriteScope& operator=(const PerfLogWriteScope&) = delete;

private:
    // When the write started; -1 when it is not timed.
    int64_t started_us;
};

// Counts writes to the game log made on another thread since the last call: their total time and the
// longest one. No pulse waited for them, so none is charged with them.
void perf_add_background_log_writes(int64_t total_us, int64_t longest_us);

// Counts the server log's writes in the two ways above. For set_log_write_timer() (server_log.h).
LogWriteTimer& perf_log_write_timer();

// Says, for as long as it lives, that a script or mob program is running, so that a hang can name
// it, and times the outermost one, so that a slow pulse can too. Scopes nest: the end of one gives
// the outer one's place back. Only numbers are kept, so the mob, object or script may be freed
// meanwhile. The place itself is the library's PerfScriptScope, which times nothing.
class PerfTimedScriptScope {
public:
    PerfTimedScriptScope(PerfScriptKind kind, int number);
    ~PerfTimedScriptScope();
    PerfTimedScriptScope(const PerfTimedScriptScope&) = delete;
    PerfTimedScriptScope& operator=(const PerfTimedScriptScope&) = delete;

    // The script line, or the mob's program number, being run now.
    void at_line(int line);

private:
    // True for the outermost script of a pulse being timed; the others belong to its time.
    bool is_timed;
    // True when the script is an action of its own, which ends with it.
    bool owns_action;
    // When the script started; -1 when it is not timed.
    int64_t started_us;
    // Tells the hang alarm what is running. Declared last, so that the outer place is read first.
    rots::pulse_timing::PerfScriptScope place;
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

// The server's own counters, since it was started.
struct PerfServerCounters {
    // False when the processor times cannot be read.
    bool cpu_known = false;
    // Processor time in clock ticks, summed over the processors: in use by any program, taken by
    // the host, and altogether.
    uint64_t busy_ticks = 0;
    uint64_t host_ticks = 0;
    uint64_t total_ticks = 0;
    // False when disk waits cannot be read.
    bool disk_known = false;
    // The least time some program was waiting on the disk.
    uint64_t disk_wait_us = 0;
};
// Reads the counters; what cannot be read is marked unknown.
PerfServerCounters perf_read_server_counters();
// What the server did between two readings elapsed_us apart. A counter that is unknown in either,
// or went back, is unknown.
PerfServerUse perf_server_use(const PerfServerCounters& before, const PerfServerCounters& after,
    int64_t elapsed_us);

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
void perf_set_proc_path_for_tests(const char* path);
void perf_set_clock_for_tests(const PerfClock* clock);
void perf_set_quality_reader_for_tests(bool (*reader)(SocketType, rots_net::ConnectionQuality*));
void perf_reset_for_tests();

#endif /* PERF_MONITOR_H */
