#ifndef ROTS_VALIDATED_IMPORT_H
#define ROTS_VALIDATED_IMPORT_H

#include "rots/persistence_codec/ban_codec.h"
#include "rots/persistence_codec/board_codec.h"
#include "rots/persistence_codec/kill_codec.h"
#include "rots/persistence_codec/mail_codec.h"

namespace rotstool::operational {

// Directory limit applies to the source and to fresh readback.
inline constexpr std::size_t MAX_CHILDREN = 4096;
// Aggregate staged byte ceiling, including both board projections.
inline constexpr std::size_t MAX_OUTPUT = 48 * 1024 * 1024;
// Records retained across the entire import, including all mailboxes.
inline constexpr std::size_t MAX_ROWS = 65'536;

// Fully checked values retained until verification finishes. Stage in field order.
struct ValidatedImport {
    std::vector<std::pair<std::int32_t, rots::persistence_codec::BoardRecord>> boards; // Catalog order.
    rots::persistence_codec::LegacyMail mail; // Folded key order.
    rots::persistence_codec::KillRecords kills; // Complete kill history.
    rots::persistence_codec::BanRecords bans; // Complete restrictions.
    std::vector<std::vector<rots::persistence_codec::SourcePosition>> origins; // One row map per target, empty for projections.
};

} // namespace rotstool::operational
#endif
