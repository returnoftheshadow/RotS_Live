#include "rots/character_creation/practice_sessions.h"

namespace rots::character_creation {

namespace {

    constexpr int FREE_SESSIONS = 10;
    constexpr int SESSIONS_PER_LEVEL = 3;
    constexpr int LEARNING_PER_SESSION = 5; // Learning worth one more session per level.

} // namespace

int earned_practice_sessions(int level, int learning)
{
    return FREE_SESSIONS + level * SESSIONS_PER_LEVEL + level * learning / LEARNING_PER_SESSION;
}

} // namespace rots::character_creation
