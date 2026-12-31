#include "rots/dice/seeded_random_source.h"
#include "rots/dice/stdlib_random_source.h"

#include <cstdint>
#include <cstdlib>
#include <utility>

namespace rots::dice {
namespace {
    // Maps one draw onto the inclusive interval between from and to, in either order. Equal
    // endpoints skip the draw. draw must return a non-negative number.
    template <typename Draw>
    int inclusive(int from, int to, Draw draw)
    {
        if (from == to) {
            return from;
        }

        if (from > to) {
            std::swap(from, to);
        }
        const std::int64_t width = static_cast<std::int64_t>(to) - from + 1;
        const std::int64_t sample = draw();
        return static_cast<int>(from + sample % width);
    }

    // Adds count rolls of 1 to sides, calling draw once per die. Returns 0 without drawing when
    // count or sides is below one.
    template <typename Draw>
    int rolls(int count, int sides, Draw draw)
    {
        if (sides < 1) {
            return 0;
        }
        std::int64_t result = 0;
        for (int index = 0; index < count; ++index) {
            result += draw() % sides + 1;
        }
        return static_cast<int>(result);
    }
} // namespace

unsigned int seed_random_numbers(
    std::optional<unsigned int> requested_seed, unsigned int (&draw_fresh_seed)())
{
    if (!requested_seed) {
        requested_seed = draw_fresh_seed();
    }
    std::srand(*requested_seed);
    return *requested_seed;
}

int StdlibRandomSource::next_int(int from, int to)
{
    return inclusive(from, to, std::rand);
}

int StdlibRandomSource::roll_dice(int count, int sides)
{
    return rolls(count, sides, std::rand);
}

double StdlibRandomSource::unit()
{
    return std::rand() / static_cast<double>(RAND_MAX);
}

double StdlibRandomSource::offset(double from, double to)
{
    if (from > to) {
        std::swap(from, to);
    }
    return unit() * to + from;
}

int SeededRandomSource::next_int(int from, int to)
{
    return inclusive(from, to, [this]() -> std::uint32_t { return engine(); });
}

int SeededRandomSource::roll_dice(int count, int sides)
{
    return rolls(count, sides, [this]() -> std::uint32_t { return engine(); });
}

double SeededRandomSource::unit()
{
    return engine() / static_cast<double>(std::mt19937::max());
}
} // namespace rots::dice
