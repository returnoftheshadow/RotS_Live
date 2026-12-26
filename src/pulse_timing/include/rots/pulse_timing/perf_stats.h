#ifndef ROTS_PULSE_TIMING_PERF_STATS_H
#define ROTS_PULSE_TIMING_PERF_STATS_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <ctime>

namespace rots::pulse_timing {

// Allocation-free, non-throwing counters for pulse timing statistics. All durations are in
// microseconds.

// Timed phases of a game pulse, in execution order.
enum class PerfStep {
    CONNECTIONS,
    INPUT,
    DELAYED,
    COMMANDS,
    OUTPUT,
    PROMPTS,
    ZONES,
    MOBS,
    COMBAT,
    HOURLY,
    FAST,
    MSDP,
    AUTOSAVE,
    OTHER,
    COUNT
};

// Number of timed pulse steps.
inline constexpr int PERF_STEP_COUNT = static_cast<int>(PerfStep::COUNT);

// Duration at or above which a pulse is classified as slow.
inline constexpr std::int64_t PERF_SLOW_US = 100000;
// Delay past its due time at or above which a pulse is classified as a late wake-up.
inline constexpr std::int64_t PERF_LATE_US = 100000;
// Duration above which a pulse has overrun its quarter-second budget.
inline constexpr std::int64_t PERF_BEHIND_US = 250000;
// Duration at or above which a pulse is classified as a hang and counted separately from averages.
inline constexpr std::int64_t PERF_HANG_US = 5000000;

// Timing measurements captured for one pulse.
struct PulseSample {
    // Total pulse work duration excluding sleep, in microseconds.
    std::int64_t total_us = 0;
    // Processor time consumed by the pulse in microseconds, or -1 when unavailable.
    std::int64_t cpu_us = 0;
    // Duration spent writing to the game log, in microseconds.
    std::int64_t log_us = 0;
    // Duration spent in each step in microseconds, indexed by PerfStep.
    std::array<std::int64_t, PERF_STEP_COUNT> step_us { };
    // True for each step that executed during this pulse, indexed by PerfStep.
    std::array<bool, PERF_STEP_COUNT> step_ran { };
};

// Aggregates pulse timing totals, percentiles, and per-step statistics across a time window.
class PerfWindow {
public:
    // Resets all counters and histogram buckets to zero.
    void clear();

    // Records sample finished at when (clamping negative durations to 0). Hangs update only the
    // hang counters. Slow pulses are left out of the averages, so that one pause of the server
    // cannot look like a change in the code; every other figure counts them.
    void add(const PulseSample& sample, std::time_t when);

    // Records a pulse that started late_us after it was due.
    void add_late(std::int64_t late_us);

    // Returns the number of non-hang pulses recorded in this window.
    std::uint32_t pulses() const { return pulse_count; }
    // Returns the number of non-hang pulses at or above PERF_SLOW_US.
    std::uint32_t slow() const { return slow_count; }
    // Returns the number of pulses behind average_us(): those below PERF_SLOW_US.
    std::uint32_t averaged() const { return pulse_count - slow_count; }
    // Returns the number of non-hang pulses exceeding PERF_BEHIND_US.
    std::uint32_t behind() const { return behind_count; }

    // Returns the number of late wake-ups recorded in this window.
    std::uint32_t late() const { return late_count; }
    // Returns the longest late wake-up in microseconds, or 0 with none.
    std::int64_t late_worst_us() const { return late_max_us; }

    // Returns the number of hang pulses recorded in this window.
    std::uint32_t hangs() const { return hang_count; }
    // Returns the longest hang duration in microseconds, or 0 if no hangs occurred.
    std::int64_t longest_hang_us() const { return hang_max_us; }
    // Returns the completion timestamp of the longest hang, or 0 if no hangs occurred.
    std::time_t longest_hang_when() const { return hang_max_when; }

    // Returns the mean duration in microseconds of the averaged() pulses, or 0 with none.
    std::int64_t average_us() const;
    // Returns the summed duration of the slow() pulses in microseconds.
    std::int64_t slow_total_us() const { return slow_sum_us; }
    // Returns the longest non-hang pulse duration in microseconds, or 0 with no pulses.
    std::int64_t worst_us() const { return worst_total_us; }
    // Returns the completion timestamp of the worst non-hang pulse, or 0 with no pulses.
    std::time_t worst_when() const { return worst_total_when; }
    // Returns the 99th-percentile pulse duration in microseconds (0.1 ms buckets below 10 ms,
    // 1 ms buckets up to 250 ms, capped at worst_us()), or 0 with no pulses.
    std::int64_t percentile_99_us() const;

    // Returns step's average duration in microseconds across the step_runs() pulses, or 0 with none.
    std::int64_t step_average_us(PerfStep step) const;
    // Returns the number of averaged() pulses in which step ran, or 0 if invalid.
    std::uint32_t step_runs(PerfStep step) const;
    // Returns step's maximum duration in any non-hang pulse in microseconds, or 0 if never run or
    // invalid.
    std::int64_t step_worst_us(PerfStep step) const;
    // Returns true if step is valid and ran in at least one non-hang pulse, slow ones included.
    bool step_ever_ran(PerfStep step) const;

private:
    // Number of 0.1 ms histogram buckets covering [0, 10 ms).
    static constexpr int TENTH_BUCKETS = 100;
    // Total histogram buckets for the resolution documented on percentile_99_us(), plus one
    // overflow bucket.
    static constexpr int BUCKET_COUNT = TENTH_BUCKETS + 241 + 1;

    // Total non-hang pulses accumulated in this window.
    std::uint32_t pulse_count = 0;
    // Non-hang pulses with duration >= PERF_SLOW_US.
    std::uint32_t slow_count = 0;
    // Non-hang pulses with duration > PERF_BEHIND_US.
    std::uint32_t behind_count = 0;
    // Pulses that started at least PERF_LATE_US after they were due.
    std::uint32_t late_count = 0;
    // Maximum delay among recorded late wake-ups, in microseconds.
    std::int64_t late_max_us = 0;
    // Pulses with duration >= PERF_HANG_US, excluded from non-hang aggregates.
    std::uint32_t hang_count = 0;
    // Maximum duration among recorded hangs, in microseconds.
    std::int64_t hang_max_us = 0;
    // Completion timestamp of the pulse that set hang_max_us.
    std::time_t hang_max_when = 0;
    // Sum of averaged() pulse durations in microseconds, used to compute average_us().
    std::int64_t sum_us = 0;
    // Sum of slow pulse durations in microseconds.
    std::int64_t slow_sum_us = 0;
    // Maximum non-hang pulse duration observed in this window, in microseconds.
    std::int64_t worst_total_us = 0;
    // Completion timestamp of the pulse that set worst_total_us.
    std::time_t worst_total_when = 0;
    // Frequency histogram of non-hang pulse durations for percentile_99_us().
    std::array<std::uint32_t, BUCKET_COUNT> buckets { };
    // True for each PerfStep that ran in any non-hang pulse.
    std::array<bool, PERF_STEP_COUNT> step_seen { };
    // Number of averaged() pulses in which each PerfStep ran.
    std::array<std::uint32_t, PERF_STEP_COUNT> step_run_count { };
    // Cumulative duration spent in each PerfStep across averaged() pulses, in microseconds.
    std::array<std::int64_t, PERF_STEP_COUNT> step_sum_us { };
    // Maximum single-pulse duration observed for each PerfStep, in microseconds.
    std::array<std::int64_t, PERF_STEP_COUNT> step_max_us { };
};

} // namespace rots::pulse_timing

#endif // ROTS_PULSE_TIMING_PERF_STATS_H
