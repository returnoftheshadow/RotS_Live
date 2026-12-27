#ifndef ROTS_STORAGE_FS_PLAYER_ID_COUNTER_H
#define ROTS_STORAGE_FS_PLAYER_ID_COUNTER_H

#include "rots/domain_ids/domain_ids.h"
#include "rots/storage_fs/atomic_file_store.h"
#include "rots/storage_ports/store_result.h"
#include <cstdint>
#include <limits>
#include <string_view>

namespace rots::storage_fs {

// Highest player ID that can be recorded. The game holds an ID in 32 bits, and one more must be
// able to follow.
inline constexpr std::uint64_t HIGHEST_PLAYER_ID = std::numeric_limits<std::int32_t>::max() - 1;

// Hands out player IDs, and remembers the highest one ever used in the file the game keeps for it.
// That file outlives the characters, so a deleted character's ID is never given to another. It can
// be missing, or behind the player files after a restore: at boot, call highest(), and then raise_to()
// with the highest ID that find_used_player_ids() finds. Create no characters if raise_to() fails, or
// while there is no good record and that search is incomplete. Never restore an older record, because
// the IDs of characters erased since then are known nowhere else.
// The host serializes calls, as for every user of the store. The game and this class must run as the
// same system user, because a new record is readable by its owner only.
class PlayerIdCounter {
public:
    // The record's place under the store's root. The game's own code reads and writes it too.
    static constexpr std::string_view RECORD_PATH = "misc/highest_player_id";

    // The borrowed store must outlive this counter.
    explicit PlayerIdCounter(AtomicFileStore& store)
        : files(store)
    {
    }

    // Returns the highest ID recorded, 1 or above. NOT_FOUND without a record, CORRUPT_DATA for a
    // damaged one, which includes 0.
    [[nodiscard]] storage_ports::StoreResult<domain_ids::PersistentId> highest() const;

    // Returns an ID never returned before, one above the highest, and records it first. Fails like
    // highest(), with CONFLICT when no ID is left, or with RECOVERY_REQUIRED while an unfinished
    // write lies beside the record. A failure can use up an ID but never returns one twice.
    [[nodiscard]] storage_ports::StoreResult<domain_ids::PersistentId> allocate();

    // Makes the record at least player_id, and at least 1, creating it if needed. Replaces a damaged
    // one, with a warning in the store's log. A record that was missing or damaged may have held a
    // higher ID, of an erased character, which can then be given out again.
    // CONFLICT for an ID above HIGHEST_PLAYER_ID, and RECOVERY_REQUIRED as for allocate().
    [[nodiscard]] storage_ports::StoreStatus raise_to(domain_ids::PersistentId player_id);

private:
    AtomicFileStore& files; // Borrowed store that holds the record.
};

} // namespace rots::storage_fs

#endif
