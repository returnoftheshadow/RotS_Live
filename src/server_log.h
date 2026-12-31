#ifndef SERVER_LOG_H
#define SERVER_LOG_H

// The game's two running logs: the server log, which goes to standard error, and last_cmds, the
// latest lines players typed. Each line is written before the call returns, until
// start_background_log() gives the writing to a thread of its own.

#include "rots/log_writer/log_destination.h"

#include <chrono>
#include <string_view>

// How long a stopping server waits for a slow disk to take its last lines.
inline constexpr std::chrono::seconds STOP_LIMIT(60);

// Adds line, which ends in a newline, to the server log.
void write_server_log(std::string_view line);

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
// Does nothing if it is already started.
void start_background_log();

// As above, with the logs going to these destinations, which are never destroyed.
void start_background_log(log_writer::LogDestination& server_log, log_writer::LogDestination& last_commands);

// Waits up to limit for the waiting lines and stops the thread; later lines are written at once.
// Returns false if the thread still runs, because the disk took too long or a crash handler gave
// up on it. True when it was never started.
[[nodiscard]] bool stop_background_log(std::chrono::milliseconds limit = STOP_LIMIT);

// Ends the program with exit_status once the logs are written, or after limit without them. Linux
// may still keep the program until a stalled disk answers.
[[noreturn]] void end_program(int exit_status, std::chrono::milliseconds limit = STOP_LIMIT);

// Passes the time the background log spent writing to the performance timer, and logs how many
// lines were lost while too much was waiting. Call it once a pulse.
void report_background_log();

// True from the start of the background log until its thread has ended. Safe in a signal handler.
[[nodiscard]] bool background_log_thread_runs();

// Ends the program with a failure in about limit, however stuck its crash handler is, though Linux
// may keep it until a stalled disk answers. For signal handlers, and only while the background
// log's thread runs.
void limit_crash_time(std::chrono::seconds limit);

// Gives the waiting lines up to 5 seconds to be written, then writes later lines at once. For the
// handlers of fatal signals only: the background log is not started again.
void finish_background_log_in_signal_handler();

#endif /* SERVER_LOG_H */
