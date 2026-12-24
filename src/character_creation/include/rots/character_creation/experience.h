#ifndef ROTS_CHARACTER_CREATION_EXPERIENCE_H
#define ROTS_CHARACTER_CREATION_EXPERIENCE_H

namespace rots::character_creation {

// Returns the total experience required to reach level (symmetric for negative levels), clamping
// to the largest int when the value would overflow.
[[nodiscard]] int xp_to_level(int level);

} // namespace rots::character_creation

#endif
