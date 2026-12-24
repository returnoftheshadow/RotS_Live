#ifndef ROTS_PERSISTENCE_DTO_MAIL_MESSAGE_H
#define ROTS_PERSISTENCE_DTO_MAIL_MESSAGE_H

#include "rots/domain_ids/domain_ids.h"
#include <cstdint>
#include <optional>
#include <string>

namespace rots::persistence_dto {

// One delivered letter. Names survive character deletion or renaming.
struct MailMessage {
    std::optional<domain_ids::PersistentId> sender; // Absent for unresolved historical senders.
    std::optional<domain_ids::PersistentId> recipient; // Absent until the name is resolved.
    std::string sender_name; // Original sender as displayed.
    std::string recipient_name; // Stored delivery name.
    std::int64_t sent_at = 0; // Unix seconds.
    std::string body; // Complete letter across legacy blocks.
};

} // namespace rots::persistence_dto

#endif
