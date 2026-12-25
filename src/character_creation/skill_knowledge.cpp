#include "rots/character_creation/skill_knowledge.h"

#include "rots/class_catalog/profession_points.h"
#include "rots/class_catalog/race_traits.h"
#include "rots/class_catalog/skill_catalog.h"

#include <algorithm>
#include <cstdint>

namespace rots::character_creation {

namespace {

    constexpr int DEFAULT_DIFFICULTY = 10;
    constexpr int STARTER_KNOWLEDGE = 10;
    constexpr int SKILL_SWIMMING = 8;
    // The weapon skills are those below weapon mastery, apart from natural attacks and swimming.
    constexpr int WEAPON_SKILL_END = 10;

    bool gains_from_weapon_mastery(int skill)
    {
        return skill < WEAPON_SKILL_END && skill != class_catalog::SKILL_NATURAL_ATTACK
            && skill != SKILL_SWIMMING;
    }

    // Returns how much of a session counts, in thousandths. It falls below 0 when the skill's level
    // is far above what the coefficient supports.
    int session_strength(int coefficient, int level)
    {
        int strength = coefficient - level * (1000 - coefficient) / 30;
        if (level < 20) {
            strength = strength * (80 + level) / 100 + 200 - level * 10;
        }
        return std::min(1000, strength);
    }

    // Returns value squared as the server's 32-bit arithmetic gives it, wrapped when it overflows.
    std::int32_t wrapping_square(std::int64_t value)
    {
        const std::uint32_t low_bits = static_cast<std::uint32_t>(value);
        return static_cast<std::int32_t>(low_bits * low_bits);
    }

} // namespace

int knowledge_percent(const PracticedSkill& practiced)
{
    // Each weapon mastery session counts as three-eighths of a session in every weapon skill.
    std::int64_t practice = static_cast<std::int64_t>(practiced.practices) * 20;
    if (gains_from_weapon_mastery(practiced.skill)) {
        practice += static_cast<std::int64_t>(practiced.mastery_practices) * 20 * 3 / 8;
    }

    int strength = 1000;
    if (practiced.profession != class_catalog::PROFESSION_WARRIOR) {
        strength = session_strength(practiced.coefficient, practiced.level);
    }

    int difficulty = practiced.difficulty;
    if (difficulty == 0) {
        difficulty = DEFAULT_DIFFICULTY;
    }
    const std::int64_t missing = 1000 - practice * strength * 10 / (difficulty * 100);
    if (missing < 0) {
        return FULL_KNOWLEDGE;
    }
    const std::int32_t wrapped_square = wrapping_square(missing);
    return static_cast<std::uint8_t>((10000 - wrapped_square / 100) / 99);
}

bool is_native_language(int race, int skill)
{
    if (skill < class_catalog::LANGUAGE_ANIMAL || skill > class_catalog::LANGUAGE_ORC) {
        return false;
    }
    const int native_language = class_catalog::spoken_language(race);
    return race == class_catalog::RACE_GOD || skill == native_language;
}

int starter_knowledge(int race, int skill)
{
    const bool is_racial_skill
        = (race == class_catalog::RACE_URUK_LHUTH && skill == class_catalog::SPELL_BLINK)
        || (race == class_catalog::RACE_BEORNING && skill == class_catalog::SKILL_NATURAL_ATTACK);
    if (is_racial_skill) {
        return STARTER_KNOWLEDGE;
    }
    return 0;
}

} // namespace rots::character_creation
