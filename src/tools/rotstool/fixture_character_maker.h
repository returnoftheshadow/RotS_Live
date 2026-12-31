#ifndef FIXTURE_CHARACTER_MAKER_H
#define FIXTURE_CHARACTER_MAKER_H

#include "fixture_failure.h"
#include "fixture_spec.h"
#include "rots/dice/random_source.h"
#include "rots/domain_ids/domain_ids.h"
#include "rots/outcome/outcome.h"
#include "rots/persistence_dto/character_record.h"

#include <cstdint>
#include <string_view>
#include <vector>

// Owns the projected save and its verbose results until publication.
struct FixtureCharacter {
    rots::persistence_dto::CharacterRecord record; // Final values for the compatible writer.
    std::vector<int> knowledge; // One percentage per requested practice in spec order.
};

using FixtureResult = rots::outcome::Outcome<FixtureCharacter, FixtureFailure>;

// Builds one validated fixture without touching the filesystem or any legacy global state.
// Capitalises the stored name's first letter, levels to spec.level, applies skill practices,
// recomputes knowledge, applies spec.stored overrides, recomputes derived maximums, and checks
// requested current hit, mana, and move values against those maximums.
[[nodiscard]] FixtureResult make_fixture_character(const FixtureSpec::Character &spec,
                                                   rots::domain_ids::PersistentId assigned_id,
                                                   std::int64_t now, std::string_view birth_text,
                                                   rots::dice::RandomSource &random);

#endif /* FIXTURE_CHARACTER_MAKER_H */
