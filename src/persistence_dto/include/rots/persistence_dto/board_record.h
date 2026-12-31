#ifndef ROTS_PERSISTENCE_DTO_BOARD_RECORD_H
#define ROTS_PERSISTENCE_DTO_BOARD_RECORD_H

#include <cstdint>
#include <string>
#include <vector>

namespace rots::persistence_dto {

// One post saved on a bulletin board.
struct BoardPost {
    std::int32_t message_number = 0; // Stable post number across deletions.
    std::int64_t posted_at = 0; // Unix seconds when authored.
    std::string heading; // Displayed subject line.
    std::string body; // Authored message.
    std::int32_t level = 0; // Author level when posted.
};

// One bulletin board's posts and its post-number counter.
struct BoardRecord {
    std::uint32_t schema_version = 1; // Portable board revision.

    // Highest post number given out; kept when that post is removed.
    std::int32_t last_message = 0;

    std::vector<BoardPost> entries; // Posts in display order.
};

} // namespace rots::persistence_dto

#endif
