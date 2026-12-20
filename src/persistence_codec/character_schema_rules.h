#ifndef ROTS_PERSISTENCE_CODEC_CHARACTER_SCHEMA_RULES_H
#define ROTS_PERSISTENCE_CODEC_CHARACTER_SCHEMA_RULES_H

// Limits and the validator for the saved character record. schema() and the direct character
// codec run validate_character() after mapping a record and before writing one.

#include "rots/persistence_dto/character_record.h"
#include <cstddef>
#include <cstdint>

namespace rots::persistence_codec::detail {

// The only character revision.
inline constexpr std::uint32_t CHARACTER_SCHEMA_VERSION = 1;

// Exact number of bodypart hit entries stored in CharacterRecord::Points::bodypart_hit.
inline constexpr std::size_t BODYPART_HIT_COUNT = 11;

// Record limits. MAX_* and MIN_* values are inclusive bounds; *_LIMIT values are exclusive.
inline constexpr std::size_t MAX_CHARACTER_AFFECTS = 32;
inline constexpr std::size_t MAX_CHARACTER_NAME_LENGTH = 12;
inline constexpr std::size_t TITLE_LIMIT = 80;
inline constexpr std::size_t DESCRIPTION_LIMIT = 512;
inline constexpr std::int32_t MIN_TACTICS = 1;
inline constexpr std::int32_t MAX_TACTICS = 5;
inline constexpr std::int32_t MIN_SHOOTING = 1;
inline constexpr std::int32_t MAX_SHOOTING = 3;
inline constexpr std::int32_t MIN_CASTING = 1;
inline constexpr std::int32_t MAX_CASTING = 3;
inline constexpr std::int32_t SPECIALIZATION_LIMIT = 20;
inline constexpr std::int32_t MAX_ANSI16_COLOR_VALUE = 14;

// True when record satisfies every value invariant representable in the saved character format.
[[nodiscard]] bool validate_character(const persistence_dto::CharacterRecord& record);

} // namespace rots::persistence_codec::detail

#endif
