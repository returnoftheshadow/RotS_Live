/* current_kill_files.h */

#ifndef CURRENT_KILL_FILES_H
#define CURRENT_KILL_FILES_H

#include "kill_persistence.h"

// Keeps the player kills in the file the server has always used, misc/pklist.
class CurrentKillFiles : public KillPersistence {
public:
    [[nodiscard]] int load() override;
    int replace(const PKILL* kills, int count) override;
    void add(const PKILL* kills, int count) override;
};

#endif /* CURRENT_KILL_FILES_H */
