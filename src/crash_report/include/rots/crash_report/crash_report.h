#ifndef CRASH_REPORT_H
#define CRASH_REPORT_H

// Says where a program crashed. Each platform has a source file of its own
// (crash_report_posix.cpp, crash_report_windows.cpp), because standard C++17 cannot read the stack.

namespace crash_report {

// Loads what write() needs. Call it once before a crash can happen: loading allocates memory,
// which a program that crashed inside malloc() cannot do.
void prepare();

// Writes the signal and the calls that led to it to standard error. For signal handlers: it takes
// no lock and, after prepare(), allocates nothing.
void write(int signal_number);

} // namespace crash_report

#endif /* CRASH_REPORT_H */
