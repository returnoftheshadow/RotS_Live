#pragma once

#include "structs.h"

namespace player_spec {
// Evaluates PS_WildFighting specialization bonuses, rush procs, and low-health frenzy.
class wild_fighting_handler {
public:
    // Snapshots specialization, tactics, and health for non-null in_character.
    // Bug: divides by max_health without checking max_health == 0.
    wild_fighting_handler(char_data* in_character);

    // Restores 10% of missing HP on a qualifying kill while in TACTICS_BERSERK.
    // Bug: adds (max_health - current_health) * 0.1f, reducing HP if current_health > max_health.
    void on_unit_killed(const char_data* victim);
    // Updates cached health and triggers on_enter_rage() when crossing down to <= 45% HP.
    // Bug: divides by max_health without checking max_health == 0.
    void update_health(int new_value);
    // Updates cached tactics and triggers on_enter_rage() if health_percentage <= 45%.
    void update_tactics(int new_value);

    // Rolls for a rush proc (+50% damage) and records rush damage in current_spec_info.
    // Bug: dereferences current_spec_info as wild_fighting_data* without checking for null.
    int do_rush(int starting_damage) const;

    // Returns 1.33f when in TACTICS_BERSERK at <= 25% HP, else 1.0f.
    // Bug: omits spec != PS_WildFighting, granting 1.33x to any berserk character at <= 25% HP.
    float get_wild_swing_damage_multiplier() const;
    // Returns true when spec is PS_WildFighting, tactics is TACTICS_BERSERK, and HP <= 45%.
    bool has_bonus_attack_speed() const;
    // Returns berserk attack speed multiplier (1.15f at 45% HP up to 1.59f at 1% HP, else 1.0f).
    float get_attack_speed_multiplier() const;

    // Broadcasts battle-frenzy messages to character and room.
    void on_enter_rage();

private:
    // Returns rush proc probability based on tactics (0.15 berserk, 0.10 aggressive, 0.05 normal).
    float get_rush_chance() const;

    // Non-owning pointer to the character being evaluated.
    char_data* character = nullptr;
    // Cached specialization of character at construction.
    game_types::player_specs spec;
    // Cached tactics value of character.
    int tactics = -1;
    // Cached base maximum hit points of character.
    int max_health = 0;
    // Cached current hit points of character.
    int current_health = 0;
    // Ratio current_health / max_health.
    float health_percentage = 0.0f;
};

// Evaluates PS_WeaponMaster specialization bonuses and weapon-type procs for a character.
class weapon_master_handler {
public:
    // Constructs a handler for non-null in_character using its currently wielded weapon.
    weapon_master_handler(char_data* in_character);
    // Constructs a handler for non-null in_character and an explicit weapon (may be null).
    weapon_master_handler(char_data* in_character, const obj_data* in_weapon);

    // Returns 1.15f for piercing or whipping weapons with PS_WeaponMaster, else 1.0f.
    float get_attack_speed_multiplier() const;
    // Returns starting_damage with a +15% bonus for cleaving or flailing weapons.
    int get_total_damage(int starting_damage) const;
    // For cleaving weapons, rolls for a 50% chance to reroll damage_roll and keep the higher value.
    int do_on_damage_rolled(int damage_roll, char_data* victim);
    // Returns true when a flail or whip procs to bypass victim's equipped shield.
    bool ignores_shields(char_data* victim);
    // Returns true when a piercing weapon procs (25%) to ignore victim's armor.
    // Bug: no victim null check (unlike ignores_shields()); act()'s $N then dereferences it for a
    // linked attacker.
    bool ignores_armor(char_data* victim);
    // Returns true when a stabbing weapon procs (50%) to punch through victim's armor.
    // Bug: no victim null check (unlike ignores_shields()); act()'s $N then dereferences it for a
    // linked attacker.
    bool does_spear_proc(char_data* victim);
    // Restores ENE_TO_HIT / 2 energy to character when does_sword_proc() triggers.
    void regain_energy(char_data* victim);
    // Applies bludgeon energy drain or smiting SPELL_HAZE proc after damage is dealt.
    // Bug: dereferences victim without checking victim != nullptr.
    void do_on_damage_dealt(int damage, char_data* victim);
    // Returns flat OB bonus (+10 bludgeon/smiting, +5 slashing, else 0).
    int get_bonus_OB() const;
    // Returns flat PB bonus (+10 stabbing, +5 slashing, else 0).
    int get_bonus_PB() const;
    // Writes score-sheet mastery text into message_buffer; returns bytes written (0 if none).
    // Bug: prints "renders armor useless" for WT_WHIPPING even though whipping procs
    // ignores_shields().
    int append_score_message(char* message_buffer) const;

private:
    // Returns true when a slashing weapon procs (40%) for regain_energy().
    bool does_sword_proc() const;

    // Non-owning pointer to the character being evaluated.
    char_data* character = nullptr;
    // Non-owning pointer to the weapon being evaluated (may be null).
    const obj_data* weapon = nullptr;
    // Cached specialization of character at construction.
    game_types::player_specs spec;
    // Wielded weapon type, or WT_UNUSED_1 (no mastery bonus) when unarmed or non-weapon.
    game_types::weapon_type weapon_type = game_types::WT_UNUSED_1;
};

// Evaluates PS_BattleMage specialization bonuses, spell preparation, and interruption checks.
class battle_mage_handler {
public:
    // Snapshots specialization, tactics, and mage/warrior levels for non-null in_character.
    battle_mage_handler(const char_data* in_character);
    // Returns spell_pen plus (tactics / 2) + (mage_level / 12) for battle mages.
    int get_bonus_spell_pen(int spell_pen) const;
    // Returns spell_power plus (tactics / 2) + (mage_level / 12) for battle mages.
    int get_bonus_spell_power(int spell_power) const;
    // Returns true if a physical interruption cancels casting (always true for non-battle-mages).
    bool does_spell_get_interrupted() const;
    // Returns true if worn armor causes casting to fail (always true for non-battle-mages).
    bool does_armor_fail_spell() const;
    // Returns false for battle mages (they cannot prepare spells), true otherwise.
    bool can_prepare_spell() const;
    // Returns true if a mental attack interrupts casting (always true for non-battle-mages).
    bool does_mental_attack_interrupt_spell() const;

private:
    // Unused private field (never assigned or read).
    char_data* character = nullptr;
    // True if the character's specialization is PS_BattleMage.
    bool is_battle_spec = false;
    // Cached tactics value of the character.
    int tactics = 0;
    // Cached PROF_MAGE level of the character.
    int mage_level = 0;
    // Cached PROF_WARRIOR level of the character.
    int warrior_level = 0;
    // Base chance (0.25) to resist spell interruption or armor failure.
    const float base_chance = 0.25;
};

} // namespace player_spec
