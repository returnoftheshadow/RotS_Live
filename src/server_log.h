#ifndef SERVER_LOG_H
#define SERVER_LOG_H

// The game's two running logs: the server log, which goes to standard error, and last_cmds, the
// latest lines players typed. Each line is written before the call returns, until
// start_background_log() gives the writing to a thread of its own.

#include <chrono>
#include <string_view>

namespace log_writer {
class LogDestination;
}

// Told of every write to the server log, so that somebody can measure them. The log does not know
// who does.
class LogWriteTimer {
public:
    // Runs write_function(context) while measuring a write that the calling thread waits for.
    // Must be safe to call while an earlier call on the same thread is still running, including
    // from a signal handler.
    virtual void time_write(void (*write_function)(void*), void* context) = 0;

    // Called with the total time and longest single write the background log spent since the last call.
    virtual void add_background_writes(
        std::chrono::microseconds total_time, std::chrono::microseconds longest_write) = 0;

protected:
    // Not virtual: nobody deletes a timer through this class.
    ~LogWriteTimer() = default;
};

// How long a stopping server waits for a slow disk to take its last lines.
inline constexpr std::chrono::seconds STOP_LIMIT(60);

// Tells timer of the writes from now on, or nobody if it is null. The timer must outlive its use.
void set_log_write_timer(LogWriteTimer* timer);

// Adds line, which ends in a newline, to the server log.
void write_server_log(std::string_view line);

// Adds text, which may be null, prefixed with the current timestamp to the server log.
void write_timestamped_server_log(const char* text);

// Adds the numeric value of type, the current timestamp, and text (which may be null) to the
// server log.
void write_mudlog_to_server_log(char type, const char* text);

// Adds what and the reason in errno to the server log, worded as perror() does. perror() itself
// would wait for the disk while the background log is stalled.
void write_error_to_server_log(const char* what);

// Keeps the last run's last_cmds as crash_cmds and starts an empty one, in the working directory.
void open_last_commands();

// Adds line, which ends in a newline, to last_cmds. Does nothing before open_last_commands().
void write_last_command(std::string_view line);

// Empties last_cmds.
void start_last_commands_over();

// Writes both logs on their own thread from now on, so that a slow disk does not stop the game.
// Does nothing if it is already started. Call prepare_for_background_threads() (program_end.h)
// first: without it, a crash can hang and an exit() loses the last lines.
void start_background_log();

// As above, with the logs going to these destinations, which are never destroyed.
void start_background_log(log_writer::LogDestination& server_log, log_writer::LogDestination& last_commands);

// Waits up to limit for the waiting lines and stops the thread; later lines are written at once.
// Returns false if the thread still runs, because the disk took too long or a crash handler gave
// up on it. True when it was never started.
[[nodiscard]] bool stop_background_log(std::chrono::milliseconds limit = STOP_LIMIT);

// Passes what the background log wrote to the timer, and logs how many lines were lost while too
// much was waiting. Call it once a pulse.
void report_background_log();

// Gives the waiting lines up to limit to be written, then writes later lines at once. For the
// handlers of fatal signals only: the background log is not started again.
void finish_background_log_in_signal_handler(std::chrono::milliseconds limit);

#endif /* SERVER_LOG_H */
