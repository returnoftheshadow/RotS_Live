/* current_file_storage.h */

#ifndef CURRENT_FILE_STORAGE_H
#define CURRENT_FILE_STORAGE_H

#include "current_ban_files.h"
#include "current_board_files.h"
#include "current_kill_files.h"
#include "current_mail_files.h"
#include "storage_services.h"

// Holds the file code the server has always used, for each kind of data that goes through
// StorageServices. It must outlive the game that uses services().
class CurrentFileStorage {
public:
    [[nodiscard]] StorageServices services()
    {
        return { board_files, mail_files, kill_files, ban_files };
    }

private:
    // Each is lent to the game through services().
    CurrentBoardFiles board_files; // Bulletin boards.
    CurrentMailFiles mail_files; // Letters.
    CurrentKillFiles kill_files; // Player kills.
    CurrentBanFiles ban_files; // Banned sites.
};

#endif /* CURRENT_FILE_STORAGE_H */
