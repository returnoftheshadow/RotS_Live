#include "rots/pulse_timing/script_place.h"

#include <atomic>

namespace rots::pulse_timing {

namespace {
// The only state here a signal handler reads. Each is one lock-free atomic number, so the handler
// can never see half of one, even when it runs on another thread, as it can under the
// integration harness.
static_assert(std::atomic<int>::is_always_lock_free, "a signal handler needs a lock-free int");
std::atomic<int> place_kind(static_cast<int>(PerfScriptKind::None));
std::atomic<int> place_number(0);
std::atomic<int> place_line(0);

void set_place(const RunningScript& script)
{
    place_kind = static_cast<int>(script.kind);
    place_number = script.number;
    place_line = script.line;
}
} // namespace

//============================================================================
RunningScript running_script()
{
    return { static_cast<PerfScriptKind>(place_kind.load()), place_number, place_line };
}

//============================================================================
PerfScriptScope::PerfScriptScope(PerfScriptKind kind, int number)
    : outer(running_script())
{
    set_place({ kind, number, 0 });
}

//============================================================================
PerfScriptScope::~PerfScriptScope()
{
    set_place(outer);
}

//============================================================================
void PerfScriptScope::at_line(int line)
{
    place_line = line;
}

} // namespace rots::pulse_timing
