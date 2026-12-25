#ifndef ROTS_PULSE_TIMING_SCRIPT_PLACE_H
#define ROTS_PULSE_TIMING_SCRIPT_PLACE_H

namespace rots::pulse_timing {

// Kinds of executable script context tracked for hang diagnostics.
enum class PerfScriptKind {
    NONE,
    SCRIPT,
    MOB_PROGRAM
};

// Identifies the currently executing script or mob program by numeric IDs.
struct RunningScript {
    // Active script kind, or PerfScriptKind::NONE when idle.
    PerfScriptKind kind = PerfScriptKind::NONE;
    // Script number (for SCRIPT) or mob number (for MOB_PROGRAM).
    int number = 0;
    // Current script line (for SCRIPT) or mob program number (for MOB_PROGRAM).
    int line = 0;
};

// Returns the currently active script location, or PerfScriptKind::NONE when idle. Safe to call
// from any thread or signal handler; concurrent transitions may mix fields across adjacent scopes.
RunningScript running_script();

// Scoped guard that publishes an active script or mob program for hang diagnostics and restores
// the enclosing scope on destruction. Stores numeric IDs only and must be used on the game loop.
class PerfScriptScope {
public:
    // Publishes kind and number as the active script location and saves the previous one.
    PerfScriptScope(PerfScriptKind kind, int number);
    // Restores the script location that was active before this scope began.
    ~PerfScriptScope();
    PerfScriptScope(const PerfScriptScope&) = delete;
    PerfScriptScope& operator=(const PerfScriptScope&) = delete;

    // Updates the current script line or mob program number for this active scope.
    void at_line(int line);

private:
    // Script location active when this scope began, restored on destruction.
    RunningScript outer;
};

} // namespace rots::pulse_timing

#endif // ROTS_PULSE_TIMING_SCRIPT_PLACE_H
