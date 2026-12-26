#ifndef ROTS_STORAGE_FS_PLAYER_ID_TEXT_H
#define ROTS_STORAGE_FS_PLAYER_ID_TEXT_H

#include "rots/domain_ids/domain_ids.h"
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace rots::storage_fs::detail {

// Lowest player ID that can be recorded, so the first one given out is 2. The server counts from 1
// too, and reads a record of 0 as damaged. A staff command gives ID 1 a special right.
inline constexpr std::uint64_t LOWEST_RECORDED_ID = 1;

// Returns the bytes of the file at PlayerIdCounter::RECORD_PATH when it holds player_id, which must
// be from LOWEST_RECORDED_ID to HIGHEST_PLAYER_ID.
[[nodiscard]] std::string player_id_to_text(domain_ids::PersistentId player_id);

// Returns the ID those bytes hold, or std::nullopt unless they are one decimal number from
// LOWEST_RECORDED_ID to HIGHEST_PLAYER_ID. ASCII whitespace around it is allowed.
[[nodiscard]] std::optional<domain_ids::PersistentId> player_id_from_text(std::string_view text);

} // namespace rots::storage_fs::detail

#endif
