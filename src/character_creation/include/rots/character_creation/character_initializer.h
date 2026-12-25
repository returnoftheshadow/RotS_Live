#ifndef ROTS_CHARACTER_CREATION_CHARACTER_INITIALIZER_H
#define ROTS_CHARACTER_CREATION_CHARACTER_INITIALIZER_H

#include "rots/class_catalog/profession_points.h"
#include "rots/dice/random_source.h"
#include "rots/domain_ids/domain_ids.h"
#include "rots/outcome/outcome.h"
#include "rots/persistence_dto/initial_character_bundle.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace rots::character_creation {

// Length limits of a new character's name, in letters.
inline constexpr std::size_t MIN_CHARACTER_NAME_LENGTH = 3;
inline constexpr std::size_t MAX_CHARACTER_NAME_LENGTH = 12;

// Codes saved with a newly initialized character.
inline constexpr int CRASH_RENT_CODE = 1; // Rent code marking an unrented initial save.
inline constexpr int BIRTH_EXPLOIT = 4; // Exploit entry type recording character birth.

// Why a draft cannot become a character.
enum class CreationError {
    INVALID_NAME, // The name is too short, too long or not all ASCII letters.
    RACE_NOT_PLAYABLE, // Players cannot create this race.
    INVALID_SEX // The sex is neither male nor female.
};

// Player selections supplied to create a new character.
struct CharacterCreationDraft {
    std::string name; // Unnormalized character name as typed by the player.
    int sex; // SEX_* identifier from race_traits.h.
    int race; // RACE_* identifier from race_traits.h.
    class_catalog::ProfessionPoints points; // Validated allocation of creation points across professions.
};

// Materializes a character creation draft into an initial level-1 character bundle with default
// colors and preferences. Precondition: the draft's name is neither reserved nor already taken.
class CharacterInitializer {
public:
    // Draws from random, which must outlive this object.
    explicit CharacterInitializer(dice::RandomSource& random);

    // Returns the records of a new character with persistent_id, created at now (Unix seconds) and
    // entering the game in start_room. The name's first letter is capitalized; birth_time_text is
    // now formatted for the exploit log. A refused draft draws nothing.
    [[nodiscard]] outcome::Outcome<persistence_dto::InitialCharacterBundle, CreationError>
    materialize(const CharacterCreationDraft& draft, domain_ids::PersistentId persistent_id,
        domain_ids::RoomVnum start_room, std::int64_t now, std::string_view birth_time_text);

private:
    dice::RandomSource& random_source; // Caller-owned random stream supplying every creation draw.
};

} // namespace rots::character_creation

#endif
