#ifndef ROTS_CHARACTER_CREATION_PRACTICE_SESSIONS_H
#define ROTS_CHARACTER_CREATION_PRACTICE_SESSIONS_H

namespace rots::character_creation {

// Returns how many practice sessions a character has earned in all, spent ones included, at level
// with this permanent learning ability.
[[nodiscard]] int earned_practice_sessions(int level, int learning);

} // namespace rots::character_creation

#endif
