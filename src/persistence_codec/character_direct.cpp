#include "character_names.h"
#include "character_schema_rules.h"
#include "direct_json.h"
#include "json_stream_reader.h"
#include "rots/json/json_writer.h"
#include "schema_stream_helpers.h"
#include "value_rules.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string>
#include <string_view>

namespace rots::persistence_codec::detail {
using namespace persistence_dto;
using json::JsonWriter;
namespace {
    // Invariant: every writer emits object members in strict ASCII lexicographical key order so
    // output matches render(schema(record)) + "\n" byte for byte.

    // Capacity hints only; std::string grows automatically if a record exceeds these estimates.
    constexpr std::size_t CHARACTER_BASE_HINT = 4096;
    constexpr std::size_t EDITED_OUTPUT_HEADROOM = 64;

    // Bit masks for CharacterRecord root members; color_mask and colors are optional on read.
    constexpr std::uint32_t ROOT_SCHEMA_VERSION = 1u << 0;
    constexpr std::uint32_t ROOT_CHARACTER_NAME = 1u << 1;
    constexpr std::uint32_t ROOT_TITLE = 1u << 2;
    constexpr std::uint32_t ROOT_DESCRIPTION = 1u << 3;
    constexpr std::uint32_t ROOT_IDENTITY = 1u << 4;
    constexpr std::uint32_t ROOT_PROGRESSION = 1u << 5;
    constexpr std::uint32_t ROOT_CONDITIONS = 1u << 6;
    constexpr std::uint32_t ROOT_TIMERS = 1u << 7;
    constexpr std::uint32_t ROOT_PERCEPTION = 1u << 8;
    constexpr std::uint32_t ROOT_STATE = 1u << 9;
    constexpr std::uint32_t ROOT_ABILITIES = 1u << 10;
    constexpr std::uint32_t ROOT_POINTS = 1u << 11;
    constexpr std::uint32_t ROOT_PROFESSIONS = 1u << 12;
    constexpr std::uint32_t ROOT_FLAGS = 1u << 13;
    constexpr std::uint32_t ROOT_COLOR_MASK = 1u << 14; // Optional on read.
    constexpr std::uint32_t ROOT_COLORS = 1u << 15; // Optional on read.
    constexpr std::uint32_t ROOT_TALKS = 1u << 16;
    constexpr std::uint32_t ROOT_SKILLS = 1u << 17;
    constexpr std::uint32_t ROOT_AFFECTS = 1u << 18;

    constexpr std::uint32_t REQUIRED_CHARACTER_ROOT_FIELDS = ROOT_SCHEMA_VERSION
        | ROOT_CHARACTER_NAME | ROOT_TITLE | ROOT_DESCRIPTION | ROOT_IDENTITY | ROOT_PROGRESSION
        | ROOT_CONDITIONS | ROOT_TIMERS | ROOT_PERCEPTION | ROOT_STATE | ROOT_ABILITIES
        | ROOT_POINTS | ROOT_PROFESSIONS | ROOT_FLAGS | ROOT_TALKS | ROOT_SKILLS | ROOT_AFFECTS;

    // Bit masks for identity members (all required).
    constexpr std::uint32_t ID_IDNUM = 1u << 0;
    constexpr std::uint32_t ID_RACE = 1u << 1;
    constexpr std::uint32_t ID_SEX = 1u << 2;
    constexpr std::uint32_t ID_BODYTYPE = 1u << 3;
    constexpr std::uint32_t ID_LANGUAGE = 1u << 4;
    constexpr std::uint32_t ID_HOMETOWN = 1u << 5;
    constexpr std::uint32_t ID_WEIGHT = 1u << 6;
    constexpr std::uint32_t ID_HEIGHT = 1u << 7;

    constexpr std::uint32_t REQUIRED_IDENTITY_FIELDS = ID_IDNUM | ID_RACE | ID_SEX | ID_BODYTYPE
        | ID_LANGUAGE | ID_HOMETOWN | ID_WEIGHT | ID_HEIGHT;

    // Bit masks for progression members (all required).
    constexpr std::uint32_t PROG_LEVEL = 1u << 0;
    constexpr std::uint32_t PROG_ALIGNMENT = 1u << 1;
    constexpr std::uint32_t PROG_MINI_LEVEL = 1u << 2;
    constexpr std::uint32_t PROG_MAX_MINI_LEVEL = 1u << 3;
    constexpr std::uint32_t PROG_SPELLS_TO_LEARN = 1u << 4;
    constexpr std::uint32_t PROG_REROLLS = 1u << 5;

    constexpr std::uint32_t REQUIRED_PROGRESSION_FIELDS = PROG_LEVEL | PROG_ALIGNMENT
        | PROG_MINI_LEVEL | PROG_MAX_MINI_LEVEL | PROG_SPELLS_TO_LEARN | PROG_REROLLS;

    // Bit masks for conditions members (all required).
    constexpr std::uint32_t COND_DRUNK = 1u << 0;
    constexpr std::uint32_t COND_FULL = 1u << 1;
    constexpr std::uint32_t COND_THIRST = 1u << 2;

    constexpr std::uint32_t REQUIRED_CONDITION_FIELDS = COND_DRUNK | COND_FULL | COND_THIRST;

    // Bit masks for timers members (all required).
    constexpr std::uint32_t TIMER_BIRTH = 1u << 0;
    constexpr std::uint32_t TIMER_LAST_LOGON = 1u << 1;
    constexpr std::uint32_t TIMER_PLAYED_SECONDS = 1u << 2;
    constexpr std::uint32_t TIMER_RETIRED_ON = 1u << 3;

    constexpr std::uint32_t REQUIRED_TIMER_FIELDS
        = TIMER_BIRTH | TIMER_LAST_LOGON | TIMER_PLAYED_SECONDS | TIMER_RETIRED_ON;

    // Bit masks for perception members (all required).
    constexpr std::uint32_t PERC_RAW = 1u << 0;
    constexpr std::uint32_t PERC_CURRENT = 1u << 1;

    constexpr std::uint32_t REQUIRED_PERCEPTION_FIELDS = PERC_RAW | PERC_CURRENT;

    // Bit masks for state members; tactics, shooting, casting, two_handed, and specialization are
    // optional on read.
    constexpr std::uint32_t STATE_LOAD_ROOM = 1u << 0;
    constexpr std::uint32_t STATE_WIMP_LEVEL = 1u << 1;
    constexpr std::uint32_t STATE_FREEZE_LEVEL = 1u << 2;
    constexpr std::uint32_t STATE_MORALE = 1u << 3;
    constexpr std::uint32_t STATE_OWNER = 1u << 4;
    constexpr std::uint32_t STATE_LEG_ENCUMBRANCE = 1u << 5;
    constexpr std::uint32_t STATE_RP_FLAG = 1u << 6;
    constexpr std::uint32_t STATE_WILL_TEACH = 1u << 7;
    constexpr std::uint32_t STATE_TACTICS = 1u << 8; // Optional on read.
    constexpr std::uint32_t STATE_SHOOTING = 1u << 9; // Optional on read.
    constexpr std::uint32_t STATE_CASTING = 1u << 10; // Optional on read.
    constexpr std::uint32_t STATE_TWO_HANDED = 1u << 11; // Optional on read.
    constexpr std::uint32_t STATE_SPECIALIZATION = 1u << 12; // Optional on read.

    constexpr std::uint32_t REQUIRED_STATE_FIELDS = STATE_LOAD_ROOM | STATE_WIMP_LEVEL
        | STATE_FREEZE_LEVEL | STATE_MORALE | STATE_OWNER | STATE_LEG_ENCUMBRANCE | STATE_RP_FLAG
        | STATE_WILL_TEACH;

    // Bit masks for abilities container members (all required).
    constexpr std::uint32_t ABIL_GROUP_TEMPORARY = 1u << 0;
    constexpr std::uint32_t ABIL_GROUP_ROLLED = 1u << 1;

    constexpr std::uint32_t REQUIRED_ABILITIES_GROUPS = ABIL_GROUP_TEMPORARY | ABIL_GROUP_ROLLED;

    // Bit masks for one Abilities object (all required).
    constexpr std::uint32_t ABIL_STR = 1u << 0;
    constexpr std::uint32_t ABIL_LEA = 1u << 1;
    constexpr std::uint32_t ABIL_INTEL = 1u << 2;
    constexpr std::uint32_t ABIL_WIL = 1u << 3;
    constexpr std::uint32_t ABIL_DEX = 1u << 4;
    constexpr std::uint32_t ABIL_CON = 1u << 5;
    constexpr std::uint32_t ABIL_HIT = 1u << 6;
    constexpr std::uint32_t ABIL_MANA = 1u << 7;
    constexpr std::uint32_t ABIL_MOVE = 1u << 8;

    constexpr std::uint32_t REQUIRED_ABILITY_FIELDS = ABIL_STR | ABIL_LEA | ABIL_INTEL | ABIL_WIL
        | ABIL_DEX | ABIL_CON | ABIL_HIT | ABIL_MANA | ABIL_MOVE;

    // Bit masks for points members (all required).
    constexpr std::uint32_t PTS_BODYPART_HIT = 1u << 0;
    constexpr std::uint32_t PTS_GOLD = 1u << 1;
    constexpr std::uint32_t PTS_EXPERIENCE = 1u << 2;
    constexpr std::uint32_t PTS_SPIRIT = 1u << 3;
    constexpr std::uint32_t PTS_MANA_REGEN = 1u << 4;
    constexpr std::uint32_t PTS_HEALTH_REGEN = 1u << 5;
    constexpr std::uint32_t PTS_MOVE_REGEN = 1u << 6;
    constexpr std::uint32_t PTS_OB = 1u << 7;
    constexpr std::uint32_t PTS_DAMAGE = 1u << 8;
    constexpr std::uint32_t PTS_ENERGY_REGEN = 1u << 9;
    constexpr std::uint32_t PTS_PARRY = 1u << 10;
    constexpr std::uint32_t PTS_DODGE = 1u << 11;
    constexpr std::uint32_t PTS_ENCUMBRANCE = 1u << 12;
    constexpr std::uint32_t PTS_WILLPOWER = 1u << 13;
    constexpr std::uint32_t PTS_SPELL_PEN = 1u << 14;
    constexpr std::uint32_t PTS_SPELL_POWER = 1u << 15;

    constexpr std::uint32_t REQUIRED_POINTS_FIELDS = PTS_BODYPART_HIT | PTS_GOLD | PTS_EXPERIENCE
        | PTS_SPIRIT | PTS_MANA_REGEN | PTS_HEALTH_REGEN | PTS_MOVE_REGEN | PTS_OB | PTS_DAMAGE
        | PTS_ENERGY_REGEN | PTS_PARRY | PTS_DODGE | PTS_ENCUMBRANCE | PTS_WILLPOWER | PTS_SPELL_PEN
        | PTS_SPELL_POWER;

    // Bit masks for professions container (all four required).
    constexpr std::uint32_t PROF_GROUP_MAGE = 1u << 0;
    constexpr std::uint32_t PROF_GROUP_MYSTIC = 1u << 1;
    constexpr std::uint32_t PROF_GROUP_RANGER = 1u << 2;
    constexpr std::uint32_t PROF_GROUP_WARRIOR = 1u << 3;

    constexpr std::uint32_t REQUIRED_PROFESSION_GROUPS
        = PROF_GROUP_MAGE | PROF_GROUP_MYSTIC | PROF_GROUP_RANGER | PROF_GROUP_WARRIOR;

    // Bit masks for one profession entry (all optional on read).
    constexpr std::uint32_t PROF_LEVEL = 1u << 0;
    constexpr std::uint32_t PROF_POINTS = 1u << 1;
    constexpr std::uint32_t PROF_COEFF = 1u << 2;
    constexpr std::uint32_t PROF_EXPERIENCE = 1u << 3;

    // Bit masks for flags container (all required).
    constexpr std::uint32_t FLAGS_PLAYER = 1u << 0;
    constexpr std::uint32_t FLAGS_PREFERENCES = 1u << 1;
    constexpr std::uint32_t FLAGS_AFFECTED = 1u << 2;
    constexpr std::uint32_t FLAGS_HIDE = 1u << 3;

    constexpr std::uint32_t REQUIRED_FLAGS_GROUPS
        = FLAGS_PLAYER | FLAGS_PREFERENCES | FLAGS_AFFECTED | FLAGS_HIDE;

    // Bit masks for one ColorValue object.
    constexpr std::uint32_t COLOR_MODE = 1u << 0;
    constexpr std::uint32_t COLOR_VALUE = 1u << 1;
    constexpr std::uint32_t COLOR_RED = 1u << 2;
    constexpr std::uint32_t COLOR_GREEN = 1u << 3;
    constexpr std::uint32_t COLOR_BLUE = 1u << 4;

    constexpr std::uint32_t ANSI16_COLOR_FIELDS = COLOR_MODE | COLOR_VALUE;
    constexpr std::uint32_t TRUECOLOR_FIELDS
        = COLOR_MODE | COLOR_VALUE | COLOR_RED | COLOR_GREEN | COLOR_BLUE;

    // Bit masks for one color slot object (both optional on read).
    constexpr std::uint32_t SLOT_FOREGROUND = 1u << 0;
    constexpr std::uint32_t SLOT_BACKGROUND = 1u << 1;

    // Bit masks for one character affect entry; effect_modifier is optional on read.
    constexpr std::uint32_t CHAR_AFF_TYPE = 1u << 0;
    constexpr std::uint32_t CHAR_AFF_DURATION = 1u << 1;
    constexpr std::uint32_t CHAR_AFF_TIME_PHASE = 1u << 2;
    constexpr std::uint32_t CHAR_AFF_MODIFIER = 1u << 3;
    constexpr std::uint32_t CHAR_AFF_LOCATION = 1u << 4;
    constexpr std::uint32_t CHAR_AFF_COUNTER = 1u << 5;
    constexpr std::uint32_t CHAR_AFF_EFFECT_MODIFIER = 1u << 6; // Optional on read.
    constexpr std::uint32_t CHAR_AFF_FLAGS = 1u << 7;

    constexpr std::uint32_t REQUIRED_CHARACTER_AFFECT_FIELDS = CHAR_AFF_TYPE | CHAR_AFF_DURATION
        | CHAR_AFF_TIME_PHASE | CHAR_AFF_MODIFIER | CHAR_AFF_LOCATION | CHAR_AFF_COUNTER
        | CHAR_AFF_FLAGS;

    // True when no unnamed high skill slot (>= std::size(SKILLS)) holds a nonzero value.
    [[nodiscard]] bool has_only_named_skills(const CharacterRecord& record) noexcept
    {
        for (std::size_t slot = std::size(SKILLS); slot < SKILL_SLOT_COUNT; ++slot) {
            if (record.skills[slot] != 0) {
                return false;
            }
        }

        return true;
    }

    // Writes one validated Abilities object.
    void write_abilities(JsonWriter& writer, const CharacterRecord::Abilities& abilities)
    {
        writer.literal("{\"con\":");
        writer.number(abilities.constitution);
        writer.literal(",\"dex\":");
        writer.number(abilities.dexterity);
        writer.literal(",\"hit\":");
        writer.number(abilities.hit);
        writer.literal(",\"intel\":");
        writer.number(abilities.intelligence);
        writer.literal(",\"lea\":");
        writer.number(abilities.learning);
        writer.literal(",\"mana\":");
        writer.number(abilities.mana);
        writer.literal(",\"move\":");
        writer.number(abilities.move);
        writer.literal(",\"str\":");
        writer.number(abilities.strength);
        writer.literal(",\"wil\":");
        writer.number(abilities.will);
        writer.raw('}');
    }

    // Writes one validated ColorValue object.
    void write_color_value(JsonWriter& writer, const ColorValue& color)
    {
        if (color.mode == "default") {
            writer.literal("{\"mode\":\"default\"}");
            return;
        }

        if (color.mode == "ansi16") {
            writer.literal("{\"mode\":\"ansi16\",\"value\":");
            writer.number(color.value);
            writer.raw('}');
            return;
        }

        writer.literal("{\"b\":");
        writer.number(color.blue);
        writer.literal(",\"g\":");
        writer.number(color.green);
        writer.literal(",\"mode\":\"truecolor\",\"r\":");
        writer.number(color.red);
        writer.literal(",\"value\":");
        writer.number(color.value);
        writer.raw('}');
    }

    // Closes the abilities object, writes "affects":[ and its elements, and leaves the array open.
    void write_affects(JsonWriter& writer, const CharacterRecord& record)
    {
        writer.literal("},\"affects\":[");
        for (std::size_t index = 0; index < record.affects.size(); ++index) {
            const CharacterRecord::Affect& affect = record.affects[index];
            if (index != 0) {
                writer.raw(',');
            }

            writer.literal("{\"counter\":");
            writer.number(affect.counter);
            writer.literal(",\"duration\":");
            writer.number(affect.duration);
            writer.literal(",\"effect_modifier\":");
            writer.number(affect.effect_modifier);
            writer.literal(",\"flags\":");
            writer.string_list(affect.flags);
            writer.literal(",\"location\":");
            writer.number(affect.location);
            writer.literal(",\"modifier\":");
            writer.number(affect.modifier);
            writer.literal(",\"time_phase\":");
            writer.number(affect.time_phase);
            writer.literal(",\"type\":");
            writer.number(affect.type);
            writer.raw('}');
        }
    }

    // Writes ,"colors":{...} (always emitted even when empty to match schema()).
    void write_colors(JsonWriter& writer, const CharacterRecord& record)
    {
        writer.literal(",\"colors\":{");
        bool first_color = true;
        for (const auto& [slot_key, color_setting] : record.colors) {
            if (!first_color) {
                writer.raw(',');
            }

            first_color = false;
            writer.key(slot_key);
            writer.literal("{\"background\":");
            write_color_value(writer, color_setting.background);
            writer.literal(",\"foreground\":");
            write_color_value(writer, color_setting.foreground);
            writer.raw('}');
        }

        writer.raw('}');
    }

    // Starts with ',' and writes conditions through professions, leaving the professions object
    // open.
    void write_core_groups(JsonWriter& writer, const CharacterRecord& record)
    {
        writer.literal(",\"conditions\":{\"drunk\":");
        writer.number(record.drunk);
        writer.literal(",\"full\":");
        writer.number(record.full);
        writer.literal(",\"thirst\":");
        writer.number(record.thirst);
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
        writer.number(record.bodytype);
        writer.literal(",\"height\":");
        writer.number(record.height);
        writer.literal(",\"hometown\":");
        writer.number(record.hometown);
        writer.literal(",\"idnum\":");
        const std::uint64_t id_number = record.persistent_id.value();
        writer.number(id_number);
        writer.literal(",\"language\":");
        writer.number(record.language);
        writer.literal(",\"race\":");
        writer.number(record.race);
        writer.literal(",\"sex\":");
        writer.number(record.sex);
        writer.literal(",\"weight\":");
        writer.number(record.weight);
        writer.literal("},\"perception\":{\"current\":");
        writer.number(record.perception);
        writer.literal(",\"raw\":");
        writer.number(record.raw_perception);
        writer.literal("},\"points\":{\"bodypart_hit\":[");
        for (std::size_t index = 0; index < BODYPART_HIT_COUNT; ++index) {
            if (index != 0) {
                writer.raw(',');
            }

            writer.number(record.points.bodypart_hit[index]);
        }

        const CharacterRecord::Points& points = record.points;
        writer.literal("],\"damage\":");
        writer.number(points.damage);
        writer.literal(",\"dodge\":");
        writer.number(points.dodge);
        writer.literal(",\"encumbrance\":");
        writer.number(points.encumbrance);
        writer.literal(",\"energy_regen\":");
        writer.number(points.energy_regen);
        writer.literal(",\"experience\":");
        writer.number(points.experience);
        writer.literal(",\"gold\":");
        writer.number(points.gold);
        writer.literal(",\"health_regen\":");
        writer.number(points.health_regen);
        writer.literal(",\"mana_regen\":");
        writer.number(points.mana_regen);
        writer.literal(",\"move_regen\":");
        writer.number(points.move_regen);
        writer.literal(",\"ob\":");
        writer.number(points.offense);
        writer.literal(",\"parry\":");
        writer.number(points.parry);
        writer.literal(",\"spell_pen\":");
        writer.number(points.spell_pen);
        writer.literal(",\"spell_power\":");
        writer.number(points.spell_power);
        writer.literal(",\"spirit\":");
        writer.number(points.spirit);
        writer.literal(",\"willpower\":");
        writer.number(points.willpower);
        writer.literal("},\"professions\":{");
        for (std::size_t index = 0; index < PROFESSION_COUNT; ++index) {
            const CharacterRecord::Profession& profession = record.professions[index];
            if (index != 0) {
                writer.raw(',');
            }

            writer.key(PROFESSION_KEYS[index]);
            writer.literal("{\"coeff\":");
            writer.number(profession.coeff);
            writer.literal(",\"experience\":");
            writer.number(profession.experience);
            writer.literal(",\"level\":");
            writer.number(profession.level);
            writer.literal(",\"points\":");
            writer.number(profession.points);
            writer.raw('}');
        }
    }

    // Closes the professions object, writes progression through title, and closes the root object
    // with a trailing newline. Returns false when owner cannot be written as a player reference.
    [[nodiscard]] bool write_tail_groups(JsonWriter& writer, const CharacterRecord& record)
    {
        writer.literal("},\"progression\":{\"alignment\":");
        writer.number(record.alignment);
        writer.literal(",\"level\":");
        writer.number(record.level);
        writer.literal(",\"max_mini_level\":");
        writer.number(record.max_mini_level);
        writer.literal(",\"mini_level\":");
        writer.number(record.mini_level);
        writer.literal(",\"rerolls\":");
        writer.number(record.rerolls);
        writer.literal(",\"spells_to_learn\":");
        writer.number(record.spells_to_learn);
        writer.literal("},\"schema_version\":1,\"skills\":{");
        bool first_skill = true;
        const std::vector<std::size_t>& skill_slots = sorted_skill_slots();
        for (const std::size_t slot : skill_slots) {
            const std::int32_t skill_value = record.skills[slot];
            if (skill_value == 0) {
                continue;
            }

            if (!first_skill) {
                writer.raw(',');
            }

            first_skill = false;
            writer.key(SKILLS[slot]);
            writer.number(skill_value);
        }

        writer.literal("},\"state\":{\"casting\":");
        writer.number(record.casting);
        writer.literal(",\"freeze_level\":");
        writer.number(record.freeze_level);
        writer.literal(",\"leg_encumbrance\":");
        writer.number(record.leg_encumbrance);
        writer.literal(",\"load_room\":");
        const std::int32_t load_room_number = record.load_room.value();
        writer.number(load_room_number);
        writer.literal(",\"morale\":");
        writer.number(record.morale);
        writer.literal(",\"owner\":");
        if (!write_player_ref(writer, record.owner)) {
            return false;
        }

        writer.literal(",\"rp_flag\":");
        writer.number(record.rp_flag);
        writer.literal(",\"shooting\":");
        writer.number(record.shooting);
        writer.literal(",\"specialization\":");
        writer.number(record.specialization);
        writer.literal(",\"tactics\":");
        writer.number(record.tactics);
        writer.literal(",\"two_handed\":");
        writer.boolean(record.two_handed);
        writer.literal(",\"will_teach\":");
        writer.number(record.will_teach);
        writer.literal(",\"wimp_level\":");
        writer.number(record.wimp_level);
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
            writer.number(talk_value);
        }

        writer.literal("},\"timers\":{\"birth\":");
        writer.number(record.birth);
        writer.literal(",\"last_logon\":");
        writer.number(record.last_logon);
        writer.literal(",\"played_seconds\":");
        writer.number(record.played_seconds);
        writer.literal(",\"retired_on\":");
        writer.number(record.retired_on);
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
                if (!mark_member_seen(seen_fields, ABIL_STR)) {
                    return false;
                }

                return reader.parse_integer(out_abilities.strength);
            }

            if (key == "lea") {
                if (!mark_member_seen(seen_fields, ABIL_LEA)) {
                    return false;
                }

                return reader.parse_integer(out_abilities.learning);
            }

            if (key == "intel") {
                if (!mark_member_seen(seen_fields, ABIL_INTEL)) {
                    return false;
                }

                return reader.parse_integer(out_abilities.intelligence);
            }

            if (key == "wil") {
                if (!mark_member_seen(seen_fields, ABIL_WIL)) {
                    return false;
                }

                return reader.parse_integer(out_abilities.will);
            }

            if (key == "dex") {
                if (!mark_member_seen(seen_fields, ABIL_DEX)) {
                    return false;
                }

                return reader.parse_integer(out_abilities.dexterity);
            }

            if (key == "con") {
                if (!mark_member_seen(seen_fields, ABIL_CON)) {
                    return false;
                }

                return reader.parse_integer(out_abilities.constitution);
            }

            if (key == "hit") {
                if (!mark_member_seen(seen_fields, ABIL_HIT)) {
                    return false;
                }

                return reader.parse_integer(out_abilities.hit);
            }

            if (key == "mana") {
                if (!mark_member_seen(seen_fields, ABIL_MANA)) {
                    return false;
                }

                return reader.parse_integer(out_abilities.mana);
            }

            if (key == "move") {
                if (!mark_member_seen(seen_fields, ABIL_MOVE)) {
                    return false;
                }

                return reader.parse_integer(out_abilities.move);
            }

            return false;
        });
        return parsed && seen_fields == REQUIRED_ABILITY_FIELDS;
    }

    // Reads the abilities container (temporary and rolled) into out_record.
    [[nodiscard]] bool read_abilities_group(JsonStreamReader& reader, CharacterRecord& out_record)
    {
        std::uint32_t seen_groups = 0;
        const bool parsed = reader.parse_object([&](std::string_view group_key) -> bool {
            if (group_key == "temporary") {
                if (!mark_member_seen(seen_groups, ABIL_GROUP_TEMPORARY)) {
                    return false;
                }

                return read_abilities(reader, out_record.temporary_abilities);
            }

            if (group_key == "rolled") {
                if (!mark_member_seen(seen_groups, ABIL_GROUP_ROLLED)) {
                    return false;
                }

                return read_abilities(reader, out_record.rolled_abilities);
            }

            return false;
        });
        return parsed && seen_groups == REQUIRED_ABILITIES_GROUPS;
    }

    // Reads one ColorValue object into out_color.
    [[nodiscard]] bool read_color_value(JsonStreamReader& reader, ColorValue& out_color)
    {
        std::uint32_t seen_fields = 0;
        std::string_view mode_text;
        const bool parsed = reader.parse_object([&](std::string_view key) -> bool {
            if (key == "mode") {
                if (!mark_member_seen(seen_fields, COLOR_MODE)) {
                    return false;
                }

                return reader.parse_plain_string_view(mode_text);
            }

            if (key == "value") {
                if (!mark_member_seen(seen_fields, COLOR_VALUE)) {
                    return false;
                }

                return reader.parse_integer(out_color.value);
            }

            if (key == "r") {
                if (!mark_member_seen(seen_fields, COLOR_RED)) {
                    return false;
                }

                return reader.parse_integer(out_color.red);
            }

            if (key == "g") {
                if (!mark_member_seen(seen_fields, COLOR_GREEN)) {
                    return false;
                }

                return reader.parse_integer(out_color.green);
            }

            if (key == "b") {
                if (!mark_member_seen(seen_fields, COLOR_BLUE)) {
                    return false;
                }

                return reader.parse_integer(out_color.blue);
            }

            return false;
        });
        if (!parsed || (seen_fields & COLOR_MODE) == 0u) {
            return false;
        }

        out_color.mode.assign(mode_text);
        if (mode_text == "default") {
            out_color.value = 0;
            return seen_fields == COLOR_MODE;
        }

        if (mode_text == "ansi16") {
            return seen_fields == ANSI16_COLOR_FIELDS;
        }

        if (mode_text == "truecolor") {
            return seen_fields == TRUECOLOR_FIELDS;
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
                if (!mark_member_seen(seen_fields, ID_IDNUM)) {
                    return false;
                }

                if (!reader.parse_integer(identity_value)) {
                    return false;
                }

                out_record.persistent_id = domain_ids::PersistentId { identity_value };
                return true;
            }

            if (key == "race") {
                if (!mark_member_seen(seen_fields, ID_RACE)) {
                    return false;
                }

                return reader.parse_integer(out_record.race);
            }

            if (key == "sex") {
                if (!mark_member_seen(seen_fields, ID_SEX)) {
                    return false;
                }

                return reader.parse_integer(out_record.sex);
            }

            if (key == "bodytype") {
                if (!mark_member_seen(seen_fields, ID_BODYTYPE)) {
                    return false;
                }

                return reader.parse_integer(out_record.bodytype);
            }

            if (key == "language") {
                if (!mark_member_seen(seen_fields, ID_LANGUAGE)) {
                    return false;
                }

                return reader.parse_integer(out_record.language);
            }

            if (key == "hometown") {
                if (!mark_member_seen(seen_fields, ID_HOMETOWN)) {
                    return false;
                }

                return reader.parse_integer(out_record.hometown);
            }

            if (key == "weight") {
                if (!mark_member_seen(seen_fields, ID_WEIGHT)) {
                    return false;
                }

                return reader.parse_integer(out_record.weight);
            }

            if (key == "height") {
                if (!mark_member_seen(seen_fields, ID_HEIGHT)) {
                    return false;
                }

                return reader.parse_integer(out_record.height);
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
                if (!mark_member_seen(seen_fields, PROG_LEVEL)) {
                    return false;
                }

                return reader.parse_integer(out_record.level);
            }

            if (key == "alignment") {
                if (!mark_member_seen(seen_fields, PROG_ALIGNMENT)) {
                    return false;
                }

                return reader.parse_integer(out_record.alignment);
            }

            if (key == "mini_level") {
                if (!mark_member_seen(seen_fields, PROG_MINI_LEVEL)) {
                    return false;
                }

                return reader.parse_integer(out_record.mini_level);
            }

            if (key == "max_mini_level") {
                if (!mark_member_seen(seen_fields, PROG_MAX_MINI_LEVEL)) {
                    return false;
                }

                return reader.parse_integer(out_record.max_mini_level);
            }

            if (key == "spells_to_learn") {
                if (!mark_member_seen(seen_fields, PROG_SPELLS_TO_LEARN)) {
                    return false;
                }

                return reader.parse_integer(out_record.spells_to_learn);
            }

            if (key == "rerolls") {
                if (!mark_member_seen(seen_fields, PROG_REROLLS)) {
                    return false;
                }

                return reader.parse_integer(out_record.rerolls);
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
                if (!mark_member_seen(seen_fields, COND_DRUNK)) {
                    return false;
                }

                return reader.parse_integer(out_record.drunk);
            }

            if (key == "full") {
                if (!mark_member_seen(seen_fields, COND_FULL)) {
                    return false;
                }

                return reader.parse_integer(out_record.full);
            }

            if (key == "thirst") {
                if (!mark_member_seen(seen_fields, COND_THIRST)) {
                    return false;
                }

                return reader.parse_integer(out_record.thirst);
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
                if (!mark_member_seen(seen_fields, TIMER_BIRTH)) {
                    return false;
                }

                return reader.parse_integer(out_record.birth);
            }

            if (key == "last_logon") {
                if (!mark_member_seen(seen_fields, TIMER_LAST_LOGON)) {
                    return false;
                }

                return reader.parse_integer(out_record.last_logon);
            }

            if (key == "played_seconds") {
                if (!mark_member_seen(seen_fields, TIMER_PLAYED_SECONDS)) {
                    return false;
                }

                return reader.parse_integer(out_record.played_seconds);
            }

            if (key == "retired_on") {
                if (!mark_member_seen(seen_fields, TIMER_RETIRED_ON)) {
                    return false;
                }

                return reader.parse_integer(out_record.retired_on);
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
                if (!mark_member_seen(seen_fields, PERC_RAW)) {
                    return false;
                }

                return reader.parse_integer(out_record.raw_perception);
            }

            if (key == "current") {
                if (!mark_member_seen(seen_fields, PERC_CURRENT)) {
                    return false;
                }

                return reader.parse_integer(out_record.perception);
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
                if (!mark_member_seen(seen_fields, STATE_LOAD_ROOM)) {
                    return false;
                }

                if (!reader.parse_integer(room_number)) {
                    return false;
                }

                out_record.load_room = domain_ids::RoomVnum { room_number };
                return true;
            }

            if (key == "wimp_level") {
                if (!mark_member_seen(seen_fields, STATE_WIMP_LEVEL)) {
                    return false;
                }

                return reader.parse_integer(out_record.wimp_level);
            }

            if (key == "freeze_level") {
                if (!mark_member_seen(seen_fields, STATE_FREEZE_LEVEL)) {
                    return false;
                }

                return reader.parse_integer(out_record.freeze_level);
            }

            if (key == "morale") {
                if (!mark_member_seen(seen_fields, STATE_MORALE)) {
                    return false;
                }

                return reader.parse_integer(out_record.morale);
            }

            if (key == "owner") {
                if (!mark_member_seen(seen_fields, STATE_OWNER)) {
                    return false;
                }

                return read_player_ref(reader, out_record.owner);
            }

            if (key == "leg_encumbrance") {
                if (!mark_member_seen(seen_fields, STATE_LEG_ENCUMBRANCE)) {
                    return false;
                }

                return reader.parse_integer(out_record.leg_encumbrance);
            }

            if (key == "rp_flag") {
                if (!mark_member_seen(seen_fields, STATE_RP_FLAG)) {
                    return false;
                }

                return reader.parse_integer(out_record.rp_flag);
            }

            if (key == "will_teach") {
                if (!mark_member_seen(seen_fields, STATE_WILL_TEACH)) {
                    return false;
                }

                return reader.parse_integer(out_record.will_teach);
            }

            if (key == "tactics") {
                if (!mark_member_seen(seen_fields, STATE_TACTICS)) {
                    return false;
                }

                return reader.parse_integer(out_record.tactics);
            }

            if (key == "shooting") {
                if (!mark_member_seen(seen_fields, STATE_SHOOTING)) {
                    return false;
                }

                return reader.parse_integer(out_record.shooting);
            }

            if (key == "casting") {
                if (!mark_member_seen(seen_fields, STATE_CASTING)) {
                    return false;
                }

                return reader.parse_integer(out_record.casting);
            }

            if (key == "two_handed") {
                if (!mark_member_seen(seen_fields, STATE_TWO_HANDED)) {
                    return false;
                }

                return reader.parse_boolean(out_record.two_handed);
            }

            if (key == "specialization") {
                if (!mark_member_seen(seen_fields, STATE_SPECIALIZATION)) {
                    return false;
                }

                return reader.parse_integer(out_record.specialization);
            }

            return false;
        });
        return parsed && (seen_fields & REQUIRED_STATE_FIELDS) == REQUIRED_STATE_FIELDS;
    }

    // Reads the points group into out_record.points.
    [[nodiscard]] bool read_points(JsonStreamReader& reader, CharacterRecord& out_record)
    {
        std::uint32_t seen_fields = 0;
        CharacterRecord::Points& points = out_record.points;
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

                    const bool parsed_part = reader.parse_integer(points.bodypart_hit[part_index]);
                    ++part_index;
                    return parsed_part;
                });
                return parts_parsed && part_index == BODYPART_HIT_COUNT;
            }

            if (key == "gold") {
                if (!mark_member_seen(seen_fields, PTS_GOLD)) {
                    return false;
                }

                return reader.parse_integer(points.gold);
            }

            if (key == "experience") {
                if (!mark_member_seen(seen_fields, PTS_EXPERIENCE)) {
                    return false;
                }

                return reader.parse_integer(points.experience);
            }

            if (key == "spirit") {
                if (!mark_member_seen(seen_fields, PTS_SPIRIT)) {
                    return false;
                }

                return reader.parse_integer(points.spirit);
            }

            if (key == "mana_regen") {
                if (!mark_member_seen(seen_fields, PTS_MANA_REGEN)) {
                    return false;
                }

                return reader.parse_integer(points.mana_regen);
            }

            if (key == "health_regen") {
                if (!mark_member_seen(seen_fields, PTS_HEALTH_REGEN)) {
                    return false;
                }

                return reader.parse_integer(points.health_regen);
            }

            if (key == "move_regen") {
                if (!mark_member_seen(seen_fields, PTS_MOVE_REGEN)) {
                    return false;
                }

                return reader.parse_integer(points.move_regen);
            }

            if (key == "ob") {
                if (!mark_member_seen(seen_fields, PTS_OB)) {
                    return false;
                }

                return reader.parse_integer(points.offense);
            }

            if (key == "damage") {
                if (!mark_member_seen(seen_fields, PTS_DAMAGE)) {
                    return false;
                }

                return reader.parse_integer(points.damage);
            }

            if (key == "energy_regen") {
                if (!mark_member_seen(seen_fields, PTS_ENERGY_REGEN)) {
                    return false;
                }

                return reader.parse_integer(points.energy_regen);
            }

            if (key == "parry") {
                if (!mark_member_seen(seen_fields, PTS_PARRY)) {
                    return false;
                }

                return reader.parse_integer(points.parry);
            }

            if (key == "dodge") {
                if (!mark_member_seen(seen_fields, PTS_DODGE)) {
                    return false;
                }

                return reader.parse_integer(points.dodge);
            }

            if (key == "encumbrance") {
                if (!mark_member_seen(seen_fields, PTS_ENCUMBRANCE)) {
                    return false;
                }

                return reader.parse_integer(points.encumbrance);
            }

            if (key == "willpower") {
                if (!mark_member_seen(seen_fields, PTS_WILLPOWER)) {
                    return false;
                }

                return reader.parse_integer(points.willpower);
            }

            if (key == "spell_pen") {
                if (!mark_member_seen(seen_fields, PTS_SPELL_PEN)) {
                    return false;
                }

                return reader.parse_integer(points.spell_pen);
            }

            if (key == "spell_power") {
                if (!mark_member_seen(seen_fields, PTS_SPELL_POWER)) {
                    return false;
                }

                return reader.parse_integer(points.spell_power);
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
        return reader.parse_object([&](std::string_view key) -> bool {
            if (key == "level") {
                if (!mark_member_seen(seen_fields, PROF_LEVEL)) {
                    return false;
                }

                return reader.parse_integer(out_profession.level);
            }

            if (key == "points") {
                if (!mark_member_seen(seen_fields, PROF_POINTS)) {
                    return false;
                }

                return reader.parse_integer(out_profession.points);
            }

            if (key == "coeff") {
                if (!mark_member_seen(seen_fields, PROF_COEFF)) {
                    return false;
                }

                return reader.parse_integer(out_profession.coeff);
            }

            if (key == "experience") {
                if (!mark_member_seen(seen_fields, PROF_EXPERIENCE)) {
                    return false;
                }

                return reader.parse_integer(out_profession.experience);
            }

            return false;
        });
    }

    // Reads the professions group into out_record.professions.
    [[nodiscard]] bool read_professions(JsonStreamReader& reader, CharacterRecord& out_record)
    {
        std::uint32_t seen_groups = 0;
        const bool parsed = reader.parse_object([&](std::string_view key) -> bool {
            std::size_t profession_index = 0;
            while (
                profession_index < PROFESSION_COUNT && PROFESSION_KEYS[profession_index] != key) {
                ++profession_index;
            }

            if (profession_index == PROFESSION_COUNT) {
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

    // Reads the flags group into out_record.
    [[nodiscard]] bool read_flags(JsonStreamReader& reader, CharacterRecord& out_record)
    {
        std::uint32_t seen_groups = 0;
        const bool parsed = reader.parse_object([&](std::string_view key) -> bool {
            if (key == "player") {
                if (!mark_member_seen(seen_groups, FLAGS_PLAYER)) {
                    return false;
                }

                return read_flag_array(reader, out_record.player_flags);
            }

            if (key == "preferences") {
                if (!mark_member_seen(seen_groups, FLAGS_PREFERENCES)) {
                    return false;
                }

                return read_flag_array(reader, out_record.preference_flags);
            }

            if (key == "affected") {
                if (!mark_member_seen(seen_groups, FLAGS_AFFECTED)) {
                    return false;
                }

                return read_flag_array(reader, out_record.affected_flags);
            }

            if (key == "hide") {
                if (!mark_member_seen(seen_groups, FLAGS_HIDE)) {
                    return false;
                }

                return read_flag_array(reader, out_record.hide_flags);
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

            std::string owned_key(slot_key);
            const auto [slot_entry, inserted] = in_out_record.colors.try_emplace(std::move(owned_key));
            if (!inserted) {
                return false;
            }

            ColorSetting& slot_setting = slot_entry->second;
            std::uint32_t seen_fields = 0;
            return reader.parse_object([&](std::string_view channel_key) -> bool {
                if (channel_key == "foreground") {
                    if (!mark_member_seen(seen_fields, SLOT_FOREGROUND)) {
                        return false;
                    }

                    return read_color_value(reader, slot_setting.foreground);
                }

                if (channel_key == "background") {
                    if (!mark_member_seen(seen_fields, SLOT_BACKGROUND)) {
                        return false;
                    }

                    return read_color_value(reader, slot_setting.background);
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
            while (language_index < LANGUAGE_SLOT_COUNT
                && SKILLS[FIRST_LANGUAGE_SLOT + language_index] != language_key) {
                ++language_index;
            }

            if (language_index == LANGUAGE_SLOT_COUNT) {
                return false;
            }

            const std::uint32_t language_bit = 1u << language_index;
            if (!mark_member_seen(seen_languages, language_bit)) {
                return false;
            }

            return reader.parse_integer(out_record.talks[language_index]);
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
            return reader.parse_integer(out_record.skills[slot]);
        });
    }

    // Reads one character affect element and appends it to in_out_record.affects.
    [[nodiscard]] bool read_character_affect(
        JsonStreamReader& reader, CharacterRecord& in_out_record)
    {
        // Allocation bound; validate_character() owns the limit.
        if (in_out_record.affects.size() >= MAX_CHARACTER_AFFECTS) {
            return false;
        }

        reader.skip_whitespace();
        const std::size_t element_start = reader.offset();
        CharacterRecord::Affect affect;
        std::uint32_t seen_fields = 0;
        const bool parsed = reader.parse_object([&](std::string_view key) -> bool {
            if (key == "type") {
                if (!mark_member_seen(seen_fields, CHAR_AFF_TYPE)) {
                    return false;
                }

                return reader.parse_integer(affect.type);
            }

            if (key == "duration") {
                if (!mark_member_seen(seen_fields, CHAR_AFF_DURATION)) {
                    return false;
                }

                return reader.parse_integer(affect.duration);
            }

            if (key == "time_phase") {
                if (!mark_member_seen(seen_fields, CHAR_AFF_TIME_PHASE)) {
                    return false;
                }

                return reader.parse_integer(affect.time_phase);
            }

            if (key == "modifier") {
                if (!mark_member_seen(seen_fields, CHAR_AFF_MODIFIER)) {
                    return false;
                }

                return reader.parse_integer(affect.modifier);
            }

            if (key == "location") {
                if (!mark_member_seen(seen_fields, CHAR_AFF_LOCATION)) {
                    return false;
                }

                return reader.parse_integer(affect.location);
            }

            if (key == "counter") {
                if (!mark_member_seen(seen_fields, CHAR_AFF_COUNTER)) {
                    return false;
                }

                return reader.parse_integer(affect.counter);
            }

            if (key == "effect_modifier") {
                if (!mark_member_seen(seen_fields, CHAR_AFF_EFFECT_MODIFIER)) {
                    return false;
                }

                return reader.parse_integer(affect.effect_modifier);
            }

            if (key == "flags") {
                if (!mark_member_seen(seen_fields, CHAR_AFF_FLAGS)) {
                    return false;
                }

                return read_flag_array(reader, affect.flags);
            }

            return false;
        });
        if (!parsed
            || (seen_fields & REQUIRED_CHARACTER_AFFECT_FIELDS)
                != REQUIRED_CHARACTER_AFFECT_FIELDS) {
            return false;
        }

        const std::string_view slice = reader.slice_from(element_start);
        affect.source_element.assign(slice);
        in_out_record.affects.push_back(std::move(affect));
        return true;
    }

    // Reads all root members of a canonical CharacterRecord JSON document into out_record.
    [[nodiscard]] bool read_character_members(std::string_view input, CharacterRecord& out_record)
    {
        JsonStreamReader reader(input);
        reader.skip_edge_whitespace();
        if (!reader.has_more() || reader.peek() != '{') {
            return false;
        }

        std::uint32_t root_seen = 0;
        out_record = CharacterRecord { };

        const bool parsed = reader.parse_object([&](std::string_view key) -> bool {
            if (key == "schema_version") {
                if (!mark_member_seen(root_seen, ROOT_SCHEMA_VERSION)) {
                    return false;
                }

                return reader.parse_integer(out_record.schema_version);
            }

            if (key == "character_name") {
                if (!mark_member_seen(root_seen, ROOT_CHARACTER_NAME)) {
                    return false;
                }

                return reader.parse_string(out_record.name);
            }

            if (key == "title") {
                if (!mark_member_seen(root_seen, ROOT_TITLE)) {
                    return false;
                }

                return reader.parse_string(out_record.title);
            }

            if (key == "description") {
                if (!mark_member_seen(root_seen, ROOT_DESCRIPTION)) {
                    return false;
                }

                return reader.parse_string(out_record.description);
            }

            if (key == "identity") {
                if (!mark_member_seen(root_seen, ROOT_IDENTITY)) {
                    return false;
                }

                return read_identity(reader, out_record);
            }

            if (key == "progression") {
                if (!mark_member_seen(root_seen, ROOT_PROGRESSION)) {
                    return false;
                }

                return read_progression(reader, out_record);
            }

            if (key == "conditions") {
                if (!mark_member_seen(root_seen, ROOT_CONDITIONS)) {
                    return false;
                }

                return read_conditions(reader, out_record);
            }

            if (key == "timers") {
                if (!mark_member_seen(root_seen, ROOT_TIMERS)) {
                    return false;
                }

                return read_timers(reader, out_record);
            }

            if (key == "perception") {
                if (!mark_member_seen(root_seen, ROOT_PERCEPTION)) {
                    return false;
                }

                return read_perception(reader, out_record);
            }

            if (key == "state") {
                if (!mark_member_seen(root_seen, ROOT_STATE)) {
                    return false;
                }

                return read_state(reader, out_record);
            }

            if (key == "abilities") {
                if (!mark_member_seen(root_seen, ROOT_ABILITIES)) {
                    return false;
                }

                return read_abilities_group(reader, out_record);
            }

            if (key == "points") {
                if (!mark_member_seen(root_seen, ROOT_POINTS)) {
                    return false;
                }

                return read_points(reader, out_record);
            }

            if (key == "professions") {
                if (!mark_member_seen(root_seen, ROOT_PROFESSIONS)) {
                    return false;
                }

                return read_professions(reader, out_record);
            }

            if (key == "flags") {
                if (!mark_member_seen(root_seen, ROOT_FLAGS)) {
                    return false;
                }

                return read_flags(reader, out_record);
            }

            if (key == "color_mask") {
                if (!mark_member_seen(root_seen, ROOT_COLOR_MASK)) {
                    return false;
                }

                return reader.parse_integer(out_record.color_mask);
            }

            if (key == "colors") {
                if (!mark_member_seen(root_seen, ROOT_COLORS)) {
                    return false;
                }

                return read_colors(reader, out_record);
            }

            if (key == "talks") {
                if (!mark_member_seen(root_seen, ROOT_TALKS)) {
                    return false;
                }

                return read_talks(reader, out_record);
            }

            if (key == "skills") {
                if (!mark_member_seen(root_seen, ROOT_SKILLS)) {
                    return false;
                }

                return read_skills(reader, out_record);
            }

            if (key == "affects") {
                if (!mark_member_seen(root_seen, ROOT_AFFECTS)) {
                    return false;
                }

                return reader.parse_array(
                    [&]() -> bool { return read_character_affect(reader, out_record); });
            }

            return false;
        });

        reader.skip_edge_whitespace();
        return parsed && reader.at_end()
            && (root_seen & REQUIRED_CHARACTER_ROOT_FIELDS) == REQUIRED_CHARACTER_ROOT_FIELDS;
    }
} // namespace

bool direct_encode(const CharacterRecord& record, std::string& out_json)
{
    if (!validate_character(record)) {
        return false;
    }

    if (!has_only_named_skills(record)) {
        return false;
    }

    std::size_t capacity_hint = CHARACTER_BASE_HINT;
    if (!record.source_json.empty()) {
        capacity_hint = record.source_json.size() + EDITED_OUTPUT_HEADROOM;
    }

    JsonWriter writer(capacity_hint);
    writer.literal("{\"abilities\":{\"rolled\":");
    write_abilities(writer, record.rolled_abilities);
    writer.literal(",\"temporary\":");
    write_abilities(writer, record.temporary_abilities);
    write_affects(writer, record);
    writer.literal("],\"character_name\":");
    writer.quoted(record.name);
    writer.literal(",\"color_mask\":");
    writer.number(record.color_mask);
    write_colors(writer, record);
    write_core_groups(writer, record);
    if (!write_tail_groups(writer, record)) {
        return false;
    }

    out_json = writer.take();
    return true;
}

bool try_direct_decode(std::string_view input, CharacterRecord& out_record)
{
    if (!read_character_members(input, out_record)) {
        return false;
    }

    return validate_character(out_record);
}

} // namespace rots::persistence_codec::detail
