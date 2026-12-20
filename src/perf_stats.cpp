/* perf_stats.cpp */

#include "perf_stats.h"

#include <algorithm>

namespace {
constexpr int64_t US_PER_MS = 1000;

// True when step names one of the timed steps.
bool is_step(PerfStep step)
{
    const int index = static_cast<int>(step);
    return index >= 0 && index < PERF_STEP_COUNT;
}
} // namespace

//============================================================================
void PerfWindow::clear()
{
    *this = PerfWindow();
}

//============================================================================
void PerfWindow::add(const PulseSample& sample, time_t when)
{
    const int64_t total_us = std::max<int64_t>(sample.total_us, 0);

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
    const int64_t bucket = std::min<int64_t>(total_us / US_PER_MS, BUCKET_COUNT - 1);
    ++buckets[bucket];

    for (int i = 0; i < PERF_STEP_COUNT; ++i) {
        if (!sample.step_ran[i]) {
            continue;
        }
        const int64_t step_us = std::max<int64_t>(sample.step_us[i], 0);
        ++step_runs[i];
        step_sum_us[i] += step_us;
        step_max_us[i] = std::max(step_max_us[i], step_us);
    }
}

//============================================================================
int64_t PerfWindow::average_us() const
{
    if (pulse_count == 0) {
        return 0;
    }
    return sum_us / pulse_count;
}

//============================================================================
int PerfWindow::percentile_99_ms() const
{
    if (pulse_count == 0) {
        return 0;
    }

    // Rounded up, so the pulses left out are never more than 1%.
    const uint64_t wanted = (static_cast<uint64_t>(pulse_count) * 99 + 99) / 100;
    uint64_t counted = 0;
    for (int bucket = 0; bucket < BUCKET_COUNT - 1; ++bucket) {
        counted += buckets[bucket];
        if (counted >= wanted) {
            return bucket + 1;
        }
    }
    return static_cast<int>(std::min<int64_t>(worst_total_us / US_PER_MS, INT32_MAX));
}

//============================================================================
int64_t PerfWindow::step_average_us(PerfStep step) const
{
    if (!step_ever_ran(step)) {
        return 0;
    }
    const int index = static_cast<int>(step);
    return step_sum_us[index] / step_runs[index];
}

//============================================================================
int64_t PerfWindow::step_worst_us(PerfStep step) const
{
    if (!is_step(step)) {
        return 0;
    }
    return step_max_us[static_cast<int>(step)];
}

//============================================================================
bool PerfWindow::step_ever_ran(PerfStep step) const
{
    return is_step(step) && step_runs[static_cast<int>(step)] > 0;
}
