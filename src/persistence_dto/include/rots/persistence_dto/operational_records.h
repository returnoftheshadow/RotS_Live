#pragma once

#include "rots/domain_ids/domain_ids.h"
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace rots::persistence_dto {

// A saved bulletin without runtime links or editor state.
struct BoardPost {
    std::int32_t message_number = 0; // Stable post number across deletions.
    std::int64_t posted_at = 0; // Unix seconds when authored.
    std::string heading; // Displayed subject line.
    std::string body; // Authored message.
    std::int32_t level = 0; // Author level when posted.
};

// The allocation counter survives even when the most recent post is removed.
struct BoardRecord {
    std::uint32_t schema_version = 1; // Portable board revision.
    std::int32_t last_message = 0; // Last allocated message number.
    std::vector<BoardPost> entries; // Posts in display order.
};

// One delivered letter. Names survive character deletion or renaming.
struct MailMessage {
    std::optional<domain_ids::PersistentId> sender; // Absent for unresolved historical senders.
    std::optional<domain_ids::PersistentId> recipient; // Absent until legacy delivery names are resolved.
    std::string sender_name; // Original sender as displayed.
    std::string recipient_name; // Stored delivery name.
    std::int64_t sent_at = 0; // Unix seconds.
    std::string body; // Complete letter across legacy blocks.
};

// One player kill in chronological history.
struct PkillRecord {
    domain_ids::PersistentId killer { 0u }; // Credited character.
    domain_ids::PersistentId victim { 0u }; // Defeated character.
    std::int64_t occurred_at = 0; // Unix seconds.
};

// Stored crime participants are durable identities, independent of login order.
struct CrimeRecord {
    domain_ids::PersistentId offender { 0u }; // Accused character.
    std::optional<domain_ids::PersistentId> victim; // Absent for unresolved references.
    std::optional<domain_ids::PersistentId> witness; // Recorded witness when known.
    std::int32_t witness_type = 0; // Witness classification.
    std::int32_t crime = 0; // Offence code.
    std::int64_t occurred_at = 0; // Unix seconds.
};

// A single site restriction.
struct BanRecord {
    std::string site; // Host pattern.
    std::string actor; // Staff member who recorded it.
    std::int32_t level = 0; // Enforcement code.
    std::int64_t created_at = 0; // Unix seconds.
};

// Version belongs to the saved collection even when it contains no entries.
template <class Entry>
struct OperationalRecords {
    std::uint32_t schema_version = 1; // Portable collection revision.
    std::vector<Entry> entries; // In source order.
};

} // namespace rots::persistence_dto
