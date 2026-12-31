#ifndef PROGRAM_END_H
#define PROGRAM_END_H

// Decides how the server program ends, on purpose or in a crash, and how long that may take. The
// two differ once a second thread runs: malloc() then takes a lock, so a crash inside it would hang
// in exit(), and a thread that waits for a stalled disk would keep the program alive.

#include <chrono>

// What the handler of a fatal signal still does before the program ends.
enum class CrashWork {
    REPORT, // Says where the program stopped.
    SAVE_PLAYERS // Writes every player and their gear.
};

// Makes ending the program safe with more than one thread. Call it before any thread starts,
// and start none if it returns false. Does nothing the second time.
[[nodiscard]] bool prepare_for_background_threads();

// Same as end_program(exit_status, STOP_LIMIT), using STOP_LIMIT from server_log.h.
[[noreturn]] void end_program(int exit_status);

// Ends the program with exit_status once the logs are written, or after limit without them.
// Linux may still keep the program until a stalled disk answers.
[[noreturn]] void end_program(int exit_status, std::chrono::milliseconds limit);

// The first thing the handler of a fatal signal does. Limits how long work may take, however stuck
// it gets, and gives the waiting log lines a few seconds to be written. The limit needs
// prepare_for_background_threads().
void begin_crash(CrashWork work);

// The last thing the handler of a fatal signal does: ends the program with exit_status.
[[noreturn]] void end_crashed_program(int exit_status);

#endif /* PROGRAM_END_H */
