/* real_time_tick_schedule.h */

#ifndef REAL_TIME_TICK_SCHEDULE_H
#define REAL_TIME_TICK_SCHEDULE_H

#include "game_tick_schedule.h"

// Schedules the periodic world updates at the game's normal cadence, one game hour every
// 240 passes.
class RealTimeTickSchedule : public GameTickSchedule {
public:
    // Advances pulse_of_hour modulo 240 and returns the updates due on that pass:
    // - Combat runs every pass; skill timers every TICS_PER_SECOND passes.
    // - Fast updates run every PULSE_FAST_UPDATE passes; hourly updates at pass 0.
    // - Zone updates (offset 3) and mobile activity (offset 9) stagger off fast-update passes.
    [[nodiscard]] WorldPass next_pass() override;

private:
    // The most recent pass's position in the game hour, 0 to 239. Position 0 is the pass on
    // which the hour advances.
    int pulse_of_hour = 0;
};

#endif /* REAL_TIME_TICK_SCHEDULE_H */
