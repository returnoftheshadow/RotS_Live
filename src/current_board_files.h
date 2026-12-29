/* current_board_files.h */

#ifndef CURRENT_BOARD_FILES_H
#define CURRENT_BOARD_FILES_H

#include "board_persistence.h"

// Keeps each board in the files the server has always used: boards/<name>.boa for the posts, and
// the .index and .html web pages.
class CurrentBoardFiles : public BoardPersistence {
public:
    void load(board_info_type& board) override;
    void save(board_info_type& board) override;
};

#endif /* CURRENT_BOARD_FILES_H */
