#ifndef ROTS_CHARACTER_CREATION_EXPERIENCE_H
#define ROTS_CHARACTER_CREATION_EXPERIENCE_H

namespace rots::character_creation {

// Returns the experience that reaches level: 1500 times its square, so a negative level needs as
// much as the positive one. Past 1196, which no longer fits, the answer is the largest int.
[[nodiscard]] int xp_to_level(int level);

} // namespace rots::character_creation

#endif
