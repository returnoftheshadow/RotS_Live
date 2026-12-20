#include "character_names.h"
#include "direct_json.h"
#include "object_schema_rules.h"
#include "rots/json/json_stream_reader.h"
#include "rots/json/json_writer.h"
#include "schema_stream_helpers.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string>
#include <string_view>

namespace rots::persistence_codec::detail {
using namespace persistence_dto;
using json::JsonStreamReader;
using json::JsonWriter;
using json::mark_member_seen;
namespace {
    // Invariant: every writer emits object members in strict ASCII lexicographical key order so
    // output matches render(schema(record)) + "\n" byte for byte.

    // Capacity hints only; std::string grows automatically if a record exceeds these estimates.
    constexpr std::size_t CHARACTER_BASE_HINT = 4096;
    constexpr std::size_t EDITED_OUTPUT_HEADROOM = 64;

    // Bit masks for CharacterRecord root members; color_mask and colors are optional on read.
    enum CharacterRootBit : std::uint32_t {
        ROOT_SCHEMA_VERSION = 1u << 0,
        ROOT_CHARACTER_NAME = 1u << 1,
        ROOT_TITLE = 1u << 2,
        ROOT_DESCRIPTION = 1u << 3,
        ROOT_IDENTITY = 1u << 4,
        ROOT_PROGRESSION = 1u << 5,
        ROOT_CONDITIONS = 1u << 6,
        ROOT_TIMERS = 1u << 7,
        ROOT_PERCEPTION = 1u << 8,
        ROOT_STATE = 1u << 9,
        ROOT_ABILITIES = 1u << 10,
        ROOT_POINTS = 1u << 11,
        ROOT_PROFESSIONS = 1u << 12,
        ROOT_FLAGS = 1u << 13,
        ROOT_COLOR_MASK = 1u << 14, // Optional on read.
        ROOT_COLORS = 1u << 15, // Optional on read.
        ROOT_TALKS = 1u << 16,
        ROOT_SKILLS = 1u << 17,
        ROOT_AFFECTS = 1u << 18,
    };

    constexpr std::uint32_t REQUIRED_CHARACTER_ROOT_FIELDS = ROOT_SCHEMA_VERSION
        | ROOT_CHARACTER_NAME | ROOT_TITLE | ROOT_DESCRIPTION | ROOT_IDENTITY | ROOT_PROGRESSION
        | ROOT_CONDITIONS | ROOT_TIMERS | ROOT_PERCEPTION | ROOT_STATE | ROOT_ABILITIES
        | ROOT_POINTS | ROOT_PROFESSIONS | ROOT_FLAGS | ROOT_TALKS | ROOT_SKILLS | ROOT_AFFECTS;

    // Bit masks for identity members (all required).
    enum IdentityFieldBit : std::uint32_t {
        ID_IDNUM = 1u << 0,
        ID_RACE = 1u << 1,
        ID_SEX = 1u << 2,
        ID_BODYTYPE = 1u << 3,
        ID_LANGUAGE = 1u << 4,
        ID_HOMETOWN = 1u << 5,
        ID_WEIGHT = 1u << 6,
        ID_HEIGHT = 1u << 7,
    };

    constexpr std::uint32_t REQUIRED_IDENTITY_FIELDS = ID_IDNUM | ID_RACE | ID_SEX | ID_BODYTYPE
        | ID_LANGUAGE | ID_HOMETOWN | ID_WEIGHT | ID_HEIGHT;

    // Bit masks for progression members (all required).
    enum ProgressionFieldBit : std::uint32_t {
        PROG_LEVEL = 1u << 0,
        PROG_ALIGNMENT = 1u << 1,
        PROG_MINI_LEVEL = 1u << 2,
        PROG_MAX_MINI_LEVEL = 1u << 3,
        PROG_SPELLS_TO_LEARN = 1u << 4,
        PROG_REROLLS = 1u << 5,
    };

    constexpr std::uint32_t REQUIRED_PROGRESSION_FIELDS = PROG_LEVEL | PROG_ALIGNMENT
        | PROG_MINI_LEVEL | PROG_MAX_MINI_LEVEL | PROG_SPELLS_TO_LEARN | PROG_REROLLS;

    // Bit masks for conditions members (all required).
    enum ConditionFieldBit : std::uint32_t {
        COND_DRUNK = 1u << 0,
        COND_FULL = 1u << 1,
        COND_THIRST = 1u << 2,
    };

    constexpr std::uint32_t REQUIRED_CONDITION_FIELDS = COND_DRUNK | COND_FULL | COND_THIRST;

    // Bit masks for timers members (all required).
    enum TimerFieldBit : std::uint32_t {
        TIMER_BIRTH = 1u << 0,
        TIMER_LAST_LOGON = 1u << 1,
        TIMER_PLAYED_SECONDS = 1u << 2,
        TIMER_RETIRED_ON = 1u << 3,
    };

    constexpr std::uint32_t REQUIRED_TIMER_FIELDS
        = TIMER_BIRTH | TIMER_LAST_LOGON | TIMER_PLAYED_SECONDS | TIMER_RETIRED_ON;

    // Bit masks for perception members (all required).
    enum PerceptionFieldBit : std::uint32_t {
        PERC_RAW = 1u << 0,
        PERC_CURRENT = 1u << 1,
    };

    constexpr std::uint32_t REQUIRED_PERCEPTION_FIELDS = PERC_RAW | PERC_CURRENT;

    // Bit masks for state members; tactics, shooting, casting, two_handed, and specialization are
    // optional on read.
    enum StateFieldBit : std::uint32_t {
        STATE_LOAD_ROOM = 1u << 0,
        STATE_WIMP_LEVEL = 1u << 1,
        STATE_FREEZE_LEVEL = 1u << 2,
        STATE_MORALE = 1u << 3,
        STATE_OWNER = 1u << 4,
        STATE_LEG_ENCUMBRANCE = 1u << 5,
        STATE_RP_FLAG = 1u << 6,
        STATE_WILL_TEACH = 1u << 7,
        STATE_TACTICS = 1u << 8, // Optional on read.
        STATE_SHOOTING = 1u << 9, // Optional on read.
        STATE_CASTING = 1u << 10, // Optional on read.
        STATE_TWO_HANDED = 1u << 11, // Optional on read.
        STATE_SPECIALIZATION = 1u << 12, // Optional on read.
    };

    constexpr std::uint32_t REQUIRED_STATE_FIELDS = STATE_LOAD_ROOM | STATE_WIMP_LEVEL
        | STATE_FREEZE_LEVEL | STATE_MORALE | STATE_OWNER | STATE_LEG_ENCUMBRANCE | STATE_RP_FLAG
        | STATE_WILL_TEACH;

    // Bit masks for abilities container members (all required).
    enum AbilitiesGroupBit : std::uint32_t {
        ABIL_GROUP_TEMPORARY = 1u << 0,
        ABIL_GROUP_ROLLED = 1u << 1,
    };

    constexpr std::uint32_t REQUIRED_ABILITIES_GROUPS = ABIL_GROUP_TEMPORARY | ABIL_GROUP_ROLLED;

    // Bit masks for one Abilities object (all required).
    enum AbilityFieldBit : std::uint32_t {
        ABIL_STR = 1u << 0,
        ABIL_LEA = 1u << 1,
        ABIL_INTEL = 1u << 2,
        ABIL_WIL = 1u << 3,
        ABIL_DEX = 1u << 4,
        ABIL_CON = 1u << 5,
        ABIL_HIT = 1u << 6,
        ABIL_MANA = 1u << 7,
        ABIL_MOVE = 1u << 8,
    };

    constexpr std::uint32_t REQUIRED_ABILITY_FIELDS = ABIL_STR | ABIL_LEA | ABIL_INTEL | ABIL_WIL
        | ABIL_DEX | ABIL_CON | ABIL_HIT | ABIL_MANA | ABIL_MOVE;

    // Bit masks for points members (all required).
    enum PointsFieldBit : std::uint32_t {
        PTS_BODYPART_HIT = 1u << 0,
        PTS_GOLD = 1u << 1,
        PTS_EXPERIENCE = 1u << 2,
        PTS_SPIRIT = 1u << 3,
        PTS_MANA_REGEN = 1u << 4,
        PTS_HEALTH_REGEN = 1u << 5,
        PTS_MOVE_REGEN = 1u << 6,
        PTS_OB = 1u << 7,
        PTS_DAMAGE = 1u << 8,
        PTS_ENERGY_REGEN = 1u << 9,
        PTS_PARRY = 1u << 10,
        PTS_DODGE = 1u << 11,
        PTS_ENCUMBRANCE = 1u << 12,
        PTS_WILLPOWER = 1u << 13,
        PTS_SPELL_PEN = 1u << 14,
        PTS_SPELL_POWER = 1u << 15,
    };

    constexpr std::uint32_t REQUIRED_POINTS_FIELDS = PTS_BODYPART_HIT | PTS_GOLD | PTS_EXPERIENCE
        | PTS_SPIRIT | PTS_MANA_REGEN | PTS_HEALTH_REGEN | PTS_MOVE_REGEN | PTS_OB | PTS_DAMAGE
        | PTS_ENERGY_REGEN | PTS_PARRY | PTS_DODGE | PTS_ENCUMBRANCE | PTS_WILLPOWER | PTS_SPELL_PEN
        | PTS_SPELL_POWER;

    // Bit masks for professions container (all four required).
    enum ProfessionGroupBit : std::uint32_t {
        PROF_GROUP_MAGE = 1u << 0,
        PROF_GROUP_MYSTIC = 1u << 1,
        PROF_GROUP_RANGER = 1u << 2,
        PROF_GROUP_WARRIOR = 1u << 3,
    };

    constexpr std::uint32_t REQUIRED_PROFESSION_GROUPS
        = PROF_GROUP_MAGE | PROF_GROUP_MYSTIC | PROF_GROUP_RANGER | PROF_GROUP_WARRIOR;

    // Bit masks for one profession entry (all optional on read).
    enum ProfessionFieldBit : std::uint32_t {
        PROF_LEVEL = 1u << 0,
        PROF_POINTS = 1u << 1,
        PROF_COEFF = 1u << 2,
        PROF_EXPERIENCE = 1u << 3,
    };

    // Bit masks for flags container (all required).
    enum FlagsGroupBit : std::uint32_t {
        FLAGS_PLAYER = 1u << 0,
        FLAGS_PREFERENCES = 1u << 1,
        FLAGS_AFFECTED = 1u << 2,
        FLAGS_HIDE = 1u << 3,
    };

    constexpr std::uint32_t REQUIRED_FLAGS_GROUPS
        = FLAGS_PLAYER | FLAGS_PREFERENCES | FLAGS_AFFECTED | FLAGS_HIDE;

    // Bit masks for one ColorValue object.
    enum ColorFieldBit : std::uint32_t {
        COLOR_MODE = 1u << 0,
        COLOR_VALUE = 1u << 1,
        COLOR_RED = 1u << 2,
        COLOR_GREEN = 1u << 3,
        COLOR_BLUE = 1u << 4,
    };

    constexpr std::uint32_t ANSI16_COLOR_FIELDS = COLOR_MODE | COLOR_VALUE;
    constexpr std::uint32_t TRUECOLOR_FIELDS
        = COLOR_MODE | COLOR_VALUE | COLOR_RED | COLOR_GREEN | COLOR_BLUE;

    // Bit masks for one color slot object (both optional on read).
    enum ColorSlotFieldBit : std::uint32_t {
        SLOT_FOREGROUND = 1u << 0,
        SLOT_BACKGROUND = 1u << 1,
    };

    // Bit masks for one character affect entry; effect_modifier is optional on read.
    enum CharacterAffectFieldBit : std::uint32_t {
        CHAR_AFF_TYPE = 1u << 0,
        CHAR_AFF_DURATION = 1u << 1,
        CHAR_AFF_TIME_PHASE = 1u << 2,
        CHAR_AFF_MODIFIER = 1u << 3,
        CHAR_AFF_LOCATION = 1u << 4,
        CHAR_AFF_COUNTER = 1u << 5,
        CHAR_AFF_EFFECT_MODIFIER = 1u << 6, // Optional on read.
        CHAR_AFF_FLAGS = 1u << 7,
    };

    constexpr std::uint32_t REQUIRED_CHARACTER_AFFECT_FIELDS = CHAR_AFF_TYPE | CHAR_AFF_DURATION
        | CHAR_AFF_TIME_PHASE | CHAR_AFF_MODIFIER | CHAR_AFF_LOCATION | CHAR_AFF_COUNTER
        | CHAR_AFF_FLAGS;

    // Validates every field constraint on record before emitting JSON bytes.
    [[nodiscard]] bool validate_character(const CharacterRecord& record)
    {
        if (record.schema_version != 1 || !validate_character_scalars(record)
            || !json::has_no_null_byte(record.name) || !json::has_no_null_byte(record.title)
            || !json::has_no_null_byte(record.description)) {
            return false;
        }

        if (!fits_int32(record.birth) || !fits_int32(record.last_logon)
            || !fits_int32(record.will_teach) || !fits_int32(record.color_mask)
            || record.points.bodypart_hit.size() != BODYPART_HIT_COUNT
            || record.professions.size() != PROFESSION_COUNT
            || record.talks.size() != LANGUAGE_SLOT_COUNT
            || record.skills.size() != SKILL_SLOT_COUNT || record.skills[UNNAMED_SKILL_SLOT] != 0) {
            return false;
        }

        for (std::int32_t hit_value : record.points.bodypart_hit) {
            if (!byte_range(hit_value)) {
                return false;
            }
        }

        const auto& points = record.points;
        if (!short_range(points.offense) || !short_range(points.damage)
            || !short_range(points.energy_regen) || !short_range(points.parry)
            || !short_range(points.dodge) || !short_range(points.encumbrance)
            || !short_range(points.willpower) || !short_range(points.spell_pen)
            || !short_range(points.spell_power)) {
            return false;
        }

        std::uint32_t ignored_mask = 0;
        std::uint32_t saved_affected_mask = 0;
        if (!valid_flags(record.player_flags, PLAYER_FLAGS, ignored_mask)
            || !valid_flags(record.preference_flags, PREFERENCE_FLAGS, ignored_mask)
            || !valid_flags(record.affected_flags, AFFECTED_FLAGS, saved_affected_mask)
            || !valid_flags(record.hide_flags, HIDE_FLAGS, ignored_mask)) {
            return false;
        }

        std::uint32_t combined_affected_mask = 0;
        for (const auto& affect : record.affects) {
            std::uint32_t affect_mask = 0;
            if (!byte_range(affect.time_phase) || !byte_range(affect.type)
                || !short_range(affect.modifier) || !short_range(affect.location)
                || !short_range(affect.counter)
                || !valid_flags(affect.flags, AFFECTED_FLAGS, affect_mask)) {
                return false;
            }

            combined_affected_mask |= affect_mask;
        }

        if (combined_affected_mask != saved_affected_mask) {
            return false;
        }

        for (const auto& profession : record.professions) {
            if (!fits_int32(profession.experience)
                || (profession.points != 0 && profession.coeff != 0
                    && profession.points != profession.coeff)) {
                return false;
            }
        }

        // Slots >= std::size(SKILLS) ("skill_167".."skill_255") may interleave with
        // "skill_130".."skill_155", so defer to the DOM path when any high slot is nonzero.
        for (std::size_t slot = std::size(SKILLS); slot < SKILL_SLOT_COUNT; ++slot) {
            if (record.skills[slot] != 0) {
                return false;
            }
        }

        for (std::size_t slot = 0; slot < std::size(SKILLS); ++slot) {
            if (!byte_range(record.skills[slot])) {
                return false;
            }
        }

        for (std::int32_t language_value : record.talks) {
            if (!byte_range(language_value)) {
                return false;
            }
        }

        return true;
    }

    // Writes one Abilities object after checking signed-byte and short ranges.
    [[nodiscard]] bool write_abilities(
        JsonWriter& writer, const CharacterRecord::Abilities& abilities)
    {
        if (!signed_byte(abilities.strength) || !signed_byte(abilities.learning)
            || !signed_byte(abilities.intelligence) || !signed_byte(abilities.will)
            || !signed_byte(abilities.dexterity) || !signed_byte(abilities.constitution)
            || !short_range(abilities.mana) || !short_range(abilities.move)) {
            return false;
        }

        writer.literal("{\"con\":");
        writer.integer(abilities.constitution);
        writer.literal(",\"dex\":");
        writer.integer(abilities.dexterity);
        writer.literal(",\"hit\":");
        writer.integer(abilities.hit);
        writer.literal(",\"intel\":");
        writer.integer(abilities.intelligence);
        writer.literal(",\"lea\":");
        writer.integer(abilities.learning);
        writer.literal(",\"mana\":");
        writer.integer(abilities.mana);
        writer.literal(",\"move\":");
        writer.integer(abilities.move);
        writer.literal(",\"str\":");
        writer.integer(abilities.strength);
        writer.literal(",\"wil\":");
        writer.integer(abilities.will);
        writer.raw('}');
        return true;
    }

    // Writes one ColorValue object in canonical key order.
    [[nodiscard]] bool write_color_value(JsonWriter& writer, const ColorValue& color)
    {
        if (color.mode == "default") {
            writer.literal("{\"mode\":\"default\"}");
            return true;
        }

        if (color.mode == "ansi16") {
            if (color.value < 0 || color.value > 14) {
                return false;
            }

            writer.literal("{\"mode\":\"ansi16\",\"value\":");
            writer.integer(color.value);
            writer.raw('}');
            return true;
        }

        if (color.mode == "truecolor") {
            if (!byte_range(color.red) || !byte_range(color.green) || !byte_range(color.blue)
                || color.value < 0 || color.value > 14) {
                return false;
            }

            writer.literal("{\"b\":");
            writer.integer(color.blue);
            writer.literal(",\"g\":");
            writer.integer(color.green);
            writer.literal(",\"mode\":\"truecolor\",\"r\":");
            writer.integer(color.red);
            writer.literal(",\"value\":");
            writer.integer(color.value);
            writer.raw('}');
            return true;
        }

        return false;
    }

    // Writes the affects array in source order with canonical member order.
    void write_affects(JsonWriter& writer, const CharacterRecord& record)
    {
        writer.literal("},\"affects\":[");
        for (std::size_t index = 0; index < record.affects.size(); ++index) {
            const auto& affect = record.affects[index];
            if (index != 0) {
                writer.raw(',');
            }

            writer.literal("{\"counter\":");
            writer.integer(affect.counter);
            writer.literal(",\"duration\":");
            writer.integer(affect.duration);
            writer.literal(",\"effect_modifier\":");
            writer.integer(affect.effect_modifier);
            writer.literal(",\"flags\":");
            writer.string_list(affect.flags);
            writer.literal(",\"location\":");
            writer.integer(affect.location);
            writer.literal(",\"modifier\":");
            writer.integer(affect.modifier);
            writer.literal(",\"time_phase\":");
            writer.integer(affect.time_phase);
            writer.literal(",\"type\":");
            writer.integer(affect.type);
            writer.raw('}');
        }
    }

    // Writes the colors object (always emitted even when empty to match schema()).
    [[nodiscard]] bool write_colors(JsonWriter& writer, const CharacterRecord& record)
    {
        writer.literal(",\"colors\":{");
        bool first_color = true;
        for (const auto& [slot_key, color_setting] : record.colors) {
            if (!known_color_key(slot_key)) {
                return false;
            }

            if (!first_color) {
                writer.raw(',');
            }

            first_color = false;
            writer.key(slot_key);
            writer.literal("{\"background\":");
            if (!write_color_value(writer, color_setting.background)) {
                return false;
            }

            writer.literal(",\"foreground\":");
            if (!write_color_value(writer, color_setting.foreground)) {
                return false;
            }

            writer.raw('}');
        }

        writer.raw('}');
        return true;
    }

    // Writes conditions, description, flags, identity, perception, points, and professions.
    void write_core_groups(JsonWriter& writer, const CharacterRecord& record)
    {
        writer.literal(",\"conditions\":{\"drunk\":");
        writer.integer(record.drunk);
        writer.literal(",\"full\":");
        writer.integer(record.full);
        writer.literal(",\"thirst\":");
        writer.integer(record.thirst);
        writer.literal("},\"description\":");
        writer.quoted(record.description);
        writer.literal(",\"flags\":{\"affected\":");
        writer.string_list(record.affected_flags);
        writer.literal(",\"hide\":");
        writer.string_list(record.hide_flags);
        writer.literal(",\"player\":");
        writer.string_list(record.player_flags);
        writer.literal(",\"preferences\":");
        writer.string_list(record.preference_flags);
        writer.literal("},\"identity\":{\"bodytype\":");
        writer.integer(record.bodytype);
        writer.literal(",\"height\":");
        writer.integer(record.height);
        writer.literal(",\"hometown\":");
        writer.integer(record.hometown);
        writer.literal(",\"idnum\":");
        writer.integer(record.persistent_id.value());
        writer.literal(",\"language\":");
        writer.integer(record.language);
        writer.literal(",\"race\":");
        writer.integer(record.race);
        writer.literal(",\"sex\":");
        writer.integer(record.sex);
        writer.literal(",\"weight\":");
        writer.integer(record.weight);
        writer.literal("},\"perception\":{\"current\":");
        writer.integer(record.perception);
        writer.literal(",\"raw\":");
        writer.integer(record.raw_perception);
        writer.literal("},\"points\":{\"bodypart_hit\":[");
        for (std::size_t index = 0; index < BODYPART_HIT_COUNT; ++index) {
            if (index != 0) {
                writer.raw(',');
            }

            writer.integer(record.points.bodypart_hit[index]);
        }

        const auto& points = record.points;
        writer.literal("],\"damage\":");
        writer.integer(points.damage);
        writer.literal(",\"dodge\":");
        writer.integer(points.dodge);
        writer.literal(",\"encumbrance\":");
        writer.integer(points.encumbrance);
        writer.literal(",\"energy_regen\":");
        writer.integer(points.energy_regen);
        writer.literal(",\"experience\":");
        writer.integer(points.experience);
        writer.literal(",\"gold\":");
        writer.integer(points.gold);
        writer.literal(",\"health_regen\":");
        writer.integer(points.health_regen);
        writer.literal(",\"mana_regen\":");
        writer.integer(points.mana_regen);
        writer.literal(",\"move_regen\":");
        writer.integer(points.move_regen);
        writer.literal(",\"ob\":");
        writer.integer(points.offense);
        writer.literal(",\"parry\":");
        writer.integer(points.parry);
        writer.literal(",\"spell_pen\":");
        writer.integer(points.spell_pen);
        writer.literal(",\"spell_power\":");
        writer.integer(points.spell_power);
        writer.literal(",\"spirit\":");
        writer.integer(points.spirit);
        writer.literal(",\"willpower\":");
        writer.integer(points.willpower);
        writer.literal("},\"professions\":{");
        constexpr std::string_view PROFESSION_KEYS[PROFESSION_COUNT]
            = { "mage", "mystic", "ranger", "warrior" };
        for (std::size_t index = 0; index < PROFESSION_COUNT; ++index) {
            const auto& profession = record.professions[index];
            if (index != 0) {
                writer.raw(',');
            }

            writer.key(PROFESSION_KEYS[index]);
            writer.literal("{\"coeff\":");
            writer.integer(profession.coeff);
            writer.literal(",\"experience\":");
            writer.integer(profession.experience);
            writer.literal(",\"level\":");
            writer.integer(profession.level);
            writer.literal(",\"points\":");
            writer.integer(profession.points);
            writer.raw('}');
        }
    }

    // Writes progression, schema_version, skills, state, talks, timers, and title.
    [[nodiscard]] bool write_tail_groups(JsonWriter& writer, const CharacterRecord& record)
    {
        writer.literal("},\"progression\":{\"alignment\":");
        writer.integer(record.alignment);
        writer.literal(",\"level\":");
        writer.integer(record.level);
        writer.literal(",\"max_mini_level\":");
        writer.integer(record.max_mini_level);
        writer.literal(",\"mini_level\":");
        writer.integer(record.mini_level);
        writer.literal(",\"rerolls\":");
        writer.integer(record.rerolls);
        writer.literal(",\"spells_to_learn\":");
        writer.integer(record.spells_to_learn);
        writer.literal("},\"schema_version\":1,\"skills\":{");
        bool first_skill = true;
        const auto& skill_slots = sorted_skill_slots();
        for (std::size_t slot : skill_slots) {
            const std::int32_t skill_value = record.skills[slot];
            if (skill_value == 0) {
                continue;
            }

            if (!first_skill) {
                writer.raw(',');
            }

            first_skill = false;
            writer.key(SKILLS[slot]);
            writer.integer(skill_value);
        }

        writer.literal("},\"state\":{\"casting\":");
        writer.integer(record.casting);
        writer.literal(",\"freeze_level\":");
        writer.integer(record.freeze_level);
        writer.literal(",\"leg_encumbrance\":");
        writer.integer(record.leg_encumbrance);
        writer.literal(",\"load_room\":");
        writer.integer(record.load_room.value());
        writer.literal(",\"morale\":");
        writer.integer(record.morale);
        writer.literal(",\"owner\":");
        if (!write_player_ref(writer, record.owner)) {
            return false;
        }

        writer.literal(",\"rp_flag\":");
        writer.integer(record.rp_flag);
        writer.literal(",\"shooting\":");
        writer.integer(record.shooting);
        writer.literal(",\"specialization\":");
        writer.integer(record.specialization);
        writer.literal(",\"tactics\":");
        writer.integer(record.tactics);
        writer.literal(",\"two_handed\":");
        writer.boolean(record.two_handed);
        writer.literal(",\"will_teach\":");
        writer.integer(record.will_teach);
        writer.literal(",\"wimp_level\":");
        writer.integer(record.wimp_level);
        writer.literal("},\"talks\":{");
        bool first_talk = true;
        for (std::size_t index = 0; index < LANGUAGE_SLOT_COUNT; ++index) {
            const std::int32_t talk_value = record.talks[index];
            if (talk_value == 0) {
                continue;
            }

            if (!first_talk) {
                writer.raw(',');
            }

            first_talk = false;
            writer.key(SKILLS[FIRST_LANGUAGE_SLOT + index]);
            writer.integer(talk_value);
        }

        writer.literal("},\"timers\":{\"birth\":");
        writer.integer(record.birth);
        writer.literal(",\"last_logon\":");
        writer.integer(record.last_logon);
        writer.literal(",\"played_seconds\":");
        writer.integer(record.played_seconds);
        writer.literal(",\"retired_on\":");
        writer.integer(record.retired_on);
        writer.literal("},\"title\":");
        writer.quoted(record.title);
        writer.literal("}\n");
        return true;
    }

    // Reads one Abilities object into out_abilities.
    [[nodiscard]] bool read_abilities(
        JsonStreamReader& reader, CharacterRecord::Abilities& out_abilities) noexcept
    {
        std::uint32_t seen_fields = 0;
        const bool parsed = reader.parse_object([&](std::string_view key) -> bool {
            if (key == "str") {
                return mark_member_seen(seen_fields, ABIL_STR)
                    && reader.parse_integer(out_abilities.strength)
                    && signed_byte(out_abilities.strength);
            }

            if (key == "lea") {
                return mark_member_seen(seen_fields, ABIL_LEA)
                    && reader.parse_integer(out_abilities.learning)
                    && signed_byte(out_abilities.learning);
            }

            if (key == "intel") {
                return mark_member_seen(seen_fields, ABIL_INTEL)
                    && reader.parse_integer(out_abilities.intelligence)
                    && signed_byte(out_abilities.intelligence);
            }

            if (key == "wil") {
                return mark_member_seen(seen_fields, ABIL_WIL)
                    && reader.parse_integer(out_abilities.will) && signed_byte(out_abilities.will);
            }

            if (key == "dex") {
                return mark_member_seen(seen_fields, ABIL_DEX)
                    && reader.parse_integer(out_abilities.dexterity)
                    && signed_byte(out_abilities.dexterity);
            }

            if (key == "con") {
                return mark_member_seen(seen_fields, ABIL_CON)
                    && reader.parse_integer(out_abilities.constitution)
                    && signed_byte(out_abilities.constitution);
            }

            if (key == "hit") {
                return mark_member_seen(seen_fields, ABIL_HIT)
                    && reader.parse_integer(out_abilities.hit);
            }

            if (key == "mana") {
                return mark_member_seen(seen_fields, ABIL_MANA)
                    && reader.parse_integer(out_abilities.mana) && short_range(out_abilities.mana);
            }

            if (key == "move") {
                return mark_member_seen(seen_fields, ABIL_MOVE)
                    && reader.parse_integer(out_abilities.move) && short_range(out_abilities.move);
            }

            return false;
        });
        return parsed && seen_fields == REQUIRED_ABILITY_FIELDS;
    }

    // Reads one ColorValue object into out_color.
    [[nodiscard]] bool read_color_value(JsonStreamReader& reader, ColorValue& out_color)
    {
        std::uint32_t seen_fields = 0;
        std::string_view mode_text;
        const bool parsed = reader.parse_object([&](std::string_view key) -> bool {
            if (key == "mode") {
                return mark_member_seen(seen_fields, COLOR_MODE)
                    && reader.parse_plain_string_view(mode_text);
            }

            if (key == "value") {
                return mark_member_seen(seen_fields, COLOR_VALUE)
                    && reader.parse_integer(out_color.value);
            }

            if (key == "r") {
                return mark_member_seen(seen_fields, COLOR_RED)
                    && reader.parse_integer(out_color.red);
            }

            if (key == "g") {
                return mark_member_seen(seen_fields, COLOR_GREEN)
                    && reader.parse_integer(out_color.green);
            }

            if (key == "b") {
                return mark_member_seen(seen_fields, COLOR_BLUE)
                    && reader.parse_integer(out_color.blue);
            }

            return false;
        });
        if (!parsed || (seen_fields & COLOR_MODE) == 0u) {
            return false;
        }

        out_color.mode.assign(mode_text);
        if (mode_text == "default") {
            return seen_fields == COLOR_MODE;
        }

        if (mode_text == "ansi16") {
            return seen_fields == ANSI16_COLOR_FIELDS && out_color.value >= 0
                && out_color.value <= 14;
        }

        if (mode_text == "truecolor") {
            return seen_fields == TRUECOLOR_FIELDS && byte_range(out_color.red)
                && byte_range(out_color.green) && byte_range(out_color.blue) && out_color.value >= 0
                && out_color.value <= 14;
        }

        return false;
    }

    // Reads the identity group into out_record.
    [[nodiscard]] bool read_identity(JsonStreamReader& reader, CharacterRecord& out_record)
    {
        std::uint32_t seen_fields = 0;
        const bool parsed = reader.parse_object([&](std::string_view key) -> bool {
            if (key == "idnum") {
                std::uint64_t identity_value = 0;
                if (!mark_member_seen(seen_fields, ID_IDNUM)
                    || !reader.parse_integer(identity_value)) {
                    return false;
                }

                out_record.persistent_id = domain_ids::PersistentId { identity_value };
                return true;
            }

            if (key == "race") {
                return mark_member_seen(seen_fields, ID_RACE)
                    && reader.parse_integer(out_record.race) && byte_range(out_record.race);
            }

            if (key == "sex") {
                return mark_member_seen(seen_fields, ID_SEX) && reader.parse_integer(out_record.sex)
                    && byte_range(out_record.sex);
            }

            if (key == "bodytype") {
                return mark_member_seen(seen_fields, ID_BODYTYPE)
                    && reader.parse_integer(out_record.bodytype) && byte_range(out_record.bodytype);
            }

            if (key == "language") {
                return mark_member_seen(seen_fields, ID_LANGUAGE)
                    && reader.parse_integer(out_record.language) && byte_range(out_record.language);
            }

            if (key == "hometown") {
                return mark_member_seen(seen_fields, ID_HOMETOWN)
                    && reader.parse_integer(out_record.hometown)
                    && short_range(out_record.hometown);
            }

            if (key == "weight") {
                return mark_member_seen(seen_fields, ID_WEIGHT)
                    && reader.parse_integer(out_record.weight);
            }

            if (key == "height") {
                return mark_member_seen(seen_fields, ID_HEIGHT)
                    && reader.parse_integer(out_record.height);
            }

            return false;
        });
        return parsed && seen_fields == REQUIRED_IDENTITY_FIELDS;
    }

    // Reads the progression group into out_record.
    [[nodiscard]] bool read_progression(JsonStreamReader& reader, CharacterRecord& out_record)
    {
        std::uint32_t seen_fields = 0;
        const bool parsed = reader.parse_object([&](std::string_view key) -> bool {
            if (key == "level") {
                return mark_member_seen(seen_fields, PROG_LEVEL)
                    && reader.parse_integer(out_record.level) && byte_range(out_record.level);
            }

            if (key == "alignment") {
                return mark_member_seen(seen_fields, PROG_ALIGNMENT)
                    && reader.parse_integer(out_record.alignment);
            }

            if (key == "mini_level") {
                return mark_member_seen(seen_fields, PROG_MINI_LEVEL)
                    && reader.parse_integer(out_record.mini_level);
            }

            if (key == "max_mini_level") {
                return mark_member_seen(seen_fields, PROG_MAX_MINI_LEVEL)
                    && reader.parse_integer(out_record.max_mini_level);
            }

            if (key == "spells_to_learn") {
                return mark_member_seen(seen_fields, PROG_SPELLS_TO_LEARN)
                    && reader.parse_integer(out_record.spells_to_learn);
            }

            if (key == "rerolls") {
                return mark_member_seen(seen_fields, PROG_REROLLS)
                    && reader.parse_integer(out_record.rerolls) && byte_range(out_record.rerolls);
            }

            return false;
        });
        return parsed && seen_fields == REQUIRED_PROGRESSION_FIELDS;
    }

    // Reads the conditions group into out_record.
    [[nodiscard]] bool read_conditions(JsonStreamReader& reader, CharacterRecord& out_record)
    {
        std::uint32_t seen_fields = 0;
        const bool parsed = reader.parse_object([&](std::string_view key) -> bool {
            if (key == "drunk") {
                return mark_member_seen(seen_fields, COND_DRUNK)
                    && reader.parse_integer(out_record.drunk);
            }

            if (key == "full") {
                return mark_member_seen(seen_fields, COND_FULL)
                    && reader.parse_integer(out_record.full);
            }

            if (key == "thirst") {
                return mark_member_seen(seen_fields, COND_THIRST)
                    && reader.parse_integer(out_record.thirst);
            }

            return false;
        });
        return parsed && seen_fields == REQUIRED_CONDITION_FIELDS;
    }

    // Reads the timers group into out_record.
    [[nodiscard]] bool read_timers(JsonStreamReader& reader, CharacterRecord& out_record)
    {
        std::uint32_t seen_fields = 0;
        const bool parsed = reader.parse_object([&](std::string_view key) -> bool {
            if (key == "birth") {
                return mark_member_seen(seen_fields, TIMER_BIRTH)
                    && read_int32_from_int64(reader, out_record.birth);
            }

            if (key == "last_logon") {
                return mark_member_seen(seen_fields, TIMER_LAST_LOGON)
                    && read_int32_from_int64(reader, out_record.last_logon);
            }

            if (key == "played_seconds") {
                return mark_member_seen(seen_fields, TIMER_PLAYED_SECONDS)
                    && reader.parse_integer(out_record.played_seconds);
            }

            if (key == "retired_on") {
                return mark_member_seen(seen_fields, TIMER_RETIRED_ON)
                    && reader.parse_integer(out_record.retired_on);
            }

            return false;
        });
        return parsed && seen_fields == REQUIRED_TIMER_FIELDS;
    }

    // Reads the perception group into out_record.
    [[nodiscard]] bool read_perception(JsonStreamReader& reader, CharacterRecord& out_record)
    {
        std::uint32_t seen_fields = 0;
        const bool parsed = reader.parse_object([&](std::string_view key) -> bool {
            if (key == "raw") {
                return mark_member_seen(seen_fields, PERC_RAW)
                    && reader.parse_integer(out_record.raw_perception);
            }

            if (key == "current") {
                return mark_member_seen(seen_fields, PERC_CURRENT)
                    && reader.parse_integer(out_record.perception);
            }

            return false;
        });
        return parsed && seen_fields == REQUIRED_PERCEPTION_FIELDS;
    }

    // Reads the state group into out_record.
    [[nodiscard]] bool read_state(JsonStreamReader& reader, CharacterRecord& out_record)
    {
        std::uint32_t seen_fields = 0;
        const bool parsed = reader.parse_object([&](std::string_view key) -> bool {
            if (key == "load_room") {
                std::int32_t room_number = 0;
                if (!mark_member_seen(seen_fields, STATE_LOAD_ROOM)
                    || !reader.parse_integer(room_number)) {
                    return false;
                }

                out_record.load_room = domain_ids::RoomVnum { room_number };
                return true;
            }

            if (key == "wimp_level") {
                return mark_member_seen(seen_fields, STATE_WIMP_LEVEL)
                    && reader.parse_integer(out_record.wimp_level);
            }

            if (key == "freeze_level") {
                return mark_member_seen(seen_fields, STATE_FREEZE_LEVEL)
                    && reader.parse_integer(out_record.freeze_level)
                    && byte_range(out_record.freeze_level);
            }

            if (key == "morale") {
                return mark_member_seen(seen_fields, STATE_MORALE)
                    && reader.parse_integer(out_record.morale);
            }

            if (key == "owner") {
                return mark_member_seen(seen_fields, STATE_OWNER)
                    && read_player_ref(reader, out_record.owner);
            }

            if (key == "leg_encumbrance") {
                return mark_member_seen(seen_fields, STATE_LEG_ENCUMBRANCE)
                    && reader.parse_integer(out_record.leg_encumbrance);
            }

            if (key == "rp_flag") {
                return mark_member_seen(seen_fields, STATE_RP_FLAG)
                    && reader.parse_integer(out_record.rp_flag);
            }

            if (key == "will_teach") {
                return mark_member_seen(seen_fields, STATE_WILL_TEACH)
                    && read_int32_from_int64(reader, out_record.will_teach);
            }

            if (key == "tactics") {
                return mark_member_seen(seen_fields, STATE_TACTICS)
                    && reader.parse_integer(out_record.tactics) && out_record.tactics >= 1
                    && out_record.tactics <= 5;
            }

            if (key == "shooting") {
                return mark_member_seen(seen_fields, STATE_SHOOTING)
                    && reader.parse_integer(out_record.shooting) && out_record.shooting >= 1
                    && out_record.shooting <= 3;
            }

            if (key == "casting") {
                return mark_member_seen(seen_fields, STATE_CASTING)
                    && reader.parse_integer(out_record.casting) && out_record.casting >= 1
                    && out_record.casting <= 3;
            }

            if (key == "two_handed") {
                return mark_member_seen(seen_fields, STATE_TWO_HANDED)
                    && reader.parse_boolean(out_record.two_handed);
            }

            if (key == "specialization") {
                return mark_member_seen(seen_fields, STATE_SPECIALIZATION)
                    && reader.parse_integer(out_record.specialization)
                    && out_record.specialization >= 0 && out_record.specialization < 20;
            }

            return false;
        });
        return parsed && (seen_fields & REQUIRED_STATE_FIELDS) == REQUIRED_STATE_FIELDS;
    }

    // Reads the points group into out_record.points.
    [[nodiscard]] bool read_points(JsonStreamReader& reader, CharacterRecord& out_record)
    {
        std::uint32_t seen_fields = 0;
        auto& points = out_record.points;
        const bool parsed = reader.parse_object([&](std::string_view key) -> bool {
            if (key == "bodypart_hit") {
                if (!mark_member_seen(seen_fields, PTS_BODYPART_HIT)) {
                    return false;
                }

                std::size_t part_index = 0;
                const bool parts_parsed = reader.parse_array([&]() -> bool {
                    if (part_index >= BODYPART_HIT_COUNT) {
                        return false;
                    }

                    const bool ok = reader.parse_integer(points.bodypart_hit[part_index])
                        && byte_range(points.bodypart_hit[part_index]);
                    ++part_index;
                    return ok;
                });
                return parts_parsed && part_index == BODYPART_HIT_COUNT;
            }

            if (key == "gold") {
                return mark_member_seen(seen_fields, PTS_GOLD) && reader.parse_integer(points.gold);
            }

            if (key == "experience") {
                return mark_member_seen(seen_fields, PTS_EXPERIENCE)
                    && reader.parse_integer(points.experience);
            }

            if (key == "spirit") {
                return mark_member_seen(seen_fields, PTS_SPIRIT)
                    && reader.parse_integer(points.spirit);
            }

            if (key == "mana_regen") {
                return mark_member_seen(seen_fields, PTS_MANA_REGEN)
                    && reader.parse_integer(points.mana_regen);
            }

            if (key == "health_regen") {
                return mark_member_seen(seen_fields, PTS_HEALTH_REGEN)
                    && reader.parse_integer(points.health_regen);
            }

            if (key == "move_regen") {
                return mark_member_seen(seen_fields, PTS_MOVE_REGEN)
                    && reader.parse_integer(points.move_regen);
            }

            if (key == "ob") {
                return mark_member_seen(seen_fields, PTS_OB) && reader.parse_integer(points.offense)
                    && short_range(points.offense);
            }

            if (key == "damage") {
                return mark_member_seen(seen_fields, PTS_DAMAGE)
                    && reader.parse_integer(points.damage) && short_range(points.damage);
            }

            if (key == "energy_regen") {
                return mark_member_seen(seen_fields, PTS_ENERGY_REGEN)
                    && reader.parse_integer(points.energy_regen)
                    && short_range(points.energy_regen);
            }

            if (key == "parry") {
                return mark_member_seen(seen_fields, PTS_PARRY)
                    && reader.parse_integer(points.parry) && short_range(points.parry);
            }

            if (key == "dodge") {
                return mark_member_seen(seen_fields, PTS_DODGE)
                    && reader.parse_integer(points.dodge) && short_range(points.dodge);
            }

            if (key == "encumbrance") {
                return mark_member_seen(seen_fields, PTS_ENCUMBRANCE)
                    && reader.parse_integer(points.encumbrance) && short_range(points.encumbrance);
            }

            if (key == "willpower") {
                return mark_member_seen(seen_fields, PTS_WILLPOWER)
                    && reader.parse_integer(points.willpower) && short_range(points.willpower);
            }

            if (key == "spell_pen") {
                return mark_member_seen(seen_fields, PTS_SPELL_PEN)
                    && reader.parse_integer(points.spell_pen) && short_range(points.spell_pen);
            }

            if (key == "spell_power") {
                return mark_member_seen(seen_fields, PTS_SPELL_POWER)
                    && reader.parse_integer(points.spell_power) && short_range(points.spell_power);
            }

            return false;
        });
        return parsed && seen_fields == REQUIRED_POINTS_FIELDS;
    }

    // Reads one profession entry into out_profession.
    [[nodiscard]] bool read_profession(
        JsonStreamReader& reader, CharacterRecord::Profession& out_profession)
    {
        std::uint32_t seen_fields = 0;
        const bool parsed = reader.parse_object([&](std::string_view key) -> bool {
            if (key == "level") {
                return mark_member_seen(seen_fields, PROF_LEVEL)
                    && reader.parse_integer(out_profession.level);
            }

            if (key == "points") {
                return mark_member_seen(seen_fields, PROF_POINTS)
                    && reader.parse_integer(out_profession.points);
            }

            if (key == "coeff") {
                return mark_member_seen(seen_fields, PROF_COEFF)
                    && reader.parse_integer(out_profession.coeff);
            }

            if (key == "experience") {
                return mark_member_seen(seen_fields, PROF_EXPERIENCE)
                    && read_int32_from_int64(reader, out_profession.experience);
            }

            return false;
        });
        return parsed
            && (out_profession.points == 0 || out_profession.coeff == 0
                || out_profession.points == out_profession.coeff);
    }

    // Reads the professions group into out_record.professions.
    [[nodiscard]] bool read_professions(JsonStreamReader& reader, CharacterRecord& out_record)
    {
        std::uint32_t seen_groups = 0;
        const bool parsed = reader.parse_object([&](std::string_view key) -> bool {
            std::size_t profession_index = 0;
            if (key == "mage") {
                profession_index = 0;
            } else if (key == "mystic") {
                profession_index = 1;
            } else if (key == "ranger") {
                profession_index = 2;
            } else if (key == "warrior") {
                profession_index = 3;
            } else {
                return false;
            }

            const std::uint32_t group_bit = PROF_GROUP_MAGE << profession_index;
            if (!mark_member_seen(seen_groups, group_bit)) {
                return false;
            }

            return read_profession(reader, out_record.professions[profession_index]);
        });
        return parsed && seen_groups == REQUIRED_PROFESSION_GROUPS;
    }

    // Reads the flags group and writes the character's affected flag mask to out_affected_mask.
    [[nodiscard]] bool read_flags(
        JsonStreamReader& reader, CharacterRecord& out_record, std::uint32_t& out_affected_mask)
    {
        std::uint32_t seen_groups = 0;
        std::uint32_t ignored_mask = 0;
        const bool parsed = reader.parse_object([&](std::string_view key) -> bool {
            if (key == "player") {
                return mark_member_seen(seen_groups, FLAGS_PLAYER)
                    && read_flag_array(reader, out_record.player_flags, PLAYER_FLAGS, ignored_mask);
            }

            if (key == "preferences") {
                return mark_member_seen(seen_groups, FLAGS_PREFERENCES)
                    && read_flag_array(
                        reader, out_record.preference_flags, PREFERENCE_FLAGS, ignored_mask);
            }

            if (key == "affected") {
                return mark_member_seen(seen_groups, FLAGS_AFFECTED)
                    && read_flag_array(
                        reader, out_record.affected_flags, AFFECTED_FLAGS, out_affected_mask);
            }

            if (key == "hide") {
                return mark_member_seen(seen_groups, FLAGS_HIDE)
                    && read_flag_array(reader, out_record.hide_flags, HIDE_FLAGS, ignored_mask);
            }

            return false;
        });
        return parsed && seen_groups == REQUIRED_FLAGS_GROUPS;
    }

    // Reads the character colors map into in_out_record.colors, rejecting duplicate slot keys.
    [[nodiscard]] bool read_colors(JsonStreamReader& reader, CharacterRecord& in_out_record)
    {
        return reader.parse_object([&](std::string_view slot_key) -> bool {
            if (!known_color_key(slot_key)) {
                return false;
            }

            const auto [entry, inserted] = in_out_record.colors.try_emplace(std::string(slot_key));
            if (!inserted) {
                return false;
            }

            std::uint32_t seen_fields = 0;
            return reader.parse_object([&](std::string_view channel_key) -> bool {
                if (channel_key == "foreground") {
                    return mark_member_seen(seen_fields, SLOT_FOREGROUND)
                        && read_color_value(reader, entry->second.foreground);
                }

                if (channel_key == "background") {
                    return mark_member_seen(seen_fields, SLOT_BACKGROUND)
                        && read_color_value(reader, entry->second.background);
                }

                return false;
            });
        });
    }

    // Reads the talks object into out_record.talks.
    [[nodiscard]] bool read_talks(JsonStreamReader& reader, CharacterRecord& out_record)
    {
        std::uint32_t seen_languages = 0;
        return reader.parse_object([&](std::string_view language_key) -> bool {
            std::size_t language_index = 0;
            if (language_key == "animal_language") {
                language_index = 0;
            } else if (language_key == "human_language") {
                language_index = 1;
            } else if (language_key == "orcish_language") {
                language_index = 2;
            } else {
                return false;
            }

            return mark_member_seen(seen_languages, 1u << language_index)
                && reader.parse_integer(out_record.talks[language_index])
                && byte_range(out_record.talks[language_index]);
        });
    }

    // Reads the skills object into out_record.skills using the shared lookup_skill_slot index.
    [[nodiscard]] bool read_skills(JsonStreamReader& reader, CharacterRecord& out_record)
    {
        std::array<bool, SKILL_SLOT_COUNT> seen_skill { };
        return reader.parse_object([&](std::string_view skill_key) -> bool {
            std::size_t slot = 0;
            if (!lookup_skill_slot(skill_key, slot) || seen_skill[slot]) {
                return false;
            }

            seen_skill[slot] = true;
            return reader.parse_integer(out_record.skills[slot])
                && byte_range(out_record.skills[slot]);
        });
    }

    // Reads one character affect element, appends it to out_record.affects, and merges its flags
    // into in_out_combined_mask.
    [[nodiscard]] bool read_character_affect(
        JsonStreamReader& reader, CharacterRecord& out_record, std::uint32_t& in_out_combined_mask)
    {
        if (out_record.affects.size() >= MAX_CHARACTER_AFFECTS) {
            return false;
        }

        reader.skip_whitespace();
        const std::size_t element_start = reader.offset();
        CharacterRecord::Affect affect;
        std::uint32_t seen_fields = 0;
        std::uint32_t affect_mask = 0;
        const bool parsed = reader.parse_object([&](std::string_view key) -> bool {
            if (key == "type") {
                return mark_member_seen(seen_fields, CHAR_AFF_TYPE)
                    && reader.parse_integer(affect.type) && byte_range(affect.type);
            }

            if (key == "duration") {
                return mark_member_seen(seen_fields, CHAR_AFF_DURATION)
                    && reader.parse_integer(affect.duration);
            }

            if (key == "time_phase") {
                return mark_member_seen(seen_fields, CHAR_AFF_TIME_PHASE)
                    && reader.parse_integer(affect.time_phase) && byte_range(affect.time_phase);
            }

            if (key == "modifier") {
                return mark_member_seen(seen_fields, CHAR_AFF_MODIFIER)
                    && reader.parse_integer(affect.modifier) && short_range(affect.modifier);
            }

            if (key == "location") {
                return mark_member_seen(seen_fields, CHAR_AFF_LOCATION)
                    && reader.parse_integer(affect.location) && short_range(affect.location);
            }

            if (key == "counter") {
                return mark_member_seen(seen_fields, CHAR_AFF_COUNTER)
                    && reader.parse_integer(affect.counter) && short_range(affect.counter);
            }

            if (key == "effect_modifier") {
                return mark_member_seen(seen_fields, CHAR_AFF_EFFECT_MODIFIER)
                    && reader.parse_integer(affect.effect_modifier);
            }

            if (key == "flags") {
                return mark_member_seen(seen_fields, CHAR_AFF_FLAGS)
                    && read_flag_array(reader, affect.flags, AFFECTED_FLAGS, affect_mask);
            }

            return false;
        });
        if (!parsed
            || (seen_fields & REQUIRED_CHARACTER_AFFECT_FIELDS)
                != REQUIRED_CHARACTER_AFFECT_FIELDS) {
            return false;
        }

        in_out_combined_mask |= affect_mask;
        affect.source_element.assign(reader.slice_from(element_start));
        out_record.affects.push_back(std::move(affect));
        return true;
    }
} // namespace

bool direct_encode(const CharacterRecord& record, std::string& out_json)
{
    if (!validate_character(record)) {
        return false;
    }

    std::size_t capacity_hint = CHARACTER_BASE_HINT;
    if (!record.source_json.empty()) {
        capacity_hint = record.source_json.size() + EDITED_OUTPUT_HEADROOM;
    }

    JsonWriter writer(capacity_hint);
    writer.literal("{\"abilities\":{\"rolled\":");
    if (!write_abilities(writer, record.rolled_abilities)) {
        return false;
    }

    writer.literal(",\"temporary\":");
    if (!write_abilities(writer, record.temporary_abilities)) {
        return false;
    }

    write_affects(writer, record);
    writer.literal("],\"character_name\":");
    writer.quoted(record.name);
    writer.literal(",\"color_mask\":");
    writer.integer(record.color_mask);
    if (!write_colors(writer, record)) {
        return false;
    }

    write_core_groups(writer, record);
    if (!write_tail_groups(writer, record)) {
        return false;
    }

    out_json = writer.take();
    return true;
}

bool try_direct_decode(std::string_view input, CharacterRecord& out_record)
{
    JsonStreamReader reader(input);
    std::uint32_t root_seen = 0;
    std::uint32_t saved_affected_mask = 0;
    std::uint32_t combined_affected_mask = 0;
    out_record = CharacterRecord { };

    const bool parsed = reader.parse_object([&](std::string_view key) -> bool {
        if (key == "schema_version") {
            return mark_member_seen(root_seen, ROOT_SCHEMA_VERSION)
                && reader.parse_integer(out_record.schema_version)
                && out_record.schema_version == 1;
        }

        if (key == "character_name") {
            return mark_member_seen(root_seen, ROOT_CHARACTER_NAME)
                && reader.parse_string(out_record.name) && valid_character_name(out_record.name)
                && out_record.name.size() <= 12;
        }

        if (key == "title") {
            return mark_member_seen(root_seen, ROOT_TITLE) && reader.parse_string(out_record.title)
                && out_record.title.size() < 80;
        }

        if (key == "description") {
            return mark_member_seen(root_seen, ROOT_DESCRIPTION)
                && reader.parse_string(out_record.description)
                && out_record.description.size() < 512;
        }

        if (key == "identity") {
            return mark_member_seen(root_seen, ROOT_IDENTITY) && read_identity(reader, out_record);
        }

        if (key == "progression") {
            return mark_member_seen(root_seen, ROOT_PROGRESSION)
                && read_progression(reader, out_record);
        }

        if (key == "conditions") {
            return mark_member_seen(root_seen, ROOT_CONDITIONS)
                && read_conditions(reader, out_record);
        }

        if (key == "timers") {
            return mark_member_seen(root_seen, ROOT_TIMERS) && read_timers(reader, out_record);
        }

        if (key == "perception") {
            return mark_member_seen(root_seen, ROOT_PERCEPTION)
                && read_perception(reader, out_record);
        }

        if (key == "state") {
            return mark_member_seen(root_seen, ROOT_STATE) && read_state(reader, out_record);
        }

        if (key == "abilities") {
            std::uint32_t seen_groups = 0;
            const bool abilities_parsed = mark_member_seen(root_seen, ROOT_ABILITIES)
                && reader.parse_object([&](std::string_view group_key) -> bool {
                       if (group_key == "temporary") {
                           return mark_member_seen(seen_groups, ABIL_GROUP_TEMPORARY)
                               && read_abilities(reader, out_record.temporary_abilities);
                       }

                       if (group_key == "rolled") {
                           return mark_member_seen(seen_groups, ABIL_GROUP_ROLLED)
                               && read_abilities(reader, out_record.rolled_abilities);
                       }

                       return false;
                   });
            return abilities_parsed && seen_groups == REQUIRED_ABILITIES_GROUPS;
        }

        if (key == "points") {
            return mark_member_seen(root_seen, ROOT_POINTS) && read_points(reader, out_record);
        }

        if (key == "professions") {
            return mark_member_seen(root_seen, ROOT_PROFESSIONS)
                && read_professions(reader, out_record);
        }

        if (key == "flags") {
            return mark_member_seen(root_seen, ROOT_FLAGS)
                && read_flags(reader, out_record, saved_affected_mask);
        }

        if (key == "color_mask") {
            return mark_member_seen(root_seen, ROOT_COLOR_MASK)
                && read_int32_from_int64(reader, out_record.color_mask);
        }

        if (key == "colors") {
            return mark_member_seen(root_seen, ROOT_COLORS) && read_colors(reader, out_record);
        }

        if (key == "talks") {
            return mark_member_seen(root_seen, ROOT_TALKS) && read_talks(reader, out_record);
        }

        if (key == "skills") {
            return mark_member_seen(root_seen, ROOT_SKILLS) && read_skills(reader, out_record);
        }

        if (key == "affects") {
            if (!mark_member_seen(root_seen, ROOT_AFFECTS)) {
                return false;
            }

            return reader.parse_array([&]() -> bool {
                return read_character_affect(reader, out_record, combined_affected_mask);
            });
        }

        return false;
    });

    reader.skip_whitespace();
    return parsed && reader.at_end()
        && (root_seen & REQUIRED_CHARACTER_ROOT_FIELDS) == REQUIRED_CHARACTER_ROOT_FIELDS
        && combined_affected_mask == saved_affected_mask;
}

} // namespace rots::persistence_codec::detail
