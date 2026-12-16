#ifndef ROTS_CHARACTER_CREATION_CHARACTER_INITIALIZER_H
#define ROTS_CHARACTER_CREATION_CHARACTER_INITIALIZER_H

#include "rots/character_creation/initial_character_bundle.h"
#include "rots/class_catalog/profession_points.h"
#include "rots/dice/random_source.h"
#include "rots/domain_ids/domain_ids.h"
#include "rots/outcome/outcome.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace rots::character_creation {

// Length limits of a character's name, in letters.
inline constexpr std::size_t MIN_CHARACTER_NAME_LENGTH = 3;
inline constexpr std::size_t MAX_CHARACTER_NAME_LENGTH = 12;

// Why a draft cannot become a character.
enum class CreationError {
    INVALID_NAME, // The name is too short, too long or not all ASCII letters.
    RACE_NOT_PLAYABLE, // Players cannot create this race.
    INVALID_SEX // The sex is neither male nor female.
};

// What a player chooses when creating a character.
struct CharacterCreationDraft {
    std::string name; // The name as typed.
    int sex; // A SEX_ number from race_traits.h.
    int race; // A RACE_ number from race_traits.h.
    class_catalog::ProfessionPoints points; // The points per profession.
};

// Turns a draft into the level 1 character the player starts with.
//
// The caller decides whether the name is reserved or taken, and applies the account's colours and
// display preferences. Nothing here makes the first player an implementor: only the host knows
// whether any other player exists.
class CharacterInitializer {
public:
    // Draws from random, which must outlive this object.
    explicit CharacterInitializer(dice::RandomSource& random);

    // Returns the records of a new character with persistent_id, created at now (Unix seconds) and
    // entering the game in start_room. The name starts with a capital. birth_time_text is now as
    // the exploit list shows it. A refused draft draws nothing.
    [[nodiscard]] outcome::Outcome<InitialCharacterBundle, CreationError> materialize(
        const CharacterCreationDraft& draft, domain_ids::PersistentId persistent_id,
        domain_ids::RoomVnum start_room, std::int64_t now, std::string_view birth_time_text);

private:
    dice::RandomSource& random_source; // Supplies every draw; owned by the caller.
};

} // namespace rots::character_creation

#endif
