/* kill_persistence.h */

#ifndef KILL_PERSISTENCE_H
#define KILL_PERSISTENCE_H

#include "pkill.h"

// Keeps the record of player kills. The rows it is given name players as pkill_tab does once the
// game has booted, and pkill_reference_idnum() turns that into a player ID. Expired rows are
// left out. So are rows where either player has no ID, and each of those logs an error. With a
// <count> of 0, <kills> may be null and is not read.
class KillPersistence {
public:
    virtual ~KillPersistence() = default;

    // Puts every recorded kill into pkill_tab, oldest first, and returns their number. Each row
    // names its players by ID. The table must be empty, and __pkill_extend_tab() has to make the
    // room, because the game extends the table again later.
    [[nodiscard]] virtual int load() = 0;

    // Makes <kills> the whole record, and returns how many of them it kept.
    virtual int replace(const PKILL* kills, int count) = 0;

    // Adds <kills> after the ones on record.
    virtual void add(const PKILL* kills, int count) = 0;
};

#endif /* KILL_PERSISTENCE_H */
