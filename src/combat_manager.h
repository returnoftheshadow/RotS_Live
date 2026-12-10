#pragma once

#include "base_utils.h"

struct char_data;
struct weather_data;
struct room_data;
struct obj_data;

namespace game_rules {
// Manages weapon combat hit and damage resolution.
// Unused by live combat (fight.cpp); nothing currently calls create().
class combat_manager {
public:
    // Initializes the process-wide singleton with the world's weather and room array.
    // Only the first call constructs the instance.
    static void create(const weather_data& weather, const room_data* world)
    {
        static combat_manager theInstance(weather, world);
        m_pInstance = &theInstance;
    }

    // Returns the active combat_manager singleton.
    // Bug: checks !m_pInstance with empty branches and unconditionally dereferences
    // *m_pInstance even when m_pInstance is null.
    static combat_manager& instance()
    {
        if (!m_pInstance) {
            if (m_bDestroyed) {
                // Unimplemented: singleton was already destroyed.
            } else {
                // Unimplemented: create() has not been called yet.
            }
        }
        return *m_pInstance;
    }

    // Result of an offensive-bonus roll from roll_ob().
    struct ob_roll {
    public:
        // Initializes a non-critical roll with 0.0 OB.
        ob_roll()
            : m_is_crit(0)
            , m_ob_value(0.0)
        {
        }
        // Initializes a roll result from its critical flag and computed OB value.
        ob_roll(bool is_crit, double ob)
            : m_is_crit(is_crit)
            , m_ob_value(ob)
        {
        }

        // Returns true if the roll scored a critical hit.
        bool is_crit() { return m_is_crit; }
        // Returns the computed offensive bonus value.
        double get_ob_value() { return m_ob_value; }

    private:
        // Whether this roll is a critical hit.
        bool m_is_crit;
        // Computed offensive bonus for the attack.
        double m_ob_value;
    };

    // Rolls an offensive bonus and critical flag for attacker.
    ob_roll roll_ob(const char_data* attacker);

    // Returns true if attacker may attack victim.
    bool can_attack(const char_data* attacker, const char_data* victim);
    // Returns true if attacker's strike passes an accuracy check.
    bool is_hit_accurate(const char_data& attacker);

    // Resolves a weapon attack against victim's defenses and returns leftover OB
    // (< 0 on miss, >= 0 on hit).
    double offense_if_weapon_hits(char_data* attacker, char_data* victim, bool hit_accurate);

    // Returns the offensive bonus penalty applied to attacker from victim's evasion.
    double get_evasion_malus(const char_data& attacker, const char_data& victim);

    // Computes and applies weapon hit damage from attacker to victim.
    void on_weapon_hit(char_data* attacker, char_data* victim, bool hit_accurate, double remaining_ob);

    // Applies weapon damage from attacker to victim after hit-location and armor resolution.
    void apply_weapon_damage(char_data* attacker, const char_data* victim, double damage);
    // Stub intended to apply damage and report whether victim died; always returns false.
    bool apply_damage(const char_data* attacker, const char_data* victim, double damage, int attack_type, int hit_location);

private:
    // Returns true if a riposte occurs.
    bool does_victim_riposte(const char_data* attacker, const char_data* riposter);
    // Executes a riposte counter-attack.
    void do_riposte(char_data* attacker, char_data* riposter);
    // Checks whether character loses grip energy while wielding weapon.
    void check_grip(char_data* character, const obj_data* weapon);

    // Returns attacker's base weapon or barehanded damage.
    double calculate_weapon_damage(const char_data& attacker);
    // Maps attacker's wielded weapon or NPC attack type to a TYPE_* hit constant.
    int get_weapon_skill_type(const char_data& attacker);
    // Computes raw hit damage for a successful weapon strike.
    double calculate_hit_damage(const char_data& attacker, bool hit_accurate, double weapon_damage, double remaining_ob);

    // Returns true if attacker discovers a weakness on the strike.
    bool does_find_weakness(const char_data& attacker);
    // Returns true if attacker procs a wild rush bonus on the strike.
    bool does_rush(const char_data& attacker);

    // Returns damage after applying victim's armor at hit_location.
    double apply_armor_reduction(const char_data* attacker, const char_data* victim, double damage, int weapon_type, int hit_location);

    // Non-copyable (declared without definitions).
    combat_manager(const combat_manager&);
    combat_manager& operator=(const combat_manager&);

    // Constructs the singleton with borrowed weather and world room array references.
    combat_manager(const weather_data& weather, const room_data* world);
    // Destroys the singleton instance.
    ~combat_manager();

    // Pointer to the active singleton instance (null before create()).
    static combat_manager* m_pInstance;
    // Flag intended to track whether the singleton has been destroyed.
    static bool m_bDestroyed;

    // Borrowed reference to global weather state for OB/parry calculations.
    const weather_data& m_weather;
    // Borrowed pointer to the world room array indexed by room rnum.
    const room_data* m_world;
};
}
