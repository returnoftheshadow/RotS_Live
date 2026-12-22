#ifndef ROTS_PULSE_TIMING_SCRIPT_PLACE_H
#define ROTS_PULSE_TIMING_SCRIPT_PLACE_H

namespace rots::pulse_timing {

// The two kinds of program a mob, object or room can run.
enum class PerfScriptKind { None,
    Script,
    MobProgram };

// The script or mob program the game is running.
struct RunningScript {
    PerfScriptKind kind;
    // The script's number, or the mob's.
    int number;
    // The script's line, or the number of the mob's program.
    int line;
};

// What is running now; None when nothing is. Safe to call from a signal handler, on any thread.
// Called while the place is changing, it can give one script's kind with another's number or line.
RunningScript running_script();

// Says, for as long as it lives, that a script or mob program is running, so that a hang can name
// it. Scopes nest: the end of one gives the outer one's place back. Only numbers are kept, so the
// mob, object or script may be freed meanwhile. Create it on the game loop only.
class PerfScriptScope {
public:
    PerfScriptScope(PerfScriptKind kind, int number);
    ~PerfScriptScope();
    PerfScriptScope(const PerfScriptScope&) = delete;
    PerfScriptScope& operator=(const PerfScriptScope&) = delete;

    // The script line, or the mob's program number, being run now.
    void at_line(int line);

private:
    // What was running when this scope began.
    RunningScript outer;
};

} // namespace rots::pulse_timing

#endif // ROTS_PULSE_TIMING_SCRIPT_PLACE_H
