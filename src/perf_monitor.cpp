/* perf_monitor.cpp */

#include "perf_monitor.h"

#include "platdef.h"

#include <signal.h>
#include <unistd.h>

#include "game_boot_options.h"
#include "interpre.h"
#include "signal_requests.h"
#include "structs.h"
#include "utils.h"

#include <cerrno>
#include <chrono>
#include <csignal>

extern const char* command[];
extern struct descriptor_data* descriptor_list;

namespace {
constexpr int64_t US_PER_SECOND = 1000000;
constexpr int64_t NS_PER_US = 1000;
// At most one slow pulse is logged in this long.
constexpr int64_t SLOW_LINE_GAP_US = 10 * US_PER_SECOND;
constexpr unsigned int HANG_SECONDS = static_cast<unsigned int>(PERF_HANG_US / US_PER_SECOND);
static_assert(HANG_SECONDS == 5, "perf_stuck_line() says 5 seconds");

// Room for the line perf_stuck_alarm() writes.
constexpr size_t STUCK_LINE_SIZE = 256;

// Where the game is, for perf_stuck_alarm(): the only state it shares with the game loop. Each is
// one number, so the handler can never see half of one.
volatile std::sig_atomic_t place_watched = 0;
volatile std::sig_atomic_t place_last_step = -1;
volatile std::sig_atomic_t place_command = 0;
volatile std::sig_atomic_t place_script_kind = 0;
volatile std::sig_atomic_t place_script_number = 0;
volatile std::sig_atomic_t place_script_line = 0;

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

// Logs a pulse that hung and then finished. Each one is logged: they are too long to flood the log.
void log_hang()
{
    char line[PERF_TEXT_SIZE];
    perf_hang_line(line, sizeof(line), state.sample,
        perf_command_name(state.slowest_command_number), count_playing());
    log(line);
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
    log(line);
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

    place_last_step = -1;
    place_command = 0;
    place_watched = 1;
    alarm(HANG_SECONDS);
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
    place_last_step = index;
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

    state.since_boot.add(state.sample, active_clock->wall());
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
        place_command = command_number;
    }
}

//============================================================================
void perf_end_command()
{
    if (!state.command_open) {
        return;
    }

    state.command_open = false;
    place_command = 0;
    const int64_t took_us = active_clock->steady_us() - state.command_start_us;
    if (took_us > state.slowest_command_us) {
        state.slowest_command_us = took_us;
        state.slowest_command_number = state.command_number;
    }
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
    place.last_step = place_last_step;
    place.command = perf_command_name(place_command);
    place.kind = static_cast<PerfScriptKind>(static_cast<int>(place_script_kind));
    place.number = place_script_number;
    place.line = place_script_line;
    char line[STUCK_LINE_SIZE];
    const size_t length = perf_stuck_line(line, sizeof(line), place);
    // A line that cannot be written is lost; there is nothing more to do from here.
    const ssize_t written = write(STDERR_FILENO, line, length);
    (void)written;
    errno = saved_errno;
}

//============================================================================
const char* perf_command_name(int command_number)
{
    // The table ends with an entry that is a line break; its real length is not published.
    for (int i = 0; i < MAX_CMD_LIST && command[i][0] != '\n'; ++i) {
        if (i + 1 == command_number) {
            return command[i][0] == '\0' ? nullptr : command[i];
        }
    }
    return nullptr;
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
void perf_reset_for_tests()
{
    state = MonitorState();
    alarm(0);
    place_watched = 0;
}
