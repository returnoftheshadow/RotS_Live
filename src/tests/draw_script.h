/* draw_script.h */

#ifndef ROTS_TESTS_DRAW_SCRIPT_H
#define ROTS_TESTS_DRAW_SCRIPT_H

#include "test_random_utils.h"

#include "utils.h"

#include <gtest/gtest.h>

namespace rots_tests {

// Queues the results of the server's draws in order, and empties the queue when it goes out of
// scope.
class DrawScript {
public:
    DrawScript()
    {
        clear_test_random_values();
    }

    ~DrawScript()
    {
        clear_test_random_values();
    }

    DrawScript(const DrawScript&) = delete;
    DrawScript& operator=(const DrawScript&) = delete;

    // Makes the next draw, number(from, to), return result. A draw from another range returns
    // something else for most results.
    void add_integer(int result, int from, int to)
    {
        push_test_random_value((result - from + 0.5) / (to - from + 1));
    }

    // Makes the next draw, number(), return value.
    void add_unit(double value)
    {
        push_test_random_value(value);
    }

    // Ends the script with values only used_up() may draw.
    void finish()
    {
        add_integer(FIRST_LEFTOVER, 0, LEFTOVER_RANGE);
        add_integer(SECOND_LEFTOVER, 0, LEFTOVER_RANGE);
    }

    // Whether the code under test drew every scripted value and nothing more.
    static ::testing::AssertionResult used_up()
    {
        const int next_draw = number(0, LEFTOVER_RANGE);
        if (next_draw == FIRST_LEFTOVER) {
            return ::testing::AssertionSuccess();
        }

        if (next_draw == SECOND_LEFTOVER) {
            return ::testing::AssertionFailure() << "one draw too many";
        }
        return ::testing::AssertionFailure() << "the next draw gave " << next_draw;
    }

private:
    // The range and results of the two values finish() adds.
    static constexpr int LEFTOVER_RANGE = 99999;
    static constexpr int FIRST_LEFTOVER = 63704;
    static constexpr int SECOND_LEFTOVER = 21459;
};

} // namespace rots_tests

#endif /* ROTS_TESTS_DRAW_SCRIPT_H */
