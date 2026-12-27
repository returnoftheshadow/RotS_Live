/* current_file_storage.h */

#ifndef CURRENT_FILE_STORAGE_H
#define CURRENT_FILE_STORAGE_H

#include "current_board_files.h"
#include "storage_services.h"

// Holds the file code the server has always used, for each kind of data that goes through
// StorageServices. It must outlive the game that uses services().
class CurrentFileStorage {
public:
    [[nodiscard]] StorageServices services() { return { board_files }; }

private:
    CurrentBoardFiles board_files; // Lent to the game through services().
};

#endif /* CURRENT_FILE_STORAGE_H */
