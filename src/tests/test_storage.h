/* test_storage.h */

#ifndef ROTS_TESTS_TEST_STORAGE_H
#define ROTS_TESTS_TEST_STORAGE_H

#include "../board_persistence.h"
#include "../current_file_storage.h"
#include "../storage_services.h"

namespace rots_tests {

// Hands every board to one destination, which a ScopedBoardRedirect can change for a while.
class ForwardingBoards : public BoardPersistence {
public:
    explicit ForwardingBoards(BoardPersistence& usual_destination)
        : destination(&usual_destination)
    {
    }

    void load(board_info_type& board) override { destination->load(board); }
    void save(board_info_type& board) override { destination->save(board); }

private:
    friend class ScopedBoardRedirect;

    BoardPersistence* destination; // Receives every board; never null.
};

// The storage of the unit-test program. The server's storage can be installed only once, so this
// object is installed, and tests change where it sends its work.
class ForwardingStorage {
public:
    [[nodiscard]] StorageServices services()
    {
        const StorageServices current = current_files.services();
        return { forwarding_boards, current.mail, current.kills, current.bans };
    }

private:
    friend class ScopedBoardRedirect;

    CurrentFileStorage current_files; // Where everything goes unless a test redirects it.
    ForwardingBoards forwarding_boards { current_files.services().boards }; // Lent to the game.
};

// The one object that gtest_main.cpp installs.
inline ForwardingStorage& forwarding_storage()
{
    static ForwardingStorage process_storage;
    return process_storage;
}

// The unit-test program's storage, except that <boards> keeps the boards.
[[nodiscard]] inline StorageServices services_with_boards(BoardPersistence& boards)
{
    const StorageServices usual = forwarding_storage().services();
    return { boards, usual.mail, usual.kills, usual.bans };
}

// Sends every board the game loads or saves to <destination> until the scope ends, then to where
// they went before. Scopes may nest.
class ScopedBoardRedirect {
public:
    explicit ScopedBoardRedirect(BoardPersistence& destination)
        : previous(forwarding_storage().forwarding_boards.destination)
    {
        forwarding_storage().forwarding_boards.destination = &destination;
    }

    ~ScopedBoardRedirect() { forwarding_storage().forwarding_boards.destination = previous; }

    ScopedBoardRedirect(const ScopedBoardRedirect&) = delete;
    ScopedBoardRedirect& operator=(const ScopedBoardRedirect&) = delete;

private:
    BoardPersistence* previous; // Where boards went before this scope.
};

} // namespace rots_tests

#endif /* ROTS_TESTS_TEST_STORAGE_H */
