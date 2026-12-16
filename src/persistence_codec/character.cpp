#include "character_names.h"
#include "rots/persistence_codec/identity.h"
#include "schema.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace rots::persistence_codec::detail {
using namespace persistence_dto;
namespace {
    [[nodiscard]] bool byte_range(std::int32_t number)
    {
        return number >= 0 && number <= 255;
    }

    [[nodiscard]] bool short_range(std::int32_t number)
    {
        return number >= -32768 && number <= 32767;
    }

    [[nodiscard]] bool signed_byte(std::int32_t number)
    {
        return number >= -128 && number <= 127;
    }

    [[nodiscard]] bool abilities(Fields fields, CharacterRecord::Abilities& in_out_ability)
    {
        return fields.field("str", in_out_ability.strength)
            && fields.field("lea", in_out_ability.learning)
            && fields.field("intel", in_out_ability.intelligence)
            && fields.field("wil", in_out_ability.will)
            && fields.field("dex", in_out_ability.dexterity)
            && fields.field("con", in_out_ability.constitution)
            && fields.field("hit", in_out_ability.hit)
            && fields.field("mana", in_out_ability.mana)
            && fields.field("move", in_out_ability.move)

            && signed_byte(in_out_ability.strength)
            && signed_byte(in_out_ability.learning)
            && signed_byte(in_out_ability.intelligence)
            && signed_byte(in_out_ability.will)
            && signed_byte(in_out_ability.dexterity)
            && signed_byte(in_out_ability.constitution)
            && short_range(in_out_ability.mana)
            && short_range(in_out_ability.move);
    }

    [[nodiscard]] bool points(Fields fields, CharacterRecord::Points& in_out_values)
    {
        return fields.sequence("bodypart_hit", in_out_values.bodypart_hit)
            && in_out_values.bodypart_hit.size() == 11
            && std::all_of(
                in_out_values.bodypart_hit.begin(), in_out_values.bodypart_hit.end(), byte_range)
            && fields.field("gold", in_out_values.gold)
            && fields.field("experience", in_out_values.experience)
            && fields.field("spirit", in_out_values.spirit)
            && fields.field("mana_regen", in_out_values.mana_regen)
            && fields.field("health_regen", in_out_values.health_regen)
            && fields.field("move_regen", in_out_values.move_regen)
            && fields.field("ob", in_out_values.offense)
            && fields.field("damage", in_out_values.damage)
            && fields.field("energy_regen", in_out_values.energy_regen)
            && fields.field("parry", in_out_values.parry)
            && fields.field("dodge", in_out_values.dodge)
            && fields.field("encumbrance", in_out_values.encumbrance)
            && fields.field("willpower", in_out_values.willpower)
            && fields.field("spell_pen", in_out_values.spell_pen)
            && fields.field("spell_power", in_out_values.spell_power)

            && short_range(in_out_values.offense)
            && short_range(in_out_values.damage)
            && short_range(in_out_values.energy_regen)
            && short_range(in_out_values.parry)
            && short_range(in_out_values.dodge)
            && short_range(in_out_values.encumbrance)
            && short_range(in_out_values.willpower)
            && short_range(in_out_values.spell_pen)
            && short_range(in_out_values.spell_power);
    }

    // Maps the four professions. points and coeff must agree when both are set.
    [[nodiscard]] bool professions(Fields group, CharacterRecord& in_out_record)
    {
        constexpr std::string_view keys[] = { "mage", "mystic", "ranger", "warrior" };
        // The server reserves the retired key even if mystic is also present.
        if (group.node.fields.count("cleric")
            || in_out_record.professions.size() != std::size(keys)) {
            return false;
        }

        for (std::size_t index = 0; index < in_out_record.professions.size(); ++index) {
            auto& profession = in_out_record.professions[index];
            const auto map_profession = [&](Fields fields) -> bool {
                return fields.field("level", profession.level, Presence::OPTIONAL)
                    && fields.field("points", profession.points, Presence::OPTIONAL)
                    && fields.field("coeff", profession.coeff, Presence::OPTIONAL)
                    && fields.field("experience", profession.experience, Presence::OPTIONAL)
                    && (!profession.points || !profession.coeff
                        || profession.points == profession.coeff);
            };
            if (!group.member(keys[index], map_profession)) {
                return false;
            }
        }

        return group.shape('{');
    }

    // Maps a list of flag names. Returns false on a name missing from table.
    template <std::size_t Count>
    [[nodiscard]] bool flags(Fields fields, std::string_view key,
        std::vector<std::string>& in_out_values, const Flag (&table)[Count])
    {
        if (!fields.sequence(key, in_out_values)) {
            return false;
        }

        for (const auto& name : in_out_values) {
            const auto is_named = [&](const Flag& entry) -> bool { return entry.name == name; };
            if (std::none_of(std::begin(table), std::end(table), is_named)) {
                return false;
            }
        }

        return true;
    }

    [[nodiscard]] bool affect(Fields fields, CharacterRecord::Affect& in_out_entry)
    {
        return fields.field("type", in_out_entry.type)
            && fields.field("duration", in_out_entry.duration)
            && fields.field("time_phase", in_out_entry.time_phase)
            && fields.field("modifier", in_out_entry.modifier)
            && fields.field("location", in_out_entry.location)
            && fields.field("counter", in_out_entry.counter)
            && fields.field("effect_modifier", in_out_entry.effect_modifier, Presence::OPTIONAL)
            && flags(fields, "flags", in_out_entry.flags, AFFECTED_FLAGS)
            && byte_range(in_out_entry.time_phase)
            && byte_range(in_out_entry.type)
            && short_range(in_out_entry.modifier)
            && short_range(in_out_entry.location)
            && short_range(in_out_entry.counter);
    }

    // Saved skill names, indexed by skill number.
    constexpr std::string_view SKILLS[] = {
        // Slots 0-5
        "barehanded",
        "slashing",
        "concussion",
        "whips_flails",
        "piercing",
        "spears",
        // Slots 6-11
        "axes",
        "natural_attacks",
        "swimming",
        "two_handed",
        "weapon_mastery",
        "parry",
        // Slots 12-17
        "kick",
        "bash",
        "rescue",
        "berserk",
        "find_weakness",
        "block_exit",
        // Slots 18-23
        "wild_swing",
        "leadership",
        "riposte",
        "dodge",
        "fast_attack",
        "sneak",
        // Slots 24-29
        "hide",
        "ambush",
        "track",
        "pick_lock",
        "search",
        "animals",
        // Slots 30-35
        "gather_herbs",
        "stealth",
        "awareness",
        "ride",
        "accuracy",
        "tame",
        // Slots 36-41
        "calm",
        "whistle",
        "stalking",
        "travelling",
        "recruit",
        "detect_hidden",
        // Slots 42-47
        "evasion",
        "poison",
        "resist_poison",
        "curing_saturation",
        "restlessness",
        "resist_magic",
        // Slots 48-53
        "slow_digestion",
        "dispel_regeneration",
        "insight",
        "pragmatism",
        "haze",
        "fear",
        // Slots 54-59
        "divination",
        "rend",
        "sanctuary",
        "vitality",
        "terror",
        "refresh_all",
        // Slots 60-65
        "enchant_weapon",
        "archery",
        "summon",
        "hallucinate",
        "regeneration",
        "guardian",
        // Slots 66-71
        "infravision",
        "curse",
        "revive",
        "detect_magic",
        "shift",
        "magic_missile",
        // Slots 72-77
        "reveal_life",
        "locate_living",
        "cure_self",
        "chill_ray",
        "blink",
        "freeze",
        // Slots 78-83
        "lightning_bolt",
        "vitalize_self",
        "flash",
        "earthquake",
        "create_light",
        "death_ward",
        // Slots 84-89
        "dark_bolt",
        "mist_of_baazunga",
        "mind_block",
        "remove_poison",
        "beacon",
        "protection",
        // Slots 90-95
        "blaze",
        "firebolt",
        "relocate",
        "cone_of_cold",
        "identify",
        "bend_time",
        // Slots 96-101
        "fireball",
        "locate_life",
        "searing_darkness",
        "lightning_strike",
        "word_of_pain",
        "word_of_sight",
        // Slots 102-107
        "word_of_agony",
        "shout_of_pain",
        "word_of_shock",
        "spear_of_darkness",
        "leach",
        "black_arrow",
        // Slots 108-113
        "shield",
        "detect_evil",
        "blind",
        "confuse",
        "expose_elements",
        "bite",
        // Slots 114-119
        "swipe",
        "maul",
        "asphyxiation",
        "power_of_arda",
        "activity",
        "rage",
        // Slots 120-125
        "anger",
        "animal_language",
        "human_language",
        "orcish_language",
        "mark",
        "trash",
        // Slots 126-131
        "trash",
        "nothing",
        "wind_blast",
        "fame_war",
        "skill_130",
        "defend",
        // Slots 132-137
        "skill_132",
        "skill_133",
        "skill_134",
        "skill_135",
        "skill_136",
        "skill_137",
        // Slots 138-143
        "skill_138",
        "skill_139",
        "skill_140",
        "skill_141",
        "skill_142",
        "skill_143",
        // Slots 144-149
        "skill_144",
        "skill_145",
        "skill_146",
        "skill_147",
        "skill_148",
        "skill_149",
        // Slots 150-155
        "skill_150",
        "skill_151",
        "smash",
        "frenzy",
        "stomp",
        "skill_155",
        // Slots 156-161
        "cleave",
        "overrun",
        "mass_regeneration",
        "mass_vitality",
        "mass_insight",
        "resist_fire",
        // Slots 162-166
        "resist_cold",
        "resist_lightning",
        "resist_illusion",
        "resist_physical",
        "resist_dark",
    };

    // The second "trash" slot: its name is taken by slot 125, so it can only be zero.
    constexpr std::size_t UNNAMED_SKILL_SLOT = 126;

    // Skill number of the first entry in CharacterRecord::talks.
    constexpr std::size_t FIRST_LANGUAGE_SLOT = 121;

    // The proficiency list that named_values maps.
    enum class NamedTable {
        SKILLS, // All 256 skill slots.
        LANGUAGES // The three languages, starting at FIRST_LANGUAGE_SLOT.
    };

    // Maps nonzero skill or language values by name. Returns false on an unknown name or a value
    // outside 0-255.
    [[nodiscard]] bool named_values(
        Fields fields, std::vector<std::int32_t>& in_out_values, NamedTable table)
    {
        std::size_t expected_size = 256;
        if (table == NamedTable::LANGUAGES) {
            expected_size = 3;
        }

        if (!fields.shape('{') || in_out_values.size() != expected_size) {
            return false;
        }

        std::size_t recognized = 0;
        for (std::size_t index = 0; index < in_out_values.size(); ++index) {
            if (index == UNNAMED_SKILL_SLOT) {
                if (in_out_values[index]) {
                    return false;
                }

                continue;
            }

            if (fields.writing && !in_out_values[index]) {
                continue;
            }

            std::size_t slot = index;
            if (table == NamedTable::LANGUAGES) {
                slot += FIRST_LANGUAGE_SLOT;
            }

            std::string name;
            if (slot < std::size(SKILLS)) {
                name = SKILLS[slot];
            } else {
                name = "skill_" + std::to_string(slot);
            }

            if (!fields.writing && !fields.node.fields.count(name)) {
                continue;
            }

            if (!fields.field(name, in_out_values[index]) || !byte_range(in_out_values[index])) {
                return false;
            }

            ++recognized;
        }

        return recognized == fields.node.fields.size();
    }

    // True when the record fits the server's field widths and affected_flags is the union of its
    // affects' flags.
    [[nodiscard]] bool ranges(const CharacterRecord& record)
    {
        std::set<std::string> combined;
        for (const auto& effect : record.affects) {
            combined.insert(effect.flags.begin(), effect.flags.end());
        }

        const std::set<std::string> saved(
            record.affected_flags.begin(), record.affected_flags.end());
        return combined == saved && valid_character_name(record.name) && record.name.size() <= 12
            && record.title.size() < 80 && record.description.size() < 512

            && byte_range(record.race)
            && byte_range(record.sex)
            && byte_range(record.bodytype)
            && byte_range(record.language)
            && byte_range(record.level)
            && byte_range(record.rerolls)
            && byte_range(record.freeze_level)
            && short_range(record.hometown)
            && record.affects.size() <= 32
            && record.tactics >= 1 && record.tactics <= 5
            && record.shooting >= 1 && record.shooting <= 3
            && record.casting >= 1 && record.casting <= 3
            && record.specialization >= 0 && record.specialization < 20;
    }
} // namespace

bool schema(Fields fields, CharacterRecord& in_out_record)
{
    const auto map_identity = [&](Fields group) -> bool {
        return group.field("idnum", in_out_record.persistent_id)
            && group.field("race", in_out_record.race)
            && group.field("sex", in_out_record.sex)
            && group.field("bodytype", in_out_record.bodytype)
            && group.field("language", in_out_record.language)
            && group.field("hometown", in_out_record.hometown)
            && group.field("weight", in_out_record.weight)
            && group.field("height", in_out_record.height);
    };
    const auto map_progression = [&](Fields group) -> bool {
        return group.field("level", in_out_record.level)
            && group.field("alignment", in_out_record.alignment)
            && group.field("mini_level", in_out_record.mini_level)
            && group.field("max_mini_level", in_out_record.max_mini_level)
            && group.field("spells_to_learn", in_out_record.spells_to_learn)
            && group.field("rerolls", in_out_record.rerolls);
    };
    const auto map_conditions = [&](Fields group) -> bool {
        return group.field("drunk", in_out_record.drunk)
            && group.field("full", in_out_record.full)
            && group.field("thirst", in_out_record.thirst);
    };
    const auto map_timers = [&](Fields group) -> bool {
        return group.field("birth", in_out_record.birth)
            && group.field("last_logon", in_out_record.last_logon)
            && group.field("played_seconds", in_out_record.played_seconds)
            && group.field("retired_on", in_out_record.retired_on);
    };
    const auto map_perception = [&](Fields group) -> bool {
        return group.field("raw", in_out_record.raw_perception)
            && group.field("current", in_out_record.perception);
    };
    const auto map_state = [&](Fields group) -> bool {
        return group.field("load_room", in_out_record.load_room)
            && group.field("wimp_level", in_out_record.wimp_level)
            && group.field("freeze_level", in_out_record.freeze_level)
            && group.field("morale", in_out_record.morale)
            && group.field("owner", in_out_record.owner)
            && group.field("leg_encumbrance", in_out_record.leg_encumbrance)
            && group.field("rp_flag", in_out_record.rp_flag)
            && group.field("will_teach", in_out_record.will_teach)
            && group.field("tactics", in_out_record.tactics, Presence::OPTIONAL)
            && group.field("shooting", in_out_record.shooting, Presence::OPTIONAL)
            && group.field("casting", in_out_record.casting, Presence::OPTIONAL)
            && group.field("two_handed", in_out_record.two_handed, Presence::OPTIONAL)
            && group.field(
                "specialization", in_out_record.specialization, Presence::OPTIONAL);
    };
    const auto map_abilities = [&](Fields group) -> bool {
        const auto map_temporary = [&](Fields values) -> bool {
            return abilities(values, in_out_record.temporary_abilities);
        };
        const auto map_rolled = [&](Fields values) -> bool {
            return abilities(values, in_out_record.rolled_abilities);
        };
        return group.member("temporary", map_temporary) && group.member("rolled", map_rolled);
    };
    const auto map_points = [&](Fields group) -> bool {
        return points(group, in_out_record.points);
    };
    const auto map_professions = [&](Fields group) -> bool {
        return professions(group, in_out_record);
    };
    const auto map_flags = [&](Fields group) -> bool {
        return flags(group, "player", in_out_record.player_flags, PLAYER_FLAGS)
            && flags(group, "preferences", in_out_record.preference_flags, PREFERENCE_FLAGS)
            && flags(group, "affected", in_out_record.affected_flags, AFFECTED_FLAGS)
            && flags(group, "hide", in_out_record.hide_flags, HIDE_FLAGS);
    };
    const auto map_talks = [&](Fields group) -> bool {
        return named_values(group, in_out_record.talks, NamedTable::LANGUAGES);
    };
    const auto map_skills = [&](Fields group) -> bool {
        return named_values(group, in_out_record.skills, NamedTable::SKILLS);
    };
    return fields.field("schema_version", in_out_record.schema_version)
        && in_out_record.schema_version == 1
        && fields.field("character_name", in_out_record.name)
        && fields.field("title", in_out_record.title)
        && fields.field("description", in_out_record.description)
        && fields.member("identity", map_identity)
        && fields.member("progression", map_progression)
        && fields.member("conditions", map_conditions)
        && fields.member("timers", map_timers)
        && fields.member("perception", map_perception)
        && fields.member("state", map_state)
        && fields.member("abilities", map_abilities)
        && fields.member("points", map_points)
        && fields.member("professions", map_professions)
        && fields.member("flags", map_flags)
        && fields.field("color_mask", in_out_record.color_mask, Presence::OPTIONAL)
        && colors(fields, in_out_record.colors, ColorOwner::CHARACTER)
        && fields.member("talks", map_talks)
        && fields.member("skills", map_skills)
        && fields.array("affects", in_out_record.affects, affect)
        && ranges(in_out_record);
}
} // namespace rots::persistence_codec::detail
