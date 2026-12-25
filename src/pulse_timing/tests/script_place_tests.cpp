#include "rots/pulse_timing/script_place.h"

#include <gtest/gtest.h>

using namespace rots::pulse_timing;

namespace {
// Fails unless kind, number and line are what is running now.
void expect_running(PerfScriptKind kind, int number, int line)
{
    const RunningScript script = running_script();
    EXPECT_EQ(static_cast<int>(script.kind), static_cast<int>(kind));
    EXPECT_EQ(script.number, number);
    EXPECT_EQ(script.line, line);
}
} // namespace

TEST(PerfScriptScope, NothingRunsOutsideAScope)
{
    expect_running(PerfScriptKind::NONE, 0, 0);
}

TEST(PerfScriptScope, NamesTheScriptAndItsLatestLine)
{
    PerfScriptScope script(PerfScriptKind::SCRIPT, 2709);
    expect_running(PerfScriptKind::SCRIPT, 2709, 0);

    script.at_line(3);
    script.at_line(12);
    expect_running(PerfScriptKind::SCRIPT, 2709, 12);
}

TEST(PerfScriptScope, TheEndOfANestedScopeGivesTheOuterPlaceBack)
{
    {
        PerfScriptScope outer(PerfScriptKind::SCRIPT, 2709);
        outer.at_line(12);
        {
            PerfScriptScope inner(PerfScriptKind::MOB_PROGRAM, 1540);
            inner.at_line(15);
            expect_running(PerfScriptKind::MOB_PROGRAM, 1540, 15);
        }
        expect_running(PerfScriptKind::SCRIPT, 2709, 12);
    }
    expect_running(PerfScriptKind::NONE, 0, 0);
}
