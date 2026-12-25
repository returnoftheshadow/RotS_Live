#ifndef ROTS_CLASS_CATALOG_SKILL_CATALOG_H
#define ROTS_CLASS_CATALOG_SKILL_CATALOG_H

#include <cstddef>
#include <optional>
#include <string_view>

namespace rots::class_catalog {

// Total number of saved skill slots in a character record.
inline constexpr std::size_t MAX_SKILLS = 256;

// Total number of character specializations indexed from 0.
inline constexpr int SPECIALIZATION_COUNT = 20;

// Character level thresholds for mortal cap, immortal promotion, and implementor.
inline constexpr int LEVEL_MAX = 30;
inline constexpr int LEVEL_IMMORT = 91;
inline constexpr int LEVEL_IMPL = 100;

// Canonical skill, spell, and specialization slot indices.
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
    // Canonical lower-case slug key used in serialized character records, empty for unused slots.
    std::string_view file_key;
    // Owning profession (PROFESSION_GENERAL through PROFESSION_WARRIOR).
    int profession = 0;
    // Minimum level associated with the skill.
    int level = 0;
    // Practice-difficulty divisor controlling how fast sessions raise knowledge (defaults to 10).
    int learn_diff = 10;
};

// Returns the immutable metadata for skill slot index, or nullptr if out of range.
[[nodiscard]] const SkillEntry* skill_at(int index);

// Returns the display name for skill slot index, or an empty view if out of range or unused.
[[nodiscard]] std::string_view skill_name(int index);

// Returns the lowest skill index whose exact file_key matches key among named skills, or
// std::nullopt if none matches. Empty keys and unnamed slots are never matched.
[[nodiscard]] std::optional<int> find_skill_index_for_file_key(std::string_view key);

// Returns the specialization name for specialization (0 to SPECIALIZATION_COUNT - 1), or an empty
// view if out of range.
[[nodiscard]] std::string_view specialization_name(int specialization);

// Resolves a specialization name (ASCII case-insensitive) to its specialization index, or
// std::nullopt if unknown.
[[nodiscard]] std::optional<int> find_specialization_named(std::string_view name);

} // namespace rots::class_catalog

#endif
