#ifndef PROFESSIONS_H
#define PROFESSIONS_H

// Profession indexes into prof_coof and prof_level; slot 0 is the general profession.
// PROF_MAGIC_USER and PROF_MAGE name the same profession, as do PROF_THIEF and PROF_RANGER.
// MAX_PROFS counts the four professions after the general slot.
inline constexpr int MAX_PROFS = 4;
inline constexpr int PROF_GENERAL = 0;
inline constexpr int PROF_MAGIC_USER = 1;
inline constexpr int PROF_MAGE = 1;
inline constexpr int PROF_CLERIC = 2;
inline constexpr int PROF_THIEF = 3;
inline constexpr int PROF_RANGER = 3;
inline constexpr int PROF_WARRIOR = 4;

#endif /* PROFESSIONS_H */
