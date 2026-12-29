/* board_persistence.h */

#ifndef BOARD_PERSISTENCE_H
#define BOARD_PERSISTENCE_H

struct board_info_type;

// Loads and saves one bulletin board. The game decides when: a finished post waits in memory until
// a later command saves the board.
class BoardPersistence {
public:
    virtual ~BoardPersistence() = default;

    // Fills a newly built board. Without a record, the board stays as it was built. A record that
    // cannot be used is removed, and the board is left without posts but with the counter that
    // was read.
    virtual void load(board_info_type& board) = 0;

    // A board without posts has its record removed.
    virtual void save(board_info_type& board) = 0;
};

#endif /* BOARD_PERSISTENCE_H */
