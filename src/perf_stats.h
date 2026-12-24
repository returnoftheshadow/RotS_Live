/* perf_stats.h */

#ifndef PERF_STATS_H
#define PERF_STATS_H

#include <cstdint>
#include <ctime>

// The counters behind the performance timer. They know nothing about the game, never allocate
// and never throw, so timing a pulse cannot fail. All durations are microseconds.

// The parts of a pulse that are timed, in the order the game loop runs them.
enum class PerfStep { Connections,
    Input,
    Delayed,
    Commands,
    Output,
    Prompts,
    Zones,
    Mobs,
    Combat,
    Hourly,
    Fast,
    Msdp,
    Autosave,
    Other,
    Count };
constexpr int PERF_STEP_COUNT = static_cast<int>(PerfStep::Count);

// A pulse that takes this long or longer is slow.
constexpr int64_t PERF_SLOW_US = 100000;
// A pulse that starts this long after it was due woke late.
constexpr int64_t PERF_LATE_US = 100000;
// A pulse that takes longer than this has overrun its quarter second.
constexpr int64_t PERF_BEHIND_US = 250000;
// A pulse that takes this long or longer was a hang, not a slow pulse. It is counted on its own,
// so that one hang cannot distort the averages that builds are compared by.
constexpr int64_t PERF_HANG_US = 5000000;

// What one pulse took.
struct PulseSample {
    // The whole pulse's work, without the sleep.
    int64_t total_us;
    // Processor time the pulse used; -1 when the system cannot say.
    int64_t cpu_us;
    // Time spent writing to the game log.
    int64_t log_us;
    // Time spent in each step, indexed by PerfStep.
    int64_t step_us[PERF_STEP_COUNT];
    // True for each step that ran in this pulse.
    bool step_ran[PERF_STEP_COUNT];
};

// The totals of every pulse in a stretch of time: since boot, or one hour.
class PerfWindow {
public:
    // Forgets every pulse.
    void clear();

    // Counts sample, which finished at when. A negative time counts as 0. A hang adds to the
    // hang numbers and to nothing else. A slow pulse is left out of the averages, so that one
    // pause of the server cannot look like a change in the code; every other number counts it.
    void add(const PulseSample& sample, time_t when);

    // Counts a pulse that started late_us after it was due.
    void add_late(int64_t late_us);

    // How many pulses were counted, were slow, and overran.
    uint32_t pulses() const { return pulse_count; }
    uint32_t slow() const { return slow_count; }
    // How many pulses are behind the average.
    uint32_t averaged() const { return pulse_count - slow_count; }
    uint32_t behind() const { return behind_count; }

    // How many pulses started late, and the latest; 0 with none.
    uint32_t late() const { return late_count; }
    int64_t late_worst_us() const { return late_max_us; }

    // How many hangs there were, and the longest one; 0 with none.
    uint32_t hangs() const { return hang_count; }
    int64_t longest_hang_us() const { return hang_max_us; }
    time_t longest_hang_when() const { return hang_max_when; }

    // The average of the pulses that were not slow; 0 with none.
    int64_t average_us() const;
    // The time all the slow pulses took together.
    int64_t slow_total_us() const { return slow_sum_us; }
    // The longest pulse and when it finished; 0 with no pulses.
    int64_t worst_us() const { return worst_total_us; }
    time_t worst_when() const { return worst_total_when; }
    // The time 99% of the pulses finished under, in microseconds: to a tenth of a millisecond
    // below 10 ms, to a whole millisecond up to 250 ms, and the worst time past that; never more
    // than the worst time; 0 with no pulses.
    int64_t percentile_99_us() const;

    // A step's average over the pulses it ran in that were not slow, how many those were, its
    // worst in any pulse, and whether it ran at all. A step that never ran, or is not a step,
    // gives 0 and false.
    int64_t step_average_us(PerfStep step) const;
    uint32_t step_runs(PerfStep step) const;
    int64_t step_worst_us(PerfStep step) const;
    bool step_ever_ran(PerfStep step) const;

private:
    // Pulses are counted by tenths of a millisecond below 10 ms, then by whole milliseconds up to
    // 250 ms; the last bucket holds the rest.
    static constexpr int TENTH_BUCKETS = 100;
    static constexpr int BUCKET_COUNT = TENTH_BUCKETS + 241 + 1;

    uint32_t pulse_count = 0;
    uint32_t slow_count = 0;
    uint32_t behind_count = 0;
    uint32_t late_count = 0;
    int64_t late_max_us = 0;
    uint32_t hang_count = 0;
    int64_t hang_max_us = 0;
    time_t hang_max_when = 0;
    // Of the pulses that were not slow, and of those that were.
    int64_t sum_us = 0;
    int64_t slow_sum_us = 0;
    int64_t worst_total_us = 0;
    time_t worst_total_when = 0;
    uint32_t buckets[BUCKET_COUNT] = {};
    bool step_seen[PERF_STEP_COUNT] = {};
    uint32_t step_run_count[PERF_STEP_COUNT] = {};
    int64_t step_sum_us[PERF_STEP_COUNT] = {};
    int64_t step_max_us[PERF_STEP_COUNT] = {};
};

#endif /* PERF_STATS_H */
