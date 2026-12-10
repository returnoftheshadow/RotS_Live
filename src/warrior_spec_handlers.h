#pragma once

#include "structs.h"

namespace player_spec {
// Evaluates wild-fighting specialization bonuses, rush procs, and low-health frenzy.
class wild_fighting_handler {
public:
    // Snapshots specialization, tactics, and health for non-null in_character.
    wild_fighting_handler(char_data* in_character);

    // Applies wild-fighting kill recovery effects when the character kills non-null victim.
    void on_unit_killed(const char_data* victim);
    // Updates cached health and triggers battle frenzy if entering low-health state.
    void update_health(int new_value);
    // Updates cached tactics and triggers battle frenzy if applicable.
    void update_tactics(int new_value);

    // Evaluates a rush proc for starting_damage and returns the resulting damage.
    int do_rush(int starting_damage) const;

    // Returns the wild-swing damage multiplier (1.0f when inactive).
    float get_wild_swing_damage_multiplier() const;
    // Returns true if the character currently qualifies for bonus attack speed.
    bool has_bonus_attack_speed() const;
    // Returns the wild-fighting attack speed multiplier (1.0f when inactive).
    float get_attack_speed_multiplier() const;

    // Announces battle frenzy to the character and room.
    void on_enter_rage();

private:
    // Returns the current rush proc probability.
    float get_rush_chance() const;

    char_data* character = nullptr;
    game_types::player_specs spec;
    int tactics = -1;
    int max_health = 0;
    int current_health = 0;
    float health_percentage = 0.0f;
};

// Wraps a character pointer and evaluates weapon-master specialization bonuses and procs.
class weapon_master_handler {
public:
    // Constructs a handler for non-null in_character using their currently wielded weapon.
    weapon_master_handler(char_data* in_character);
    // Constructs a handler for non-null in_character and an explicit weapon (may be null).
    weapon_master_handler(char_data* in_character, const obj_data* in_weapon);

    // Returns the weapon-master attack speed multiplier (1.0f when inactive).
    float get_attack_speed_multiplier() const;
    // Applies weapon-master bonus damage to starting_damage and returns the result.
    int get_total_damage(int starting_damage) const;
    // Applies any weapon-master damage-roll proc and returns the effective roll.
    int do_on_damage_rolled(int damage_roll, char_data* victim);
    // Returns true if a weapon-master proc bypasses victim's shield.
    bool ignores_shields(char_data* victim);
    // Returns true if a weapon-master proc bypasses victim's armor (requires non-null victim).
    bool ignores_armor(char_data* victim);
    // Returns true if a spear armor-piercing proc triggers against non-null victim.
    bool does_spear_proc(char_data* victim);
    // Applies any weapon-master momentum energy regain after striking victim.
    void regain_energy(char_data* victim);
    // Applies post-damage weapon-master procs against non-null victim.
    void do_on_damage_dealt(int damage, char_data* victim);
    // Returns the flat offensive bonus granted by weapon mastery (0 if none).
    int get_bonus_OB() const;
    // Returns the flat parry bonus granted by weapon mastery (0 if none).
    int get_bonus_PB() const;
    // Writes score-sheet mastery text into message_buffer; returns bytes written (0 if none).
    int append_score_message(char* message_buffer) const;

private:
    // Rolls for the slashing momentum proc used by regain_energy().
    bool does_sword_proc() const;

    char_data* character = nullptr;
    const obj_data* weapon = nullptr;
    game_types::player_specs spec;
    // The wielded weapon's type; WT_UNUSED_1, which no mastery bonus names, when nothing or a
    // non-weapon is wielded.
    game_types::weapon_type weapon_type = game_types::WT_UNUSED_1;
};

// Evaluates battle-mage specialization bonuses, spell preparation, and interruption checks.
class battle_mage_handler {
public:
    // Snapshots specialization, tactics, and class levels for non-null in_character.
    battle_mage_handler(const char_data* in_character);
    // Returns spell_pen adjusted for battle-mage specialization bonuses.
    int get_bonus_spell_pen(int spell_pen) const;
    // Returns spell_power adjusted for battle-mage specialization bonuses.
    int get_bonus_spell_power(int spell_power) const;
    // Returns true if a physical interruption cancels the character's casting.
    bool does_spell_get_interrupted() const;
    // Returns true if worn armor causes the character's spell to fail.
    bool does_armor_fail_spell() const;
    // Returns true if the character is allowed to prepare spells.
    bool can_prepare_spell() const;
    // Returns true if a mental attack interrupts the character's casting.
    bool does_mental_attack_interrupt_spell() const;

private:
    // Unused private field.
    char_data* character = nullptr;
    bool is_battle_spec = false;
    int tactics = 0;
    int mage_level = 0;
    int warrior_level = 0;
    const float base_chance = 0.25;
};

} // namespace player_spec
