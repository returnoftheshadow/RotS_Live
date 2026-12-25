/* game_heartbeat.cpp */

#include "game_heartbeat.h"

#include "platdef.h"

#include "comm.h"
#include "damage_meters.h"
#include "handler.h"
#include "limits.h"
#include "perf_monitor.h"
#include "skill_timer.h"
#include "structs.h"
#include "utils.h"
#include "zone.h"

#include <ctime>
#include <stdio.h>
#include <string>

// Defined in translation units that publish no header declaration for them.
void affect_update(void);
void check_pre_login_idle();
void clean_expose_elements();
void fast_update(void);
void mobile_activity(void);
void msdp_update();
void perform_violence();
void stat_update();
void weather_and_time(int mode);
extern int autosave_time;
extern struct descriptor_data* descriptor_list;

//============================================================================
GameHeartbeat::GameHeartbeat(const std::shared_ptr<GameTickSchedule>& schedule, const rots::clocks::Clock& clock)
    : tick_schedule(schedule)
    , combat_timer(clock)
    , wall_clock(clock)
{
    if (schedule == nullptr) {
        report_schedule_loss();
    }
}

//============================================================================
void GameHeartbeat::report_schedule_loss()
{
    if (schedule_loss_logged) {
        return;
    }

    schedule_loss_logged = true;
    const std::string message
        = std::string("SYSERR: ") + __func__ + ": no tick schedule; world updates are stopped.";
    log(message.c_str());
}

//============================================================================
void GameHeartbeat::run_pass()
{
    struct descriptor_data *point, *next_point;
    int sockets_connected, sockets_playing;
    int was_updated;
    char buf[100];

    // One pass is a quarter of a second.

    pulse++;

    GameTickSchedule::WorldPass world_pass;
    const std::shared_ptr<GameTickSchedule> live_schedule = tick_schedule.lock();
    if (live_schedule != nullptr) {
        world_pass = live_schedule->next_pass();
        set_current_time_phase(world_pass.time_phase);
    } else {
        report_schedule_loss();
    }

    was_updated = 0;
    perf_end_step(PerfStep::OTHER);

    if (world_pass.run_zone_update) {
        perf_enter_step(PerfStep::ZONES);
        zone_update();
        perf_end_step(PerfStep::ZONES);
    }
    if (world_pass.run_mobile_activity) {
        perf_enter_step(PerfStep::MOBS);
        mobile_activity();
        was_updated = 1;
        perf_end_step(PerfStep::MOBS);
    }
    const float combat_seconds = combat_timer.get_elapsed_seconds();
    // The meters run before combat, so a character killed during this pass is still
    // credited with it.
    tick_damage_meters(combat_seconds);
    perf_end_step(PerfStep::OTHER);
    if (world_pass.run_violence) {
        perf_enter_step(PerfStep::COMBAT);
        perform_violence();
        perf_end_step(PerfStep::COMBAT);
    }

    if (world_pass.run_hourly_update) {
        perf_enter_step(PerfStep::HOURLY);
        weather_and_time(1);
        point_update(); // Also recalculates each character's affect totals.
        stat_update();
        was_updated = 1;
        perf_end_step(PerfStep::HOURLY);
    }
    if (world_pass.run_fast_update) {
        perf_enter_step(PerfStep::FAST);
        // fast_update() regenerates hit points, mana and moves.
        fast_update();
        affect_update();

        clean_expose_elements();
        perf_end_step(PerfStep::FAST);
    }

    perf_enter_step(PerfStep::MSDP);
    msdp_update();
    perf_end_step(PerfStep::MSDP);

    if (!(pulse % (60 * 4))) /* one minute */
    {
        check_pre_login_idle();
    }
    perf_end_step(PerfStep::OTHER);

    // Saves every connected player each time the configured interval, autosave_time,
    // elapses.
    if (autosave_timer.tick(autosave_interval_pulses(autosave_time, TICS_PER_SECOND))) {
        perf_enter_step(PerfStep::AUTOSAVE);
        Crash_save_all();
        perf_end_step(PerfStep::AUTOSAVE);
    }

    if (world_pass.run_skill_timer) {
        game_timer::skill_timer& st_instance = game_timer::skill_timer::instance();
        st_instance.update_skill_timer();
    }

    if (!(pulse % 4)) {
        check_state_deadlines(static_cast<time_t>(wall_clock.now_epoch_seconds()));
    }

    if (!(pulse % 1200)) {
        sockets_connected = sockets_playing = 0;

        for (point = descriptor_list; point; point = next_point) {
            next_point = point->next;
            if (point->descriptor) {
                sockets_connected++;
                if (!point->connected) {
                    sockets_playing++;
                }
            }
        }

        sprintf(buf, "nusage: %-3d sockets connected, %-3d sockets playing", sockets_connected,
            sockets_playing);
        log(buf);

#ifdef RUSAGE
        {
            struct rusage rusagedata;

            getrusage(0, &rusagedata);
            sprintf(buf, "rusage: %d %d %d %d %d %d %d", rusagedata.ru_utime.tv_sec,
                rusagedata.ru_stime.tv_sec, rusagedata.ru_maxrss, rusagedata.ru_ixrss,
                rusagedata.ru_ismrss, rusagedata.ru_idrss, rusagedata.ru_isrss);
            log(buf);
        }
#endif
    }

    if (pulse >= 2400)
        pulse = 0;
    perf_end_step(PerfStep::OTHER);
}
