#pragma once

#include "base_utils.h"

struct char_data;
struct weather_data;
struct room_data;
struct obj_data;

namespace game_rules {
// Resolves weapon combat rolls (OB, accuracy, evasion, parry, armor, and ripostes).
// Not used by live combat (fight.cpp hit()/damage()); nothing calls create().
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

        // Returns true if the roll scored a critical hit (roll > 34 on a 35-point roll).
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
    // Bug: indexes m_world[attacker->in_room] without checking for NOWHERE (-1).
    ob_roll roll_ob(const char_data* attacker);

    // Returns true if attacker and victim are both non-null and distinct.
    bool can_attack(const char_data* attacker, const char_data* victim);
    // Returns true if attacker (on careful or aggressive tactics) passes an accuracy roll.
    bool is_hit_accurate(const char_data& attacker);

    // Resolves dodge, evasion, and parry against an OB roll and returns leftover OB
    // (< 0 on miss, >= 0 on hit). Also decays victim's current_parry, triggers riposte
    // on parry, and checks weapon grip.
    // Bug: indexes m_world[victim->in_room] without checking for NOWHERE (-1).
    double offense_if_weapon_hits(char_data* attacker, char_data* victim, bool hit_accurate);

    // Returns the OB penalty applied to attacker when victim has AFF_EVASION (0.0 otherwise).
    double get_evasion_malus(const char_data& attacker, const char_data& victim);

    // Computes hit damage (including find-weakness and rush bonuses) and passes it to
    // apply_weapon_damage().
    void on_weapon_hit(char_data* attacker, char_data* victim, bool hit_accurate, double remaining_ob);

    // Picks a bodypart hit location, applies armor reduction, calls apply_damage(),
    // and checks attacker's weapon grip if damage > 0.
    void apply_weapon_damage(char_data* attacker, const char_data* victim, double damage);
    // Stub intended to apply damage and report whether victim died; always returns false.
    bool apply_damage(const char_data* attacker, const char_data* victim, double damage, int attack_type, int hit_location);

private:
    // Returns true if a PC riposter succeeds a riposte roll after parrying.
    bool does_victim_riposte(const char_data* attacker, const char_data* riposter);
    // Executes a riposte counter-attack.
    // Bug: passes attacker as actor and riposter as target to act() and apply_damage(..., 21).
    void do_riposte(char_data* attacker, char_data* riposter);
    // Chance to drain energy when wielding a one-handed weapon (bulk <= 4) two-handed.
    void check_grip(char_data* character, const obj_data* weapon);

    // Returns base weapon (or barehanded) damage for attacker, halved for NPCs.
    double calculate_weapon_damage(const char_data& attacker);
    // Maps attacker's wielded weapon or NPC attack type to a TYPE_* hit constant.
    int get_weapon_skill_type(const char_data& attacker);
    // Computes scaled hit damage from weapon damage, accuracy, remaining OB, and strength.
    double calculate_hit_damage(const char_data& attacker, bool hit_accurate, double weapon_damage, double remaining_ob);

    // Returns true if a PC attacker procs a find-weakness 1.5x damage multiplier.
    bool does_find_weakness(const char_data& attacker);
    // Returns true if a PLRSPEC_WILD attacker procs a 10% rush 1.5x damage multiplier.
    bool does_rush(const char_data& attacker);

    // Reduces damage by victim's armor at hit_location (applying spear and smite rules).
    // Bug: checks hit_location > MAX_WEAR, allowing an out-of-bounds read at MAX_WEAR.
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
