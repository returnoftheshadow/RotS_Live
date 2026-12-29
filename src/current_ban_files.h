/* current_ban_files.h */

#ifndef CURRENT_BAN_FILES_H
#define CURRENT_BAN_FILES_H

#include "ban_persistence.h"

// Keeps the banned sites in the file the server has always used, misc/badsites.
class CurrentBanFiles : public BanPersistence {
public:
    void load(ban_list_element*& out_bans) override;
    void save(const ban_list_element* bans) override;
};

#endif /* CURRENT_BAN_FILES_H */
