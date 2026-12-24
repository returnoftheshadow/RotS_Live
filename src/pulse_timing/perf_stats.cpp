#include "rots/pulse_timing/perf_stats.h"

#include <algorithm>

namespace rots::pulse_timing {

namespace {
    constexpr std::int64_t US_PER_MS = 1000;
    constexpr std::int64_t US_PER_TENTH = 100;
    // Where counting by whole milliseconds starts.
    constexpr std::int64_t WHOLE_FROM_US = 10 * US_PER_MS;

    // True when step names one of the timed steps.
    bool is_step(PerfStep step)
    {
        const int index = static_cast<int>(step);
        return index >= 0 && index < PERF_STEP_COUNT;
    }
} // namespace

void PerfWindow::clear()
{
    *this = PerfWindow();
}

void PerfWindow::add(const PulseSample& sample, std::time_t when)
{
    const std::int64_t total_us = std::max<std::int64_t>(sample.total_us, 0);

    if (total_us >= PERF_HANG_US) {
        ++hang_count;
        if (total_us > hang_max_us) {
            hang_max_us = total_us;
            hang_max_when = when;
        }

        return;
    }

    ++pulse_count;
    sum_us += total_us;
    if (total_us >= PERF_SLOW_US) {
        ++slow_count;
    }

    if (total_us > PERF_BEHIND_US) {
        ++behind_count;
    }

    if (total_us > worst_total_us) {
        worst_total_us = total_us;
        worst_total_when = when;
    }

    std::int64_t bucket = total_us / US_PER_TENTH;
    if (total_us >= WHOLE_FROM_US) {
        bucket = TENTH_BUCKETS + (total_us - WHOLE_FROM_US) / US_PER_MS;
    }

    const std::int64_t clamped_bucket = std::min<std::int64_t>(bucket, BUCKET_COUNT - 1);
    ++buckets[static_cast<std::size_t>(clamped_bucket)];

    for (std::size_t step_index = 0; step_index < static_cast<std::size_t>(PERF_STEP_COUNT); ++step_index) {
        if (!sample.step_ran[step_index]) {
            continue;
        }

        const std::int64_t step_us = std::max<std::int64_t>(sample.step_us[step_index], 0);
        ++step_runs[step_index];
        step_sum_us[step_index] += step_us;
        step_max_us[step_index] = std::max(step_max_us[step_index], step_us);
    }
}

std::int64_t PerfWindow::average_us() const
{
    if (pulse_count == 0) {
        return 0;
    }

    return sum_us / pulse_count;
}

std::int64_t PerfWindow::percentile_99_us() const
{
    if (pulse_count == 0) {
        return 0;
    }

    // Rounded up so at most 1% of pulses fall above the returned threshold.
    const std::uint64_t wanted = (static_cast<std::uint64_t>(pulse_count) * 99 + 99) / 100;
    std::uint64_t counted = 0;
    for (int bucket = 0; bucket < BUCKET_COUNT - 1; ++bucket) {
        counted += buckets[static_cast<std::size_t>(bucket)];
        if (counted >= wanted) {
            // Return the bucket upper bound, clamped to the actual worst time.
            std::int64_t top_us = WHOLE_FROM_US + (bucket - TENTH_BUCKETS + 1) * US_PER_MS;
            if (bucket < TENTH_BUCKETS) {
                top_us = (bucket + 1) * US_PER_TENTH;
            }

            return std::min(top_us, worst_total_us);
        }
    }

    return worst_total_us;
}

std::int64_t PerfWindow::step_average_us(PerfStep step) const
{
    if (!step_ever_ran(step)) {
        return 0;
    }

    const std::size_t index = static_cast<std::size_t>(step);
    return step_sum_us[index] / step_runs[index];
}

std::int64_t PerfWindow::step_worst_us(PerfStep step) const
{
    if (!is_step(step)) {
        return 0;
    }

    return step_max_us[static_cast<std::size_t>(step)];
}

bool PerfWindow::step_ever_ran(PerfStep step) const
{
    return is_step(step) && step_runs[static_cast<std::size_t>(step)] > 0;
}

} // namespace rots::pulse_timing
