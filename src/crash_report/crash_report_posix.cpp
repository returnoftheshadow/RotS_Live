// The crash report for Linux and macOS.

#include "rots/crash_report/crash_report.h"
#include "crash_text.h"

#include <array>
#include <cstdint>
#include <execinfo.h>
#include <unistd.h>

namespace crash_report {
namespace {

    // How many calls a report names, this file's own included.
    constexpr int MAX_FRAMES = 11;

} // namespace

//============================================================================
void prepare()
{
    // The first call loads the library that reads the stack.
    std::array<void*, 1> frame { };
    backtrace(frame.data(), static_cast<int>(frame.size()));
}

//============================================================================
void write(int signal_number)
{
    std::array<void*, MAX_FRAMES> frames { };
    const int frame_count = backtrace(frames.data(), MAX_FRAMES);

    CrashText heading;
    heading.add("Error: signal ").add_number(static_cast<std::uintptr_t>(signal_number), 10).add(":\n");
    const ssize_t written = ::write(STDERR_FILENO, heading.view().data(), heading.view().size());
    static_cast<void>(written); // There is nowhere left to report a failure.
    backtrace_symbols_fd(frames.data(), frame_count, STDERR_FILENO);
}

} // namespace crash_report
