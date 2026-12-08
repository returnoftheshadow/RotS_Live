#pragma once

#include "singleton.h"
#include <vector>

struct char_data;

namespace game_timer {
// Tracks per-player skill cooldowns and a shared global cooldown across game ticks.
class skill_timer : public world_singleton<skill_timer> {
public:
    // Starts a cooldown of counter ticks for ch and skill_id plus the global cooldown.
    // No-op for NPCs or if skill_id (or global cooldown) is already active for ch.
    void add_skill_timer(const char_data& ch, const int skill_id, const int counter);
    // Returns true for NPCs, or if ch has neither skill_id nor global cooldown active.
    bool is_skill_allowed(const char_data& ch, const int skill_id);
    // Advances all active timers by one tick and erases expired entries.
    // Bug: decrements while counter > 0 and erases only on the following tick when
    // counter == 0, so an N-second timer blocks for N + 1 ticks.
    void update_skill_timer();
    // Appends active non-global cooldown lines for player_id into buffer; returns 1.
    // Bug: appends via sprintf(buffer, "%s%s", buffer, str) with overlapping source and
    // destination (UB) and no bounds check.
    int report_skill_status(int player_id, char* buffer);

private:
    friend class world_singleton<skill_timer>;
    // Sentinel skill ID used for the shared global cooldown entry.
    const int GLOBAL_SKILL = -1;
    // Tick count applied to the global cooldown when any skill timer is added.
    const int GLOBAL_COOLDOWN_COUNTER = 2;
    // Single active cooldown entry for one player and skill.
    struct skill_data {
        // Player character ID (utils::get_idnum).
        int player_id;
        // Skill ID on cooldown, or GLOBAL_SKILL for the global cooldown.
        int skill_id;
        // Remaining ticks before expiry.
        int counter;

        skill_data()
            : player_id(0)
            , skill_id(0)
            , counter(0) {};
    };
    // Active cooldown entries across all players.
    std::vector<skill_data> m_skill_timer;
    // Appends a GLOBAL_SKILL cooldown entry for ch_id.
    void add_global_cooldown(int ch_id);
    skill_timer(const weather_data* weather, const room_data* world)
        : world_singleton<skill_timer>(weather, world) {};
};
}