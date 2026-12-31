#ifndef STARTUP_SEED_H
#define STARTUP_SEED_H

#include <optional>

// A function that returns a fresh random seed each time it is called.
using RandomSeedSource = unsigned int();

// Seeds the random numbers behind number() and dice(): with requested_seed when it is set,
// otherwise with a seed from draw_fresh_seed. Logs the seed used, so the run's random numbers
// can be repeated by passing it to --random-seed.
void seed_and_log_random_numbers(
    std::optional<unsigned int> requested_seed, RandomSeedSource& draw_fresh_seed);

#endif
