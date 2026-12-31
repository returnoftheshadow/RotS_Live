#include "character_schema_rules.h"
#include "character_names.h"
#include "rots/storage_keys/identity.h"
#include "value_rules.h"
#include <cstddef>
#include <cstdint>

namespace rots::persistence_codec::detail {
using namespace persistence_dto;
namespace {
    // True when record's scalars and text fit the saved widths and lengths.
    [[nodiscard]] bool validate_scalars(const CharacterRecord& record) noexcept
    {
        if (record.schema_version != CHARACTER_SCHEMA_VERSION) {
            return false;
        }

        if (!storage_keys::valid_character_name(record.name)) {
            return false;
        }

        if (record.name.size() > MAX_CHARACTER_NAME_LENGTH || record.title.size() >= TITLE_LIMIT
            || record.description.size() >= DESCRIPTION_LIMIT) {
            return false;
        }

        if (!has_no_null_byte(record.name)) {
            return false;
        }

        if (!has_no_null_byte(record.title)) {
            return false;
        }

        if (!has_no_null_byte(record.description)) {
            return false;
        }

        if (!byte_range(record.race) || !byte_range(record.sex) || !byte_range(record.bodytype)) {
            return false;
        }

        if (!byte_range(record.language) || !byte_range(record.level) || !byte_range(record.rerolls)) {
            return false;
        }

        if (!byte_range(record.freeze_level) || !fits_short(record.hometown)) {
            return false;
        }

        if (!fits_int32(record.birth) || !fits_int32(record.last_logon)) {
            return false;
        }

        if (!fits_int32(record.will_teach) || !fits_int32(record.color_mask)) {
            return false;
        }

        if (!valid_player_reference(record.owner)) {
            return false;
        }

        return record.tactics >= MIN_TACTICS && record.tactics <= MAX_TACTICS
            && record.shooting >= MIN_SHOOTING && record.shooting <= MAX_SHOOTING
            && record.casting >= MIN_CASTING && record.casting <= MAX_CASTING
            && record.specialization >= 0 && record.specialization < SPECIALIZATION_LIMIT;
    }

    // True when abilities fit the saved signed-byte and short widths.
    [[nodiscard]] bool validate_abilities(const CharacterRecord::Abilities& abilities) noexcept
    {
        if (!signed_byte(abilities.strength) || !signed_byte(abilities.learning)) {
            return false;
        }

        if (!signed_byte(abilities.intelligence) || !signed_byte(abilities.will)) {
            return false;
        }

        if (!signed_byte(abilities.dexterity) || !signed_byte(abilities.constitution)) {
            return false;
        }

        if (!fits_short(abilities.mana)) {
            return false;
        }

        return fits_short(abilities.move);
    }

    // True when points has every bodypart and fits the saved widths.
    [[nodiscard]] bool validate_points(const CharacterRecord::Points& points) noexcept
    {
        if (points.bodypart_hit.size() != BODYPART_HIT_COUNT) {
            return false;
        }

        for (const std::int32_t hit_value : points.bodypart_hit) {
            if (!byte_range(hit_value)) {
                return false;
            }
        }

        if (!fits_short(points.offense) || !fits_short(points.damage)) {
            return false;
        }

        if (!fits_short(points.energy_regen) || !fits_short(points.parry)) {
            return false;
        }

        if (!fits_short(points.dodge) || !fits_short(points.encumbrance)) {
            return false;
        }

        if (!fits_short(points.willpower) || !fits_short(points.spell_pen)) {
            return false;
        }

        return fits_short(points.spell_power);
    }

    // True when record has every profession, each experience fits 32 bits, and points and coeff
    // agree whenever both are set.
    [[nodiscard]] bool validate_professions(const CharacterRecord& record) noexcept
    {
        if (record.professions.size() != PROFESSION_COUNT) {
            return false;
        }

        for (const CharacterRecord::Profession& profession : record.professions) {
            if (!fits_int32(profession.experience)) {
                return false;
            }

            if (profession.points != 0 && profession.coeff != 0
                && profession.points != profession.coeff) {
                return false;
            }
        }

        return true;
    }

    // True when every flag name is known and affected_flags is the union of the affects' flags.
    [[nodiscard]] bool validate_flags_and_affects(const CharacterRecord& record)
    {
        std::uint32_t ignored_mask = 0;
        std::uint32_t saved_affected_mask = 0;
        if (!valid_flags(record.player_flags, PLAYER_FLAGS, ignored_mask)) {
            return false;
        }

        if (!valid_flags(record.preference_flags, PREFERENCE_FLAGS, ignored_mask)) {
            return false;
        }

        if (!valid_flags(record.affected_flags, AFFECTED_FLAGS, saved_affected_mask)) {
            return false;
        }

        if (!valid_flags(record.hide_flags, HIDE_FLAGS, ignored_mask)) {
            return false;
        }

        if (record.affects.size() > MAX_CHARACTER_AFFECTS) {
            return false;
        }

        std::uint32_t combined_affected_mask = 0;
        for (const CharacterRecord::Affect& affect : record.affects) {
            std::uint32_t affect_mask = 0;
            if (!byte_range(affect.time_phase) || !byte_range(affect.type)) {
                return false;
            }

            if (!fits_short(affect.modifier) || !fits_short(affect.location)) {
                return false;
            }

            if (!fits_short(affect.counter)) {
                return false;
            }

            if (!valid_flags(affect.flags, AFFECTED_FLAGS, affect_mask)) {
                return false;
            }

            combined_affected_mask |= affect_mask;
        }

        return combined_affected_mask == saved_affected_mask;
    }

    // True when color holds a normalized ColorValue. A default channel saves no value, so any
    // value is accepted for it.
    [[nodiscard]] bool validate_color_value(const ColorValue& color) noexcept
    {
        if (color.mode == "default") {
            return true;
        }

        if (color.mode == "ansi16") {
            return color.value >= 0 && color.value <= MAX_ANSI16_COLOR_VALUE;
        }

        if (color.mode == "truecolor") {
            if (!byte_range(color.red) || !byte_range(color.green) || !byte_range(color.blue)) {
                return false;
            }

            return color.value >= 0 && color.value <= MAX_ANSI16_COLOR_VALUE;
        }

        return false;
    }

    // True when every color slot is known and both of its channels are valid.
    [[nodiscard]] bool validate_colors(const CharacterRecord& record) noexcept
    {
        for (const std::pair<const std::string, ColorSetting>& color_entry : record.colors) {
            if (!known_color_key(color_entry.first)) {
                return false;
            }

            if (!validate_color_value(color_entry.second.foreground)) {
                return false;
            }

            if (!validate_color_value(color_entry.second.background)) {
                return false;
            }
        }

        return true;
    }

    // True when record has every language and skill slot, each fits a byte, and the unnamed slot
    // is zero.
    [[nodiscard]] bool validate_proficiencies(const CharacterRecord& record) noexcept
    {
        if (record.talks.size() != LANGUAGE_SLOT_COUNT || record.skills.size() != SKILL_SLOT_COUNT
            || record.skills[UNNAMED_SKILL_SLOT] != 0) {
            return false;
        }

        for (const std::int32_t language_value : record.talks) {
            if (!byte_range(language_value)) {
                return false;
            }
        }

        for (const std::int32_t skill_value : record.skills) {
            if (!byte_range(skill_value)) {
                return false;
            }
        }

        return true;
    }
} // namespace

bool validate_character(const CharacterRecord& record)
{
    if (!validate_scalars(record)) {
        return false;
    }

    if (!validate_abilities(record.temporary_abilities)) {
        return false;
    }

    if (!validate_abilities(record.rolled_abilities)) {
        return false;
    }

    if (!validate_points(record.points)) {
        return false;
    }

    if (!validate_professions(record)) {
        return false;
    }

    if (!validate_flags_and_affects(record)) {
        return false;
    }

    if (!validate_colors(record)) {
        return false;
    }

    return validate_proficiencies(record);
}

} // namespace rots::persistence_codec::detail
