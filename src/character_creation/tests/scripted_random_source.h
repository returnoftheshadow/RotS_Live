#ifndef ROTS_CHARACTER_CREATION_TESTS_SCRIPTED_RANDOM_SOURCE_H
#define ROTS_CHARACTER_CREATION_TESTS_SCRIPTED_RANDOM_SOURCE_H

#include "rots/dice/random_source.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdlib>
#include <iostream>
#include <vector>

// Six ability rolls, in the order they are made.
using AbilityRolls = std::array<int, 6>;

// Returns scripted results, and fails the test on a draw the script does not have next.
class ScriptedRandomSource final : public rots::dice::RandomSource {
public:
    // Expects an integer draw from this interval next, and gives it result.
    void add_int(int from, int to, int result) { script.push_back({ from, to, result, 0.0 }); }

    // Expects a unit draw next, and gives it value.
    void add_unit(double value) { script.push_back({ UNIT_DRAW, UNIT_DRAW, 0, value }); }

    // Expects the 24 dice of one set of ability rolls. The lowest die comes last for an even roll
    // and first for an odd one.
    void add_ability_dice(const AbilityRolls& rolls)
    {
        for (const int roll : rolls) {
            const int first = std::min(6, roll - 2);
            const int second = std::min(6, roll - first - 1);
            const int third = roll - first - second;
            const int lowest = std::min({ first, second, third });
            std::array<int, 4> dice = { lowest, first, second, third };
            if (roll % 2 == 0) {
                dice = { first, second, third, lowest };
            }

            for (const int die : dice) {
                add_int(1, 6, die);
            }
        }
    }

    // Returns how many scripted draws were not made.
    std::size_t unused_draws() const { return script.size() - next_draw; }

    int next_int(int from, int to) override
    {
        const Draw draw = take();
        EXPECT_EQ(from, draw.from) << "draw " << next_draw;
        EXPECT_EQ(to, draw.to) << "draw " << next_draw;
        return draw.result;
    }

    int roll_dice(int, int) override
    {
        ADD_FAILURE() << "Creation draws its dice one at a time.";
        return 0;
    }

    double unit() override
    {
        const Draw draw = take();
        EXPECT_EQ(UNIT_DRAW, draw.from) << "draw " << next_draw;
        return draw.value;
    }

private:
    // The interval ends that mark a unit draw.
    static constexpr int UNIT_DRAW = -1;

    // Draws after the script's end that stop the program, because the rolls asking for them may
    // never end.
    static constexpr int MISSING_DRAW_LIMIT = 200;

    // One expected draw.
    struct Draw {
        int from = 0; // The interval's lower end.
        int to = 0; // The interval's upper end.
        int result = 0; // What an integer draw returns.
        double value = 0.0; // What a unit draw returns.
    };

    // Returns the next scripted draw. A missing one alternates 5 and 4, whose ability sum of 84
    // ends the rolls of a new character and of a reroll.
    Draw take()
    {
        if (next_draw == script.size()) {
            ADD_FAILURE() << "More draws than the script has.";
            ++missing_draws;
            if (missing_draws > MISSING_DRAW_LIMIT) {
                std::cerr << "The rolls did not end when the script ran out.\n";
                std::abort();
            }
            return { 0, 0, 4 + missing_draws % 2, 0.0 };
        }
        return script[next_draw++];
    }

    std::vector<Draw> script; // Every expected draw, in order.
    std::size_t next_draw = 0; // Index of the draw to make next.
    int missing_draws = 0; // Draws made after the script ran out.
};

#endif
