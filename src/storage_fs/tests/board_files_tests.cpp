#include "../publication.h"
#include "rots/storage_fs/board_files.h"
#include "storage_fixture.h"
#include <array>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace {
using namespace rots::storage_fs;
using namespace rots::storage_ports;
using testing_support::NEW_WITH_PARENTS;
using testing_support::WITH_PARENTS;
using BoardStorage = testing_support::ScratchTree;
using GuardResult = StoreResult<std::unique_ptr<TransactionGuard>>;
namespace disk = std::filesystem;

constexpr std::int32_t NEWS = 1104;
constexpr std::size_t LIMIT = 4096;
constexpr char JSON_FILE[] = "boards/1104.json";
constexpr char INDEX_FILE[] = "boards/general.index";
constexpr char HTML_FILE[] = "boards/general.html";
constexpr std::array<const char*, 3> TARGETS { JSON_FILE, INDEX_FILE, HTML_FILE };
constexpr std::array<const char*, 2> PROJECTIONS { INDEX_FILE, HTML_FILE };

// Builds a sample News Board record with one post.
BoardStore::Records create_news()
{
    BoardStore::Records board;
    board.last_message = 8;
    board.entries.push_back({ 5, 123, "Old title", "Old text", 17 });
    return board;
}

TEST_F(BoardStorage, ReopensAnEmptyBoardWithItsCounterAndFreshProjections)
{
    {
        AtomicFileStore store(root, *this);
        BoardFiles adapter(store, LIMIT, WITH_PARENTS);
        BoardStore& boards = adapter;
        const GuardResult first = store.begin_write();
        ASSERT_TRUE(first);
        TransactionGuard& initial = **first.value();
        BoardStore::Records news = create_news();
        ASSERT_TRUE(boards.save_board(initial, NEWS, news));
        news.entries.clear();
        const StoreResult<BoardStore::Records> missing = boards.load_board(NEWS);
        ASSERT_FALSE(missing);
        EXPECT_EQ(*missing.error(), StoreError::NOT_FOUND);
        ASSERT_TRUE(initial.commit());
        EXPECT_NE(bytes(INDEX_FILE).find("Old title"), std::string::npos);
        EXPECT_NE(bytes(HTML_FILE).find("Old text"), std::string::npos);
        const GuardResult next = store.begin_write();
        ASSERT_TRUE(next);
        TransactionGuard& clearing = **next.value();
        ASSERT_TRUE(boards.save_board(clearing, NEWS, news));
        const StoreResult<BoardStore::Records> prior = boards.load_board(NEWS);
        ASSERT_TRUE(prior);
        ASSERT_EQ(prior.value()->entries.size(), 1u);
        EXPECT_EQ(prior.value()->entries.front().heading, "Old title");
        ASSERT_TRUE(clearing.commit());
    }

    EXPECT_EQ(bytes(JSON_FILE), R"({"schema_version":1,"last_message":8,"entries":[]})");
    EXPECT_EQ(bytes(INDEX_FILE), "<HTML>\n\r<BODY>\n\r<head>\n\r<title>News Board</title></head><br>\n\r");
    EXPECT_EQ(bytes(HTML_FILE), "<HTML>\n\r<BODY>\n\r<head>\n\r<title>News Board</title></head><br>\n\r"
                                "<dt>News Board</dt><br><hr><br>");
    AtomicFileStore reopened(root, *this);
    BoardFiles adapter(reopened, LIMIT, WITH_PARENTS);
    BoardStore& boards = adapter;
    const StoreResult<BoardStore::Records> saved = boards.load_board(NEWS);
    ASSERT_TRUE(saved);
    EXPECT_TRUE(saved.value()->entries.empty());
    BoardStore::Records updated = *saved.value();
    ASSERT_EQ(updated.last_message, 8);
    ++updated.last_message;
    updated.entries.push_back({ updated.last_message, 456, "Next", "New text", 4 });
    const GuardResult next = reopened.begin_write();
    ASSERT_TRUE(next);
    TransactionGuard& posting = **next.value();
    ASSERT_TRUE(boards.save_board(posting, NEWS, updated));
    ASSERT_TRUE(posting.commit());
    const StoreResult<BoardStore::Records> loaded = boards.load_board(NEWS);
    ASSERT_TRUE(loaded);
    ASSERT_EQ(loaded.value()->entries.size(), 1u);
    EXPECT_EQ(loaded.value()->entries.front().message_number, 9);
    EXPECT_NE(bytes(INDEX_FILE).find("general.html#Message9"), std::string::npos);
    EXPECT_NE(bytes(HTML_FILE).find("NAME=\"Message9\""), std::string::npos);
}

TEST_F(BoardStorage, RejectsUnknownObjectsAndDamagedOrOversizedCommittedBoards)
{
    EXPECT_EQ(board_json_key(1135), disk::path("boards/1135.json"));
    EXPECT_EQ(board_index_key(1135), disk::path("boards/Alkar.index"));
    EXPECT_EQ(board_html_key(1135), disk::path("boards/Alkar.html"));
    EXPECT_TRUE(board_json_key(1115).empty());
    EXPECT_TRUE(board_index_key(1115).empty());
    EXPECT_TRUE(board_html_key(1115).empty());

    AtomicFileStore store(root, *this);
    BoardFiles adapter(store, LIMIT, WITH_PARENTS);
    BoardStore& boards = adapter;
    const StoreResult<BoardStore::Records> unknown = boards.load_board(1115);
    ASSERT_FALSE(unknown);
    EXPECT_EQ(*unknown.error(), StoreError::INVALID_ARGUMENT);
    const GuardResult opened = store.begin_write();
    ASSERT_TRUE(opened);
    TransactionGuard& batch = **opened.value();
    ASSERT_TRUE(store.stage(batch, "prior", "data"));
    const StoreStatus save = boards.save_board(batch, 1115, { });
    ASSERT_FALSE(save);
    EXPECT_EQ(*save.error(), StoreError::INVALID_ARGUMENT);
    const StoreStatus committed = batch.commit();
    ASSERT_FALSE(committed);
    EXPECT_EQ(*committed.error(), StoreError::ABORTED);
    EXPECT_FALSE(present("prior"));
    ASSERT_TRUE(store.replace(JSON_FILE, "{}", NEW_WITH_PARENTS));
    const StoreResult<BoardStore::Records> damaged = boards.load_board(NEWS);
    ASSERT_FALSE(damaged);
    EXPECT_EQ(*damaged.error(), StoreError::CORRUPT_DATA);
    ASSERT_TRUE(store.replace(JSON_FILE, R"({"schema_version":1,"last_message":8,"entries":[]})"));
    BoardFiles bounded(store, 16, WITH_PARENTS);
    const StoreResult<BoardStore::Records> excess = bounded.load_board(NEWS);
    ASSERT_FALSE(excess);
    EXPECT_EQ(*excess.error(), StoreError::CORRUPT_DATA);
}

TEST_F(BoardStorage, AbortsEarlierStagesOnEitherProjectionConflictOrExpansion)
{
    AtomicFileStore store(root, *this);
    BoardFiles adapter(store, LIMIT, WITH_PARENTS);
    for (const char* key : PROJECTIONS) {
        SCOPED_TRACE(key);
        const GuardResult opened = store.begin_write();
        ASSERT_TRUE(opened);
        TransactionGuard& batch = **opened.value();
        ASSERT_TRUE(store.stage(batch, key, "already staged", WITH_PARENTS));
        const StoreStatus result = adapter.save_board(batch, NEWS, create_news());
        ASSERT_FALSE(result);
        EXPECT_EQ(*result.error(), StoreError::CONFLICT);
        const StoreStatus committed = batch.commit();
        ASSERT_FALSE(committed);
        EXPECT_EQ(*committed.error(), StoreError::ABORTED);
        EXPECT_FALSE(present("boards"));
    }

    const GuardResult guard = store.begin_write();
    ASSERT_TRUE(guard);
    TransactionGuard& batch = **guard.value();
    ASSERT_TRUE(store.stage(batch, "prior", "data"));
    BoardStore::Records record = create_news();
    // The JSON fits in 4096 bytes but each newline expands to four bytes in the HTML.
    record.entries.front().body.assign(1200, '\n');
    const StoreStatus result = adapter.save_board(batch, NEWS, record);
    ASSERT_FALSE(result);
    EXPECT_EQ(*result.error(), StoreError::INVALID_ARGUMENT);
    EXPECT_FALSE(batch.commit());
    EXPECT_FALSE(present("prior"));
    EXPECT_FALSE(present("boards"));
}

// Fail only publication to one selected projection. Allow rollback of earlier targets.
class RejectProjection final : public detail::FileOperations {
public:
    explicit RejectProjection(disk::path target)
        : blocked(std::move(target))
    {
    }

    std::error_code rename(const disk::path& from, const disk::path& destination) const noexcept override
    {
        if (destination == blocked) {
            return std::make_error_code(std::errc::permission_denied);
        }
        return FileOperations::rename(from, destination);
    }

private:
    disk::path blocked; // Projection selected for the publication failure.
};

TEST_F(BoardStorage, RestoresAllThreePreviousFilesWhenEitherProjectionFailsToPublish)
{
    AtomicFileStore store(root, *this);
    BoardFiles adapter(store, LIMIT, WITH_PARENTS);
    const GuardResult initial = store.begin_write();
    ASSERT_TRUE(initial);
    TransactionGuard& creating = **initial.value();
    ASSERT_TRUE(adapter.save_board(creating, NEWS, create_news()));
    ASSERT_TRUE(creating.commit());

    // Capture the adapter's actual staged replacement for the backend's fault-injection seam.
    std::vector<detail::Replacement> changes;
    std::vector<std::string> previous;
    changes.reserve(TARGETS.size());
    previous.reserve(TARGETS.size());
    {
        const GuardResult replacement = store.begin_write();
        ASSERT_TRUE(replacement);
        TransactionGuard& batch = **replacement.value();
        BoardStore::Records cleared;
        cleared.last_message = 8;
        ASSERT_TRUE(adapter.save_board(batch, NEWS, cleared));
        for (const char* key : TARGETS) {
            previous.push_back(bytes(key));
            const StoreResult<std::string> staged = store.read_for_update(batch, key);
            ASSERT_TRUE(staged);
            ASSERT_NE(*staged.value(), previous.back());
            changes.push_back({ key, *staged.value(), WITH_PARENTS });
        }
    }

    for (const char* key : PROJECTIONS) {
        SCOPED_TRACE(key);
        const RejectProjection fault(root / key);
        const StoreStatus result = detail::commit_files(root, changes, fault);
        ASSERT_FALSE(result);
        EXPECT_EQ(*result.error(), StoreError::IO_FAILURE);
        for (std::size_t target = 0; target < TARGETS.size(); ++target) {
            EXPECT_EQ(bytes(TARGETS[target]), previous[target]);
        }
        const StoreResult<std::vector<Reservation>> reservations = store.inspect_recovery("boards");
        ASSERT_TRUE(reservations);
        EXPECT_TRUE(reservations.value()->empty());
    }
}
} // namespace
