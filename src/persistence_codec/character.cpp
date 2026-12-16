#include "character_names.h"
#include "rots/persistence_codec/identity.h"
#include "schema.h"
#include <algorithm>
#include <iterator>
#include <set>

namespace rots::persistence_codec::detail {
using namespace persistence_dto;
namespace {
    bool byte_range(std::int32_t number)
    {
        return number >= 0 && number <= 255;
    }
    bool short_range(std::int32_t number)
    {
        return number >= -32768 && number <= 32767;
    }
    bool signed_byte(std::int32_t number)
    {
        return number >= -128 && number <= 127;
    }

    bool abilities(Fields fields, CharacterRecord::Abilities& ability)
    {
        return fields.field("str", ability.strength)
            && fields.field("lea", ability.learning)
            && fields.field("intel", ability.intelligence)
            && fields.field("wil", ability.will)
            && fields.field("dex", ability.dexterity)
            && fields.field("con", ability.constitution)
            && fields.field("hit", ability.hit)
            && fields.field("mana", ability.mana)
            && fields.field("move", ability.move)

            && signed_byte(ability.strength)
            && signed_byte(ability.learning)
            && signed_byte(ability.intelligence)
            && signed_byte(ability.will)
            && signed_byte(ability.dexterity)
            && signed_byte(ability.constitution)
            && short_range(ability.mana) && short_range(ability.move);
    }

    bool points(Fields fields, CharacterRecord::Points& values)
    {
        return fields.sequence("bodypart_hit", values.bodypart_hit) && values.bodypart_hit.size() == 11
            && std::all_of(values.bodypart_hit.begin(), values.bodypart_hit.end(), byte_range)
            && fields.field("gold", values.gold)
            && fields.field("experience", values.experience)
            && fields.field("spirit", values.spirit)
            && fields.field("mana_regen", values.mana_regen)
            && fields.field("health_regen", values.health_regen)
            && fields.field("move_regen", values.move_regen)
            && fields.field("ob", values.offense)
            && fields.field("damage", values.damage)
            && fields.field("energy_regen", values.energy_regen)
            && fields.field("parry", values.parry)
            && fields.field("dodge", values.dodge)
            && fields.field("encumbrance", values.encumbrance)
            && fields.field("willpower", values.willpower)
            && fields.field("spell_pen", values.spell_pen)
            && fields.field("spell_power", values.spell_power)

            && short_range(values.offense)
            && short_range(values.damage)
            && short_range(values.energy_regen)
            && short_range(values.parry)
            && short_range(values.dodge)
            && short_range(values.encumbrance)
            && short_range(values.willpower)
            && short_range(values.spell_pen)
            && short_range(values.spell_power);
    }

    bool professions(Fields group, CharacterRecord& record)
    {
        constexpr const char* keys[] = { "mage", "mystic", "ranger", "warrior" };
        // The server reserves the retired key even if mystic is also present.
        if (group.node.fields.count("cleric") || record.professions.size() != std::size(keys)) {
            return false;
        }
        for (std::size_t index = 0; index < record.professions.size(); ++index) {
            auto& profession = record.professions[index];
            if (!group.member(keys[index], [&](Fields fields) {
                    return fields.field("level", profession.level, true)
                        && fields.field("points", profession.points, true)
                        && fields.field("coeff", profession.coeff, true)
                        && fields.field("experience", profession.experience, true)
                        && (!profession.points || !profession.coeff || profession.points == profession.coeff);
                })) {
                return false;
            }
        }
        return group.shape('{');
    }

    template <std::size_t Count>
    bool flags(Fields fields, const char* key, std::vector<std::string>& values, const Flag (&table)[Count])
    {
        if (!fields.sequence(key, values)) {
            return false;
        }
        for (const auto& name : values) {
            if (std::none_of(std::begin(table), std::end(table), [&](const Flag& entry) {
                    return entry.name == name;
                })) {
                return false;
            }
        }
        return true;
    }

    bool affect(Fields fields, CharacterRecord::Affect& entry)
    {
        return fields.field("type", entry.type)
            && fields.field("duration", entry.duration)
            && fields.field("time_phase", entry.time_phase)
            && fields.field("modifier", entry.modifier)
            && fields.field("location", entry.location)
            && fields.field("counter", entry.counter)
            && fields.field("effect_modifier", entry.effect_modifier, true)
            && flags(fields, "flags", entry.flags, AFFECTED_FLAGS) && byte_range(entry.time_phase)
            && entry.type >= 0 && entry.type < 256 && short_range(entry.modifier) && short_range(entry.location) && short_range(entry.counter);
    }

    // Skill slots are file identities. The second legacy "trash" cannot be addressed unambiguously.
    constexpr const char* SKILLS[] = {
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
    bool named_values(Fields fields, std::vector<std::int32_t>& values, bool languages)
    {
        if (!fields.shape('{') || values.size() != (languages ? 3u : 256u)) {
            return false;
        }
        std::size_t recognized = 0;
        for (std::size_t index = 0; index < values.size(); ++index) {
            if (index == 126) {
                if (values[index]) {
                    return false;
                }
                continue;
            }
            if (fields.writing && !values[index]) {
                continue;
            }
            const auto slot = languages ? index + 121 : index;
            const std::string name = slot < std::size(SKILLS) ? SKILLS[slot] : "skill_" + std::to_string(slot);
            if (!fields.writing && !fields.node.fields.count(name)) {
                continue;
            }
            if (!fields.field(name, values[index]) || !byte_range(values[index])) {
                return false;
            }
            ++recognized;
        }
        return recognized == fields.node.fields.size();
    }

    bool ranges(const CharacterRecord& record)
    {
        std::set<std::string> combined;
        for (const auto& effect : record.affects) {
            combined.insert(effect.flags.begin(), effect.flags.end());
        }
        return combined == std::set<std::string>(record.affected_flags.begin(), record.affected_flags.end())
            && valid_character_name(record.name) && record.name.size() <= 12 && record.title.size() < 80 && record.description.size() < 512

            && byte_range(record.race)
            && byte_range(record.sex)
            && byte_range(record.bodytype)
            && byte_range(record.language)
            && byte_range(record.level)
            && byte_range(record.rerolls)
            && byte_range(record.freeze_level)
            && short_range(record.hometown) && record.affects.size() <= 32 && record.tactics >= 1 && record.tactics <= 5
            && record.shooting >= 1 && record.shooting <= 3 && record.casting >= 1 && record.casting <= 3
            && record.specialization >= 0 && record.specialization < 20;
    }
} // namespace

bool schema(Fields fields, CharacterRecord& record)
{
    return fields.field("schema_version", record.schema_version) && record.schema_version == 1
        && fields.field("character_name", record.name)
        && fields.field("title", record.title)
        && fields.field("description", record.description)
        && fields.member("identity", [&](Fields group) {
               return group.field("idnum", record.persistent_id)
                   && group.field("race", record.race)
                   && group.field("sex", record.sex)
                   && group.field("bodytype", record.bodytype)
                   && group.field("language", record.language)
                   && group.field("hometown", record.hometown)
                   && group.field("weight", record.weight)
                   && group.field("height", record.height);
           })
        && fields.member("progression", [&](Fields group) {
               return group.field("level", record.level)
                   && group.field("alignment", record.alignment)
                   && group.field("mini_level", record.mini_level)
                   && group.field("max_mini_level", record.max_mini_level)
                   && group.field("spells_to_learn", record.spells_to_learn)
                   && group.field("rerolls", record.rerolls);
           })
        && fields.member("conditions", [&](Fields group) {
               return group.field("drunk", record.drunk)
                   && group.field("full", record.full)
                   && group.field("thirst", record.thirst);
           })
        && fields.member("timers", [&](Fields group) {
               return group.field("birth", record.birth)
                   && group.field("last_logon", record.last_logon)
                   && group.field("played_seconds", record.played_seconds)
                   && group.field("retired_on", record.retired_on);
           })
        && fields.member("perception", [&](Fields group) {
               return group.field("raw", record.raw_perception)
                   && group.field("current", record.perception);
           })
        && fields.member("state", [&](Fields group) {
               return group.field("load_room", record.load_room)
                   && group.field("wimp_level", record.wimp_level)
                   && group.field("freeze_level", record.freeze_level)
                   && group.field("morale", record.morale)
                   && group.field("owner", record.owner)
                   && group.field("leg_encumbrance", record.leg_encumbrance)
                   && group.field("rp_flag", record.rp_flag)
                   && group.field("will_teach", record.will_teach)
                   && group.field("tactics", record.tactics, true)
                   && group.field("shooting", record.shooting, true)
                   && group.field("casting", record.casting, true)
                   && group.field("two_handed", record.two_handed, true)
                   && group.field("specialization", record.specialization, true);
           })
        && fields.member("abilities", [&](Fields group) {
               return group.member("temporary", [&](Fields values) {
                   return abilities(values, record.temporary_abilities);
               }) && group.member("rolled", [&](Fields values) {
                   return abilities(values, record.rolled_abilities);
               });
           })

        && fields.member("points", [&](Fields group) {
               return points(group, record.points);
           })
        && fields.member("professions", [&](Fields group) {
               return professions(group, record);
           })
        && fields.member("flags", [&](Fields group) {
               return flags(group, "player", record.player_flags, PLAYER_FLAGS) && flags(group, "preferences", record.preference_flags, PREFERENCE_FLAGS)
                   && flags(group, "affected", record.affected_flags, AFFECTED_FLAGS) && flags(group, "hide", record.hide_flags, HIDE_FLAGS);
           })

        && fields.field("color_mask", record.color_mask, true) && colors(fields, record.colors) && fields.member("talks", [&](Fields group) {
               return named_values(group, record.talks, true);
           })
        && fields.member("skills", [&](Fields group) {
               return named_values(group, record.skills, false);
           })
        && fields.array("affects", record.affects, affect) && ranges(record);
}
} // namespace rots::persistence_codec::detail
