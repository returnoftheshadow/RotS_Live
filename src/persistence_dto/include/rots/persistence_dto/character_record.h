#pragma once

#include "rots/domain_ids/domain_ids.h"
#include "rots/persistence_dto/color_settings.h"
#include "rots/persistence_dto/player_reference.h"
#include <cstdint>
#include <string>
#include <vector>

namespace rots::persistence_dto {

// Durable character identity and progression without live entity pointers.
struct CharacterRecord {
    // One ability block, before or after temporary modifiers.
    struct Abilities {
        std::int32_t strength = 0; // Strength.
        std::int32_t learning = 0; // Learning.
        std::int32_t intelligence = 0; // Intelligence.
        std::int32_t will = 0; // Will.
        std::int32_t dexterity = 0; // Dexterity.
        std::int32_t constitution = 0; // Constitution.
        std::int32_t hit = 0; // Health.
        std::int32_t mana = 0; // Mana.
        std::int32_t move = 0; // Movement.
    };

    // Currency, combat and regeneration state.
    struct Points {
        std::vector<std::int32_t> bodypart_hit = std::vector<std::int32_t>(11); // Body part hit points.
        std::int32_t gold = 0; // Carried currency.
        std::int32_t experience = 0; // Total experience.
        std::int32_t spirit = 0; // Spirit points.
        std::int32_t mana_regen = 0; // Mana regeneration.
        std::int32_t health_regen = 0; // Health regeneration.
        std::int32_t move_regen = 0; // Movement regeneration.
        std::int32_t offense = 0; // Offensive bonus.
        std::int32_t damage = 0; // Damage bonus.
        std::int32_t energy_regen = 0; // Energy regeneration.
        std::int32_t parry = 0; // Parry bonus.
        std::int32_t dodge = 0; // Dodge bonus.
        std::int32_t encumbrance = 0; // Worn weight penalty.
        std::int32_t willpower = 0; // Willpower bonus.
        std::int32_t spell_pen = 0; // Spell penetration.
        std::int32_t spell_power = 0; // Spell power.
    };

    // A saved effect without live links.
    struct Affect {
        std::int32_t type = 0; // Effect identifier.
        std::int32_t duration = 0; // Ticks remaining.
        std::int32_t time_phase = 0; // Tick phase.
        std::int32_t modifier = 0; // Magnitude.
        std::int32_t location = 0; // Attribute code.
        std::int32_t counter = 0; // Effect counter.
        std::int32_t effect_modifier = 0; // Secondary modifier.
        std::vector<std::string> flags; // Named effects.
        std::string source_element { }; // Exact source token for matching edits within this document.
    };

    // Progress in one profession.
    struct Profession {
        std::int32_t level = 0; // Attained rank.
        std::int32_t points = 0; // Allocated profession points.
        std::int32_t coeff = 0; // Current allocation coefficient.
        std::int64_t experience = 0; // Accumulated experience.
    };

    std::uint32_t schema_version = 1; // Character JSON revision.
    domain_ids::PersistentId persistent_id { 0u }; // Zero until assigned.
    std::string name; // Roster name.
    std::string title; // Display title.
    std::string description; // Authored description.
    domain_ids::RoomVnum load_room { -1 }; // Authored entry room or unresolved sentinel.
    std::int32_t race = 0; // Playable race code.
    std::int32_t level = 0; // Overall level.
    std::int64_t last_logon = 0; // Unix seconds.
    std::vector<Profession> professions = std::vector<Profession>(4); // Mage, mystic, ranger, warrior.
    std::vector<std::int32_t> skills = std::vector<std::int32_t>(256); // Knowledge by saved skill number.
    std::vector<std::int32_t> talks = std::vector<std::int32_t>(3); // Spoken language proficiency.
    Abilities temporary_abilities; // Modified attributes.
    Abilities rolled_abilities; // Base attributes.
    Points points; // Persisted combat and resource state.
    std::int32_t sex = 0; // Sex code.
    std::int32_t bodytype = 0; // Body plan.
    std::int32_t language = 0; // Language code.
    std::int32_t hometown = 0; // Starting town.
    std::int32_t weight = 0; // Body weight.
    std::int32_t height = 0; // Body height.
    std::int32_t alignment = 0; // Moral alignment.
    std::int32_t mini_level = 0; // Progress within level.
    std::int32_t max_mini_level = 0; // Highest attained progress.
    std::int32_t spells_to_learn = 0; // Practice sessions.
    std::int32_t rerolls = 0; // Rerolls used.
    std::int32_t wimp_level = 0; // Automatic flight threshold.
    std::int32_t freeze_level = 0; // Frozen level.
    std::int32_t raw_perception = 0; // Base perception.
    std::int32_t perception = 0; // Current perception.
    std::int32_t morale = 0; // Current morale.
    PlayerReference owner { domain_ids::PersistentId { 0u } }; // Owner player ID or old negative code.
    std::int32_t leg_encumbrance = 0; // Leg weight penalty.
    std::int32_t rp_flag = 0; // Roleplay flag.
    std::int32_t tactics = 3; // Combat tactics.
    std::int32_t shooting = 2; // Shooting style.
    std::int32_t casting = 2; // Casting style.
    std::int32_t specialization = 0; // Profession specialty.
    std::int32_t played_seconds = 0; // Time played.
    std::int32_t retired_on = 0; // Retirement date.
    std::int32_t drunk = 0; // Intoxication.
    std::int32_t full = 0; // Satiety.
    std::int32_t thirst = 0; // Thirst.
    std::int64_t birth = 0; // Creation time.
    std::int64_t will_teach = 0; // Teaching mask.
    std::int64_t color_mask = 0; // Enabled color categories.
    bool two_handed = false; // Grip state.
    ColorSettings colors; // Nondefault color slots.
    std::vector<std::string> player_flags; // Named character attributes.
    std::vector<std::string> preference_flags; // Named preferences.
    std::vector<std::string> affected_flags; // Combined status effects.
    std::vector<std::string> hide_flags; // Concealment flags.
    std::vector<Affect> affects; // Active effects in file order.
    std::string source_json; // Original bytes for lossless saves and localized edits.
};

} // namespace rots::persistence_dto
