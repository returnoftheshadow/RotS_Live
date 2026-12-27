#ifndef SERVER_LOG_H
#define SERVER_LOG_H

// The game's two running logs: the server log, which goes to standard error, and last_cmds, the
// latest lines players typed. Each line is written before the call returns, until
// start_background_log() gives the writing to a thread of its own.

#include <string_view>

// Adds line, which ends in a newline, to the server log.
void write_server_log(std::string_view line);

// Adds line, which ends in a newline, to last_cmds.
void write_last_command(std::string_view line);

// Adds what and the reason in errno to the server log, worded as perror() does. perror() itself
// would wait for the disk while the background log is stalled.
void write_error_to_server_log(const char* what);

// Empties last_cmds.
void start_last_commands_over();

// Writes both logs on their own thread from now on, so that a slow disk does not stop the game.
// The exit of the program stops it again. Does nothing if it is already started.
void start_background_log();

// Waits for the waiting lines, up to a limit, and writes later lines at once again. Does nothing
// unless the background log is on.
void stop_background_log();

// Passes the time the background log spent writing to the performance timer, and logs how many
// lines were lost while too much was waiting. Call it once a pulse.
void report_background_log();

// True while the logs are written on their own thread. Safe in a signal handler.
[[nodiscard]] bool background_log_is_on();

// Gives the waiting lines up to 5 seconds to be written, then writes later lines at once. For the
// handlers of fatal signals only: the background log is not started again.
void finish_background_log_in_signal_handler();

#endif /* SERVER_LOG_H */
