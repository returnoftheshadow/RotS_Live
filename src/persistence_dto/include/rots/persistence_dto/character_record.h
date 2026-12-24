#ifndef ROTS_PERSISTENCE_DTO_CHARACTER_RECORD_H
#define ROTS_PERSISTENCE_DTO_CHARACTER_RECORD_H

#include "rots/domain_ids/domain_ids.h"
#include "rots/persistence_dto/color_settings.h"
#include "rots/persistence_dto/player_reference.h"
#include <cstdint>
#include <string>
#include <vector>

namespace rots::persistence_dto {

// One saved player character, apart from its inventory.
struct CharacterRecord {
    // One ability block, before or after temporary modifiers.
    struct Abilities {
        std::int32_t strength = 0; // Physical strength score, limited to a signed byte.
        std::int32_t learning = 0; // Learning capacity score, limited to a signed byte.
        std::int32_t intelligence = 0; // Mental acuity score, limited to a signed byte.
        std::int32_t will = 0; // Willpower attribute score, limited to a signed byte.
        std::int32_t dexterity = 0; // Agility and coordination score, limited to a signed byte.
        std::int32_t constitution = 0; // Stamina and durability score, limited to a signed byte.
        std::int32_t hit = 0; // Hit point pool.
        std::int32_t mana = 0; // Mana point pool.
        std::int32_t move = 0; // Movement point pool.
    };

    // Currency, combat and regeneration state.
    struct Points {
        // Hit points of each body part, 0-255.
        std::vector<std::int32_t> bodypart_hit = std::vector<std::int32_t>(11);
        std::int32_t gold = 0; // Copper coins carried.
        std::int32_t experience = 0; // Total experience points earned.
        std::int32_t spirit = 0; // Available spirit points.
        std::int32_t mana_regen = 0; // Bonus mana regeneration from gear and effects; may be negative.
        std::int32_t health_regen = 0; // Bonus health regeneration from gear and effects; may be negative.
        std::int32_t move_regen = 0; // Bonus movement regeneration from gear and effects; may be negative.
        std::int32_t offense = 0; // Offensive combat bonus at normal tactics.
        std::int32_t damage = 0; // Damage bonus at normal tactics.
        std::int32_t energy_regen = 0; // Rate attack energy returns; higher attacks faster.
        std::int32_t parry = 0; // Parry defense bonus at normal tactics.
        std::int32_t dodge = 0; // Dodge defense bonus at normal tactics.
        std::int32_t encumbrance = 0; // Encumbrance from worn gear; raises skill penalties.
        std::int32_t willpower = 0; // Strength in mental combat.
        std::int32_t spell_pen = 0; // Bonus to spell penetration.
        std::int32_t spell_power = 0; // Bonus to spell power.
    };

    // One spell or skill effect active when the character was saved.
    struct Affect {
        std::int32_t type = 0; // Skill or spell number, 0-255.
        std::int32_t duration = 0; // Ticks remaining; negative for permanent.

        // Update phase in which the effect was cast; all but fast effects tick only in that phase.
        std::int32_t time_phase = 0;

        std::int32_t modifier = 0; // Amount applied to location; for APPLY_RESIST, a RESIST_* kind.
        std::int32_t location = 0; // APPLY_* code of the changed attribute.
        std::int32_t counter = 0; // Extra count some effects keep, such as maul stacks.
        std::int32_t effect_modifier = 0; // Percentage strength of a resistance; 0 when unused.
        std::vector<std::string> flags; // Names of the AFF_* bits this effect sets.
        std::string source_element { }; // This element's JSON as read; empty for a new one.
    };

    // Progress in one profession.
    struct Profession {
        std::int32_t level = 0; // Attained rank.
        std::int32_t points = 0; // Points spent on the profession; matches coeff unless one is 0.
        std::int32_t coeff = 0; // Points spent on the profession; matches points unless one is 0.
        std::int64_t experience = 0; // Accumulated experience.
    };

    std::uint32_t schema_version = 1; // Character JSON revision.
    domain_ids::PersistentId persistent_id { 0u }; // Zero until assigned.
    std::string name; // Character's saved name.
    std::string title; // Title displayed after the character's name.
    std::string description; // Text shown when another player inspects the character.
    domain_ids::RoomVnum load_room { -1 }; // Room saved for the next login; -1 for none.
    std::int32_t race = 0; // RACE_* code.
    std::int32_t level = 0; // Overall level.
    std::int64_t last_logon = 0; // Unix seconds.

    // Mage, mystic, ranger, warrior.
    std::vector<Profession> professions = std::vector<Profession>(4);

    // Knowledge by saved skill number.
    std::vector<std::int32_t> skills = std::vector<std::int32_t>(256);

    // Proficiency in animal, human and orcish speech, in that order.
    std::vector<std::int32_t> talks = std::vector<std::int32_t>(3);

    Abilities temporary_abilities; // Current scores and pools.
    Abilities rolled_abilities; // Permanent base scores and pools.
    Points points; // Persisted combat and resource state.
    std::int32_t sex = 0; // 0 neutral, 1 male, 2 female.
    std::int32_t bodytype = 0; // Index into the server's hit-location table.
    std::int32_t language = 0; // Skill number of the spoken language (121-123); 0 for common.
    std::int32_t hometown = 0; // Home town number, shown by the immortal stat command.
    std::int32_t weight = 0; // Hundredths of a pound.
    std::int32_t height = 0; // Centimeters.
    std::int32_t alignment = 0; // -1000 to 1000; good from 100, evil from -100.
    std::int32_t mini_level = 0; // Progress in hundredths of a level.
    std::int32_t max_mini_level = 0; // Highest mini-level progress ever attained.
    std::int32_t spells_to_learn = 0; // Practice sessions left.
    std::int32_t rerolls = 0; // Stat rerolls used.
    std::int32_t wimp_level = 0; // Flee below this many hit points; 0 never flees.
    std::int32_t freeze_level = 0; // Level of the immortal who last froze the character.
    // Total perception; may lie outside 0-100 (-1 means use the race's value).
    std::int32_t raw_perception = 0;
    // Perception in use, kept at a racial minimum by the insight spell; may lie outside 0-100 (-1
    // means use the race's value), and the server limits it when reading it for use.
    std::int32_t perception = 0;
    std::int32_t morale = 0; // Legacy morale value preserved for round-trip compatibility.

    // Owner player ID or old negative code.
    PlayerReference owner { domain_ids::PersistentId { 0u } };

    // Leg encumbrance from worn gear; raises movement cost and lowers dodge.
    std::int32_t leg_encumbrance = 0;

    std::int32_t rp_flag = 0; // Roleplay bits, set by immortals.
    std::int32_t tactics = 3; // TACTICS_*: 1 defensive to 5 berserk.
    std::int32_t shooting = 2; // SHOOTING_* speed: 1 slow, 2 normal, 3 fast.
    std::int32_t casting = 2; // CASTING_* speed: 1 slow, 2 normal, 3 fast.
    std::int32_t specialization = 0; // PLRSPEC_* number; 0 for none.
    std::int32_t played_seconds = 0; // Total seconds played.
    std::int32_t retired_on = 0; // Unix seconds at retirement; 0 when not retired.
    std::int32_t drunk = 0; // Intoxication level falling toward 0 (sober); -1 never changes.
    std::int32_t full = 0; // Satiation level falling toward 0 (hungry); -1 never changes.
    std::int32_t thirst = 0; // Hydration level falling toward 0 (thirsty); -1 never changes.
    std::int64_t birth = 0; // Unix seconds at creation.

    // Races a guildmaster teaches, bit N for race N; unused for players.
    std::int64_t will_teach = 0;

    // Legacy palette packed 3 bits per slot for the first 10 color slots; 0 when unused.
    std::int64_t color_mask = 0;

    bool two_handed = false; // True when a weapon was wielded two-handed.
    ColorSettings colors; // Nondefault color slots.
    std::vector<std::string> player_flags; // Names of the set PLR_* bits.
    std::vector<std::string> preference_flags; // Names of the set PRF_* bits.
    std::vector<std::string> affected_flags; // Every flag named by an entry in affects.
    std::vector<std::string> hide_flags; // Names of the set HIDING_* bits.
    std::vector<Affect> affects; // Active effects in file order.
    std::string source_json; // The whole document as read; empty for a new record.
};

} // namespace rots::persistence_dto

#endif
