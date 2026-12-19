#ifndef ROTS_CLASS_CATALOG_SKILL_CATALOG_H
#define ROTS_CLASS_CATALOG_SKILL_CATALOG_H

#include <cstddef>
#include <optional>
#include <string_view>

namespace rots::class_catalog {

// Total number of saved skill slots in a character record.
inline constexpr std::size_t MAX_SKILLS = 256;

// Number of character specializations (PLRSPEC_* / PS_Count).
inline constexpr int SPECIALIZATION_COUNT = 20;

// Level bounds shared by fixture parsing and character progression.
inline constexpr int LEVEL_MAX = 30;
inline constexpr int LEVEL_IMMORT = 91;
inline constexpr int LEVEL_IMPL = 100;

// Key skill and specialization indices referenced by progression rules.
inline constexpr int SKILL_NATURAL_ATTACK = 7;
inline constexpr int SKILL_WEAPON_MASTERY = 10;
inline constexpr int SKILL_STEALTH = 31;
inline constexpr int SKILL_TRAVELLING = 39;
inline constexpr int SPELL_BLINK = 76;
inline constexpr int SPECIALIZATION_DEFENDER = 14;

// Immutable metadata for one skill slot.
struct SkillEntry {
    // Display name as the game spells it, empty for unused slots.
    std::string_view name;
    // Exact lower-case slug key used in character JSON and fixture specs, empty for unused slots.
    std::string_view file_key;
    // Owning profession (PROFESSION_GENERAL through PROFESSION_WARRIOR).
    int profession = 0;
    // Minimum level associated with the skill.
    int level = 0;
    // Practice-difficulty divisor (10 when omitted in legacy tables).
    int learn_diff = 10;
};

// Returns the immutable metadata for skill slot index, or nullptr if out of range.
[[nodiscard]] const SkillEntry *skill_at(int index);

// Returns the display name for skill slot index, or an empty view if out of range or unused.
[[nodiscard]] std::string_view skill_name(int index);

// Returns the lowest skill index whose exact file_key matches key among named skills, or -1 if
// none matches. Empty keys and unnamed slots are never matched.
[[nodiscard]] int find_skill_index_for_file_key(std::string_view key);

// Returns the specialization name for specialization (0 to SPECIALIZATION_COUNT - 1), or an empty
// view if out of range.
[[nodiscard]] std::string_view specialization_name(int specialization);

// Resolves a specialization name (ASCII case-insensitive) to its PLRSPEC_* index.
[[nodiscard]] std::optional<int> find_specialization_named(std::string_view name);

} // namespace rots::class_catalog

#endif
