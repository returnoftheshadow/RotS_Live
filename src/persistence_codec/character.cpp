#include "character_names.h"
#include "character_schema_rules.h"
#include "schema.h"
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace rots::persistence_codec::detail {
using namespace persistence_dto;
namespace {
    // Maps one character abilities block (base stats and hit/mana/move pools).
    [[nodiscard]] bool abilities(Fields fields, CharacterRecord::Abilities& in_out_ability)
    {
        if (!fields.field("str", in_out_ability.strength)) {
            return false;
        }

        if (!fields.field("lea", in_out_ability.learning)) {
            return false;
        }

        if (!fields.field("intel", in_out_ability.intelligence)) {
            return false;
        }

        if (!fields.field("wil", in_out_ability.will)) {
            return false;
        }

        if (!fields.field("dex", in_out_ability.dexterity)) {
            return false;
        }

        if (!fields.field("con", in_out_ability.constitution)) {
            return false;
        }

        if (!fields.field("hit", in_out_ability.hit)) {
            return false;
        }

        if (!fields.field("mana", in_out_ability.mana)) {
            return false;
        }

        return fields.field("move", in_out_ability.move);
    }

    // Maps the character points block (bodypart hits, currency, experience, and combat stats).
    [[nodiscard]] bool points(Fields fields, CharacterRecord::Points& in_out_values)
    {
        if (!fields.sequence("bodypart_hit", in_out_values.bodypart_hit)) {
            return false;
        }

        if (!fields.field("gold", in_out_values.gold)) {
            return false;
        }

        if (!fields.field("experience", in_out_values.experience)) {
            return false;
        }

        if (!fields.field("spirit", in_out_values.spirit)) {
            return false;
        }

        if (!fields.field("mana_regen", in_out_values.mana_regen)) {
            return false;
        }

        if (!fields.field("health_regen", in_out_values.health_regen)) {
            return false;
        }

        if (!fields.field("move_regen", in_out_values.move_regen)) {
            return false;
        }

        if (!fields.field("ob", in_out_values.offense)) {
            return false;
        }

        if (!fields.field("damage", in_out_values.damage)) {
            return false;
        }

        if (!fields.field("energy_regen", in_out_values.energy_regen)) {
            return false;
        }

        if (!fields.field("parry", in_out_values.parry)) {
            return false;
        }

        if (!fields.field("dodge", in_out_values.dodge)) {
            return false;
        }

        if (!fields.field("encumbrance", in_out_values.encumbrance)) {
            return false;
        }

        if (!fields.field("willpower", in_out_values.willpower)) {
            return false;
        }

        if (!fields.field("spell_pen", in_out_values.spell_pen)) {
            return false;
        }

        return fields.field("spell_power", in_out_values.spell_power);
    }

    // Maps the four professions.
    [[nodiscard]] bool professions(Fields group, CharacterRecord& in_out_record)
    {
        // The server reserves the retired key even if mystic is also present.
        if (group.node.fields.count("cleric") != 0) {
            return false;
        }

        if (in_out_record.professions.size() != PROFESSION_COUNT) {
            return false;
        }

        for (std::size_t index = 0; index < in_out_record.professions.size(); ++index) {
            CharacterRecord::Profession& profession = in_out_record.professions[index];
            const auto map_profession = [&](Fields fields) -> bool {
                if (!fields.field("level", profession.level, Presence::OPTIONAL)) {
                    return false;
                }

                if (!fields.field("points", profession.points, Presence::OPTIONAL)) {
                    return false;
                }

                if (!fields.field("coeff", profession.coeff, Presence::OPTIONAL)) {
                    return false;
                }

                return fields.field("experience", profession.experience, Presence::OPTIONAL);
            };
            if (!group.member(PROFESSION_KEYS[index], map_profession)) {
                return false;
            }
        }

        return group.shape('{');
    }

    // Maps one character affect entry.
    [[nodiscard]] bool affect(Fields fields, CharacterRecord::Affect& in_out_entry)
    {
        if (!fields.field("type", in_out_entry.type)) {
            return false;
        }

        if (!fields.field("duration", in_out_entry.duration)) {
            return false;
        }

        if (!fields.field("time_phase", in_out_entry.time_phase)) {
            return false;
        }

        if (!fields.field("modifier", in_out_entry.modifier)) {
            return false;
        }

        if (!fields.field("location", in_out_entry.location)) {
            return false;
        }

        if (!fields.field("counter", in_out_entry.counter)) {
            return false;
        }

        if (!fields.field("effect_modifier", in_out_entry.effect_modifier, Presence::OPTIONAL)) {
            return false;
        }

        return fields.sequence("flags", in_out_entry.flags);
    }

    // The proficiency list that named_values maps.
    enum class NamedTable {
        SKILLS, // All 256 skill slots.
        LANGUAGES // The three languages, starting at FIRST_LANGUAGE_SLOT.
    };

    // Maps nonzero skill or language values by name. Returns false on an unknown, duplicate or
    // out-of-table name.
    [[nodiscard]] bool named_values(
        Fields fields, std::vector<std::int32_t>& in_out_values, NamedTable table)
    {
        std::size_t expected_size = SKILL_SLOT_COUNT;
        if (table == NamedTable::LANGUAGES) {
            expected_size = LANGUAGE_SLOT_COUNT;
        }

        if (!fields.shape('{') || in_out_values.size() != expected_size) {
            return false;
        }

        if (!fields.writing) {
            std::vector<bool> seen(in_out_values.size(), false);
            for (FieldEntry& member : fields.node.fields) {
                const std::string& name = member.key();
                std::size_t slot = 0;
                if (!lookup_skill_slot(name, slot)) {
                    return false;
                }

                std::size_t index = slot;
                if (table == NamedTable::LANGUAGES) {
                    if (slot < FIRST_LANGUAGE_SLOT || slot >= FIRST_LANGUAGE_SLOT + expected_size) {
                        return false;
                    }

                    index = slot - FIRST_LANGUAGE_SLOT;
                } else if (slot >= expected_size || slot == UNNAMED_SKILL_SLOT) {
                    return false;
                }

                if (seen[index]) {
                    return false;
                }

                Fields member_fields { member.value(), false };
                if (!member_fields.scalar(in_out_values[index])) {
                    return false;
                }

                seen[index] = true;
            }
            return true;
        }

        for (std::size_t index = 0; index < in_out_values.size(); ++index) {
            // The unnamed slot has no key of its own; validate_character() rejects a nonzero one.
            if (!in_out_values[index]
                || (table == NamedTable::SKILLS && index == UNNAMED_SKILL_SLOT)) {
                continue;
            }

            std::size_t slot = index;
            if (table == NamedTable::LANGUAGES) {
                slot += FIRST_LANGUAGE_SLOT;
            }

            char name_buffer[24];
            const std::string_view name = format_skill_name(slot, name_buffer);
            if (!fields.field(name, in_out_values[index])) {
                return false;
            }
        }

        return true;
    }
} // namespace

bool schema(Fields fields, CharacterRecord& in_out_record)
{
    const auto map_identity = [&](Fields group) -> bool {
        if (!group.field("idnum", in_out_record.persistent_id)) {
            return false;
        }

        if (!group.field("race", in_out_record.race)) {
            return false;
        }

        if (!group.field("sex", in_out_record.sex)) {
            return false;
        }

        if (!group.field("bodytype", in_out_record.bodytype)) {
            return false;
        }

        if (!group.field("language", in_out_record.language)) {
            return false;
        }

        if (!group.field("hometown", in_out_record.hometown)) {
            return false;
        }

        if (!group.field("weight", in_out_record.weight)) {
            return false;
        }

        return group.field("height", in_out_record.height);
    };
    const auto map_progression = [&](Fields group) -> bool {
        if (!group.field("level", in_out_record.level)) {
            return false;
        }

        if (!group.field("alignment", in_out_record.alignment)) {
            return false;
        }

        if (!group.field("mini_level", in_out_record.mini_level)) {
            return false;
        }

        if (!group.field("max_mini_level", in_out_record.max_mini_level)) {
            return false;
        }

        if (!group.field("spells_to_learn", in_out_record.spells_to_learn)) {
            return false;
        }

        return group.field("rerolls", in_out_record.rerolls);
    };
    const auto map_conditions = [&](Fields group) -> bool {
        if (!group.field("drunk", in_out_record.drunk)) {
            return false;
        }

        if (!group.field("full", in_out_record.full)) {
            return false;
        }

        return group.field("thirst", in_out_record.thirst);
    };
    const auto map_timers = [&](Fields group) -> bool {
        if (!group.field("birth", in_out_record.birth)) {
            return false;
        }

        if (!group.field("last_logon", in_out_record.last_logon)) {
            return false;
        }

        if (!group.field("played_seconds", in_out_record.played_seconds)) {
            return false;
        }

        return group.field("retired_on", in_out_record.retired_on);
    };
    const auto map_perception = [&](Fields group) -> bool {
        if (!group.field("raw", in_out_record.raw_perception)) {
            return false;
        }

        return group.field("current", in_out_record.perception);
    };
    const auto map_state = [&](Fields group) -> bool {
        if (!group.field("load_room", in_out_record.load_room)) {
            return false;
        }

        if (!group.field("wimp_level", in_out_record.wimp_level)) {
            return false;
        }

        if (!group.field("freeze_level", in_out_record.freeze_level)) {
            return false;
        }

        if (!group.field("morale", in_out_record.morale)) {
            return false;
        }

        if (!group.field("owner", in_out_record.owner)) {
            return false;
        }

        if (!group.field("leg_encumbrance", in_out_record.leg_encumbrance)) {
            return false;
        }

        if (!group.field("rp_flag", in_out_record.rp_flag)) {
            return false;
        }

        if (!group.field("will_teach", in_out_record.will_teach)) {
            return false;
        }

        if (!group.field("tactics", in_out_record.tactics, Presence::OPTIONAL)) {
            return false;
        }

        if (!group.field("shooting", in_out_record.shooting, Presence::OPTIONAL)) {
            return false;
        }

        if (!group.field("casting", in_out_record.casting, Presence::OPTIONAL)) {
            return false;
        }

        if (!group.field("two_handed", in_out_record.two_handed, Presence::OPTIONAL)) {
            return false;
        }

        return group.field("specialization", in_out_record.specialization, Presence::OPTIONAL);
    };
    const auto map_abilities = [&](Fields group) -> bool {
        const auto map_temporary = [&](Fields values) -> bool {
            return abilities(values, in_out_record.temporary_abilities);
        };
        const auto map_rolled = [&](Fields values) -> bool {
            return abilities(values, in_out_record.rolled_abilities);
        };
        if (!group.member("temporary", map_temporary)) {
            return false;
        }

        return group.member("rolled", map_rolled);
    };
    const auto map_points = [&](Fields group) -> bool {
        return points(group, in_out_record.points);
    };
    const auto map_professions = [&](Fields group) -> bool {
        return professions(group, in_out_record);
    };
    const auto map_flags = [&](Fields group) -> bool {
        if (!group.sequence("player", in_out_record.player_flags)) {
            return false;
        }

        if (!group.sequence("preferences", in_out_record.preference_flags)) {
            return false;
        }

        if (!group.sequence("affected", in_out_record.affected_flags)) {
            return false;
        }

        return group.sequence("hide", in_out_record.hide_flags);
    };
    const auto map_talks = [&](Fields group) -> bool {
        return named_values(group, in_out_record.talks, NamedTable::LANGUAGES);
    };
    const auto map_skills = [&](Fields group) -> bool {
        return named_values(group, in_out_record.skills, NamedTable::SKILLS);
    };
    if (!fields.field("schema_version", in_out_record.schema_version)) {
        return false;
    }

    if (!fields.field("character_name", in_out_record.name)) {
        return false;
    }

    if (!fields.field("title", in_out_record.title)) {
        return false;
    }

    if (!fields.field("description", in_out_record.description)) {
        return false;
    }

    if (!fields.member("identity", map_identity)) {
        return false;
    }

    if (!fields.member("progression", map_progression)) {
        return false;
    }

    if (!fields.member("conditions", map_conditions)) {
        return false;
    }

    if (!fields.member("timers", map_timers)) {
        return false;
    }

    if (!fields.member("perception", map_perception)) {
        return false;
    }

    if (!fields.member("state", map_state)) {
        return false;
    }

    if (!fields.member("abilities", map_abilities)) {
        return false;
    }

    if (!fields.member("points", map_points)) {
        return false;
    }

    if (!fields.member("professions", map_professions)) {
        return false;
    }

    if (!fields.member("flags", map_flags)) {
        return false;
    }

    if (!fields.field("color_mask", in_out_record.color_mask, Presence::OPTIONAL)) {
        return false;
    }

    if (!colors(fields, in_out_record.colors, ColorOwner::CHARACTER)) {
        return false;
    }

    if (!fields.member("talks", map_talks)) {
        return false;
    }

    if (!fields.member("skills", map_skills)) {
        return false;
    }

    if (!fields.array("affects", in_out_record.affects, affect)) {
        return false;
    }

    return validate_character(in_out_record);
}
} // namespace rots::persistence_codec::detail
