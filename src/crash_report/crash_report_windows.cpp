// The crash report for Windows. It gives addresses only: naming the calls allocates memory.

#include "rots/crash_report/crash_report.h"
#include "crash_text.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <array>
#include <cstdint>
#include <io.h>

namespace crash_report {
namespace {

    constexpr int STANDARD_ERROR = 2;
    // How many calls a report names, this file's own included.
    constexpr DWORD MAX_FRAMES = 11;

    void write_text(const CrashText& text)
    {
        const int written = _write(STANDARD_ERROR, text.view().data(), static_cast<unsigned int>(text.view().size()));
        static_cast<void>(written); // There is nowhere left to report a failure.
    }

} // namespace

//============================================================================
void prepare()
{
    std::array<void*, 1> frame { };
    CaptureStackBackTrace(0, static_cast<DWORD>(frame.size()), frame.data(), nullptr);
}

//============================================================================
void write(int signal_number)
{
    std::array<void*, MAX_FRAMES> frames { };
    const USHORT frame_count = CaptureStackBackTrace(0, MAX_FRAMES, frames.data(), nullptr);

    CrashText heading;
    write_text(heading.add("Error: signal ").add_number(static_cast<std::uintptr_t>(signal_number), 10).add(":\n"));
    for (USHORT frame_index = 0; frame_index < frame_count; ++frame_index) {
        CrashText line;
        write_text(line.add("[0x").add_number(reinterpret_cast<std::uintptr_t>(frames[frame_index]), 16).add("]\n"));
    }
}

} // namespace crash_report
