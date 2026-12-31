#include "fixture_character_maker.h"

#include "rots/character_creation/character_initializer.h"
#include "rots/character_creation/character_progression.h"
#include "rots/class_catalog/skill_catalog.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>

namespace {

FixtureFailure describe_creation_error(rots::character_creation::CreationError error) {
    using rots::character_creation::CreationError;
    switch (error) {
    case CreationError::INVALID_NAME:
        return {"draft", "name", "Invalid character name.", {}};
    case CreationError::RACE_NOT_PLAYABLE:
        return {"draft", "race", "Race is not playable.", {}};
    case CreationError::INVALID_SEX:
        return {"draft", "sex", "Sex must be male or female.", {}};
    }
    return {"draft", "character", "Character draft was rejected.", {}};
}

std::string set_value_refusal(const std::string &character_name, const char *field_name,
                              int requested, int maximum) {
    if (requested < 0) {
        return character_name + "'s " + field_name + " " + std::to_string(requested) +
               " is below zero.";
    }
    return character_name + "'s " + field_name + " " + std::to_string(requested) +
           " is above its maximum of " + std::to_string(maximum) + ".";
}

std::optional<FixtureFailure> apply_current_value(const std::string &character_name,
                                                  const char *field_name,
                                                  const std::optional<int> &requested, int maximum,
                                                  std::int32_t &out_current) {
    if (!requested.has_value()) {
        return std::nullopt;
    }
    if (*requested < 0 || *requested > maximum) {
        return FixtureFailure{
            "validate",
            field_name,
            set_value_refusal(character_name, field_name, *requested, maximum),
            {},
        };
    }
    out_current = static_cast<std::int32_t>(*requested);
    return std::nullopt;
}

void apply_stored_value(const std::optional<int> &requested, std::int32_t &out_field) {
    if (requested.has_value()) {
        out_field = static_cast<std::int32_t>(*requested);
    }
}

void apply_stored_values(const FixtureSpec::StoredValues &stored,
                         rots::persistence_dto::CharacterRecord &record) {
    apply_stored_value(stored.gold, record.points.gold);
    apply_stored_value(stored.spirit, record.points.spirit);
    apply_stored_value(stored.alignment, record.alignment);
    apply_stored_value(stored.specialization, record.specialization);
    apply_stored_value(stored.drunk, record.drunk);
    apply_stored_value(stored.hunger, record.full);
    apply_stored_value(stored.thirst, record.thirst);

    apply_stored_value(stored.strength, record.rolled_abilities.strength);
    apply_stored_value(stored.intelligence, record.rolled_abilities.intelligence);
    apply_stored_value(stored.will, record.rolled_abilities.will);
    apply_stored_value(stored.dexterity, record.rolled_abilities.dexterity);
    apply_stored_value(stored.constitution, record.rolled_abilities.constitution);
    apply_stored_value(stored.learning, record.rolled_abilities.learning);
    apply_stored_value(stored.max_stamina, record.rolled_abilities.mana);

    apply_stored_value(stored.strength, record.temporary_abilities.strength);
    apply_stored_value(stored.intelligence, record.temporary_abilities.intelligence);
    apply_stored_value(stored.will, record.temporary_abilities.will);
    apply_stored_value(stored.dexterity, record.temporary_abilities.dexterity);
    apply_stored_value(stored.constitution, record.temporary_abilities.constitution);
    apply_stored_value(stored.learning, record.temporary_abilities.learning);
}

FixtureResult progress_fixture(rots::persistence_dto::CharacterRecord character,
                               const FixtureSpec::Character &spec,
                               rots::dice::RandomSource &random) {
    if (spec.level < 1 || spec.level > rots::class_catalog::LEVEL_IMPL) {
        return FixtureResult::failure({
            "progress",
            "level",
            spec.name + "'s level " + std::to_string(spec.level) + " is outside 1 to " +
                std::to_string(rots::class_catalog::LEVEL_IMPL) + ".",
            {},
        });
    }
    rots::character_creation::advance_to_level(character, spec.level, random);
    if (character.level != spec.level) {
        return FixtureResult::failure({
            "progress",
            "level",
            spec.name + " reached level " + std::to_string(character.level) + ", not " +
                std::to_string(spec.level) + ".",
            {},
        });
    }

    for (const auto &[skill_index, practices] : spec.skill_practices) {
        if (skill_index < 0 || static_cast<std::size_t>(skill_index) >= character.skills.size()) {
            return FixtureResult::failure({
                "validate",
                "skills",
                "Skill index " + std::to_string(skill_index) + " is out of range.",
                {},
            });
        }
        character.skills[static_cast<std::size_t>(skill_index)] = practices;
    }

    const rots::character_creation::SkillKnowledge all_knowledge =
        rots::character_creation::recalculate_skills(character);
    std::vector<int> requested_knowledge;
    requested_knowledge.reserve(spec.skill_practices.size());
    for (const auto &[skill_index, practices] : spec.skill_practices) {
        (void)practices;
        requested_knowledge.push_back(all_knowledge[static_cast<std::size_t>(skill_index)]);
    }

    apply_stored_values(spec.stored, character);
    const rots::character_creation::DerivedMaximums maximums =
        rots::character_creation::apply_derived_maximums(character, all_knowledge);

    if (const std::optional<FixtureFailure> refusal = apply_current_value(character.name, "hit", spec.hit, maximums.max_hit,
                                                 character.temporary_abilities.hit)) {
        return FixtureResult::failure(*refusal);
    }
    if (const std::optional<FixtureFailure> refusal =
            apply_current_value(character.name, "mana", spec.mana, maximums.max_mana,
                                character.temporary_abilities.mana)) {
        return FixtureResult::failure(*refusal);
    }
    if (const std::optional<FixtureFailure> refusal =
            apply_current_value(character.name, "move", spec.move, maximums.max_move,
                                character.temporary_abilities.move)) {
        return FixtureResult::failure(*refusal);
    }

    character.load_room = spec.load_room;
    return FixtureResult::success({std::move(character), std::move(requested_knowledge)});
}

} // namespace

FixtureResult make_fixture_character(const FixtureSpec::Character &spec,
                                     rots::domain_ids::PersistentId assigned_id, std::int64_t now,
                                     std::string_view birth_text,
                                     rots::dice::RandomSource &random) {
    if (!spec.profession_points) {
        return FixtureResult::failure(
            {"draft", "profession", "The character has no profession points.", {}});
    }

    const rots::character_creation::CharacterCreationDraft draft{spec.name, spec.sex, spec.race,
                                                                 *spec.profession_points};
    rots::character_creation::CharacterInitializer initializer(random);
    const rots::outcome::Outcome<rots::persistence_dto::InitialCharacterBundle, rots::character_creation::CreationError> initial =
        initializer.materialize(draft, assigned_id, spec.load_room, now, birth_text);
    if (!initial) {
        return FixtureResult::failure(describe_creation_error(*initial.error()));
    }
    return progress_fixture(initial.value()->character, spec, random);
}
