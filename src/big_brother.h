#pragma once
#ifndef BIG_BROTHER_H
#define BIG_BROTHER_H

#include "base_utils.h"
#include "singleton.h"
#include "world_clock.h"

#include <chrono>
#include <map>
#include <set>

#ifndef USE_BIG_BROTHER
#define USE_BIG_BROTHER 1
#endif

struct obj_data;
struct char_data;

namespace game_rules {
// Enforces PK engagement, AFK protection, and corpse-looting rules across the world.
class big_brother : public world_singleton<big_brother> {
public:
    // How long a character must stay out of PK, attacking or attacked, before going AFK grants
    // AFK protection.
    static constexpr std::chrono::seconds PK_AFK_PROTECTION_DELAY { 900 };

    // Checks whether looter may take item from corpse under PK loot rules, updating
    // loot counts and clearing protection when appropriate. Returns true if allowed
    // (including when any pointer is null or the corpse is untracked), false if blocked.
    bool on_loot_item(const char_data* looter, obj_data* corpse, const obj_data* item);

    // Returns true if victim currently has post-death looting protection.
    // Bug: dereferences victim without checking for null.
    bool is_target_looting(const char_data* victim) const;

    // Returns true if looter is barred from moving corpse (killed by a PC, or looter
    // is on an opposing side of the race war). Returns false if corpse is null or untracked.
    // Bug: dereferences looter without checking for null when is_killer_pc is false.
    bool is_corpse_protected(const char_data* looter, obj_data* corpse) const;

    // Returns true if attacker may engage victim under PK rules (checks pet/mount
    // redirection, PLR_WRITING, immortals, AFK, looting protection, and 3x level range).
    // Returns true if either pointer is null or attacker == victim.
    bool is_target_valid(const char_data* attacker, const char_data* victim) const;

    // Skill-aware overload of is_target_valid: permits all skills on unprotected targets;
    // on protected targets, blocks harmful skills, limits m_can_be_helpful_skills to allies,
    // and permits other skills.
    bool is_target_valid(const char_data* attacker, const char_data* victim, int skill_id) const;

    // Redirects in an attempt to find a suitable target for the attacker in the case
    // that their original target was not valid.  If no suitable target is found, NULL
    // is returned.
    char_data* get_valid_target(const char_data* attacker, const char_data* victim, const char* argument) const;

    // Called when a character dies to create information about loot rules.
    void on_character_died(const char_data* character, const char_data* killer, obj_data* corpse);

    // Called when a character goes AFK, by command or by idling. Grants AFK protection unless the
    // character's last PK engagement was less than PK_AFK_PROTECTION_DELAY before now, the
    // current time. The character is told when protection is newly granted, or that they engaged
    // in PK too recently.
    void on_character_afked(const char_data* character, WorldClock::time_point now);

    // Called when a character successfully attacks another player. Records now, the current
    // time, as the last PK engagement of both characters, and clears both from looting status.
    void on_character_attacked_player(const char_data* attacker, const char_data* victim,
        WorldClock::time_point now);

    // When a character disconnects, let the Big Brother system know so that it can
    // clean up any references.
    void on_character_disconnected(const char_data* character);

    // When a corpse decays, let the Big Brother system know so that it will no longer
    // track it.
    void on_corpse_decayed(obj_data* corpse);

    // Alert the Big Brother system that a character has returned to their keyboard.
    void on_character_returned(const char_data* character);

    // Called as a character's memory is freed. Forgets the AFK protection and PK time held under
    // its address, so a character later allocated there starts without them. Looting protection
    // is held by player id and stays.
    void on_character_freed(const char_data* character);

    // Called as an object's memory is freed. Forgets the corpse protection held under its
    // address, so an object later allocated there is not taken for that corpse. The dead
    // player's looting protection stays.
    void on_object_freed(const obj_data* object);

private:
    friend class world_singleton<big_brother>;

    // Per-corpse loot-protection metadata stored in m_corpse_map.
    struct player_corpse_data {
        // Initializes a default record (limit 2 items, no killer).
        player_corpse_data()
            : num_items_looted(0)
            , max_num_items_looted(2)
            , player_race(0)
            , killer_id(-1)
            , player_id(0)
            , is_npc(false)
            , is_killer_pc(false) {};
        // Initializes corpse metadata for dead_man (must be non-null) with no killer.
        player_corpse_data(const char_data* dead_man);
        // Initializes corpse metadata for dead_man (must be non-null) and optional killer.
        player_corpse_data(const char_data* dead_man, const char_data* killer);

        // Protected items enemies have already looted from this corpse.
        int num_items_looted;
        // Maximum protected items enemies may loot from this corpse.
        int max_num_items_looted;
        // Race of the deceased character at death.
        int player_race;
        // abs_number of the killer, or -1 if none.
        int killer_id;
        // abs_number of the deceased character.
        int player_id;
        // True when the corpse belongs to an NPC (such as a MOB_ORC_FRIEND follower).
        bool is_npc;
        // True when the killer was a player character.
        bool is_killer_pc;
    };

    typedef std::map<obj_data*, player_corpse_data> corpse_map;
    typedef std::set<const char_data*> character_set;
    typedef std::set<int> character_id_set;
    typedef std::map<const char_data*, WorldClock::time_point> time_map;
    typedef std::set<int> skill_id_set;

    // Private constructor that we friend with our parent to grant access.
    big_brother(const weather_data* weather, const room_data* world)
        : world_singleton<big_brother>(weather, world)
    {
#if USE_BIG_BROTHER
        populate_skill_sets();
#endif
    }

    // Is the spell being cast or skill being used offensive in nature.
    bool is_skill_offensive(int skill_id) const;

    // Returns true if the victim is within an appropriate level of the attacker.
    bool is_level_range_appropriate(const char_data* attacker, const char_data* victim) const;

    // Returns true if the victim has been auto-afk'd.
    bool is_target_afk(const char_data* victim) const;

    // Returns true if two targets are on the same side of the race war.
    bool is_same_side_race_war(int attacker_race, int victim_race) const;

    // Logs when an item is looted from a protected corpse.
    void log_item_looted(const char_data* looter, corpse_map::iterator& iter, const obj_data* item) const;

    // Removes a character from our afk_characters set.
    void remove_character_from_afk_set(const char_data* character);

    // Removes a character from our looting characters set.
    void remove_character_from_looting_set(int char_id);

#ifdef USE_BIG_BROTHER

    // Populates m_can_be_helpful_skills and m_harmful_skills on construction.
    void populate_skill_sets();

    // Active tracked corpses mapped to their loot-protection state.
    corpse_map m_corpse_map;
    // Characters currently holding AFK PK protection.
    character_set m_afk_characters;
    // Player abs_number IDs currently holding post-death looting protection.
    character_id_set m_looting_characters;

    // When each character last engaged in PK, for the AFK protection delay. An entry is removed
    // once the delay has passed and protection is granted, or when the character disconnects.
    time_map m_last_engaged_pk_time;

    // For tracking which spells are harmful.
    skill_id_set m_can_be_helpful_skills;
    skill_id_set m_harmful_skills;

#endif // USE_BIG_BROTHER
};
}

#endif // Header Protection
