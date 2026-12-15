#include "../publication.h"
#include "rots/storage_fs/atomic_file_store.h"
#include "rots/storage_ports/board_store.h"
#include <chrono>
#include <fstream>
#include <gtest/gtest.h>

namespace {
namespace disk = std::filesystem;
using namespace rots::storage_fs;
using namespace rots::storage_ports;

// Own only the directory successfully reserved by this test.
class StorageFs : public testing::Test, public rots::diagnostic_log::DiagnosticLogger {
protected:
    void SetUp() override
    {
        std::error_code error;
        const auto system_temp = disk::temp_directory_path(error);
        ASSERT_FALSE(error) << error.message();
        const auto temporary = disk::canonical(system_temp, error);
        ASSERT_FALSE(error) << error.message();
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        for (int attempt = 0; attempt < 100; ++attempt) {
            const auto candidate = temporary / ("rots-store-" + std::to_string(stamp) + "-" + std::to_string(attempt));
            if (disk::create_directory(candidate, error)) {
                root = candidate;
                return;
            }
            ASSERT_FALSE(error) << error.message();
        }
        FAIL() << "Unable to reserve temporary root";
    }

    void TearDown() override
    {
        if (!root.empty()) {
            std::error_code error;
            disk::remove_all(root, error);
            EXPECT_FALSE(error) << error.message();
        }
    }

    void log(rots::diagnostic_log::Severity, std::string_view message) noexcept override
    {
        diagnostic.append(message);
    }

    // Read independently of the production read path.
    std::string bytes(const disk::path& relative) const
    {
        std::ifstream input(root / relative, std::ios::binary);
        EXPECT_TRUE(input) << relative;
        return { std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>() };
    }

    bool present(const disk::path& relative) const
    {
        std::error_code error;
        const bool found = disk::exists(root / relative, error);
        EXPECT_FALSE(error) << error.message();
        return found;
    }

    disk::path root; // Unique scratch tree.
    std::string diagnostic; // Every diagnostic emitted during a test.
};

TEST_F(StorageFs, ReplacesBinaryContentWithoutTouchingTheOtherRootOrWorkingDirectory)
{
    std::error_code error;
    const auto before = disk::current_path(error);
    ASSERT_FALSE(error);
    ASSERT_TRUE(disk::create_directory(root / "nested", error));
    AtomicFileStore first(root, *this);
    AtomicFileStore second(root / "nested", *this);
    ASSERT_TRUE(first.replace("state", "longer previous content"));
    ASSERT_TRUE(second.replace("state", "second"));
    const std::string binary("A\0B\r\n\xff", 6);
    ASSERT_TRUE(first.replace("state", binary));
    EXPECT_EQ(bytes("state"), binary);
    const auto loaded = first.read("state");
    ASSERT_TRUE(loaded);
    EXPECT_EQ(*loaded.value(), binary);
    EXPECT_EQ(bytes("nested/state"), "second");
    EXPECT_EQ(disk::current_path(error), before);
    EXPECT_FALSE(error);
}

TEST_F(StorageFs, ReadsExactBlocksAndBinaryTailsThroughNestedKeys)
{
    std::error_code error;
    ASSERT_TRUE(disk::create_directory(root / "records", error));
    AtomicFileStore store(root, *this);
    std::string payload(8192, 'a');
    for (int extra = 0; extra <= 1; ++extra) {
        ASSERT_TRUE(store.replace("records/account", payload));
        const auto result = store.read("records/account");
        ASSERT_TRUE(result);
        EXPECT_EQ(*result.value(), payload);
        payload.push_back('\0');
    }
}

TEST_F(StorageFs, DistinguishesMissingFromEmptyAndRejectsNonFiles)
{
    AtomicFileStore store(root, *this);
    const auto missing = store.read("missing");
    ASSERT_FALSE(missing);
    EXPECT_EQ(*missing.error(), StoreError::NotFound);
    ASSERT_TRUE(store.replace("empty", ""));
    const auto empty = store.read("empty");
    ASSERT_TRUE(empty);
    EXPECT_TRUE(empty.value()->empty());
    std::error_code error;
    ASSERT_TRUE(disk::create_directory(root / "directory", error));
    EXPECT_FALSE(store.read("directory"));
    EXPECT_FALSE(store.replace("directory", "data"));
    EXPECT_TRUE(disk::is_directory(root / "directory", error));
    EXPECT_FALSE(error);
}

TEST_F(StorageFs, RejectsAmbiguousKeysAndRelativeRootsWithoutLeakingPayloads)
{
    std::error_code error;
    ASSERT_TRUE(disk::create_directory(root / "owned", error));
    std::ofstream(root / "escape") << "outside";
    AtomicFileStore store(root / "owned", *this);
    AtomicFileStore relative(".", *this);
    const auto opened = relative.begin_write();
    ASSERT_FALSE(opened);
    EXPECT_EQ(*opened.error(), StoreError::InvalidArgument);
    const std::vector<disk::path> invalid { "", ".", "../escape", "dir/../file", root / "absolute",
        "C:other", "..\\other", "NuL.txt", "name.", "file:stream", ".RoTs-txn-state/new", "COM1.device",
        std::string("hidden\0suffix", 13) };
    for (const auto& key : invalid) {
        const auto saved = store.replace(key, "secret");
        ASSERT_FALSE(saved) << key;
        EXPECT_EQ(*saved.error(), StoreError::InvalidArgument) << key;
        const auto loaded = store.read(key);
        ASSERT_FALSE(loaded) << key;
        EXPECT_EQ(*loaded.error(), StoreError::InvalidArgument) << key;
    }
    EXPECT_EQ(bytes("escape"), "outside");
    EXPECT_FALSE(present("owned/hidden"));
    EXPECT_FALSE(present("absolute"));
    EXPECT_FALSE(diagnostic.empty());
    EXPECT_EQ(diagnostic.find("secret"), std::string::npos);
}

TEST_F(StorageFs, RejectsRedirectedLeavesAndParents)
{
    std::error_code error;
    ASSERT_TRUE(disk::create_directory(root / "owned", error));
    AtomicFileStore store(root / "owned", *this);
    std::ofstream(root / "other") << "outside";
    disk::create_symlink(root / "other", root / "owned/link", error);
    constexpr int WINDOWS_PRIVILEGE_NOT_HELD = 1314;
    if (error == std::errc::operation_not_permitted || error == std::errc::permission_denied || error.value() == WINDOWS_PRIVILEGE_NOT_HELD) {
        GTEST_SKIP() << error.message();
    }
    ASSERT_FALSE(error) << error.message();
    disk::create_directory_symlink(root, root / "owned/parent", error);
    ASSERT_FALSE(error) << error.message();
    const auto link = root / "owned/parent";
    const std::vector<disk::path> redirected { link, link / "", link / ".", link / "owned" };
    for (const auto& directory : redirected) {
        AtomicFileStore redirected_store(directory, *this);
        EXPECT_FALSE(redirected_store.begin_write()) << directory;
        EXPECT_FALSE(redirected_store.read("other")) << directory;
    }
    EXPECT_FALSE(store.read("link"));
    EXPECT_FALSE(store.replace("link", "changed"));
    EXPECT_FALSE(store.read("parent/other"));
    EXPECT_FALSE(store.replace("parent/other", "changed"));
    EXPECT_EQ(bytes("other"), "outside");
    EXPECT_TRUE(disk::is_symlink(root / "owned/link", error));
}

TEST_F(StorageFs, ReplacesDirectoryEntryWithoutTruncatingThePreviousFile)
{
    AtomicFileStore store(root, *this);
    ASSERT_TRUE(store.replace("record", "original"));
    std::error_code error;
    disk::create_hard_link(root / "record", root / "observer", error);
    ASSERT_FALSE(error) << error.message();
    ASSERT_TRUE(store.replace("record", "new"));
    EXPECT_EQ(bytes("observer"), "original");
    EXPECT_EQ(bytes("record"), "new");
}

// A one-post scratch board exercises the port without defining a production wire format.
class ScratchBoard final : public BoardStore {
public:
    explicit ScratchBoard(AtomicFileStore& store)
        : files(store)
    {
    }

    StoreResult<Records> load_board(std::int32_t board) const override
    {
        const auto key = std::to_string(board);
        const auto result = files.read(key);
        if (!result) {
            return StoreResult<Records>::failure(*result.error());
        }
        Records posts;
        posts.entries.emplace_back().body = *result.value();
        return StoreResult<Records>::success(std::move(posts));
    }

    StoreStatus save_board(TransactionGuard& batch, std::int32_t board, const Records& records) override
    {
        if (records.entries.size() != 1) {
            return StoreStatus::failure(StoreError::InvalidArgument);
        }
        const auto key = std::to_string(board);
        return files.stage(batch, key, records.entries.front().body);
    }

private:
    AtomicFileStore& files; // Shared transaction owner for the two boards.
};

TEST_F(StorageFs, CoordinatesTypedStoreWritesWithoutBorrowingPayloads)
{
    AtomicFileStore files(root, *this);
    ScratchBoard adapter(files);
    BoardStore& boards = adapter;
    TransactionCoordinator& coordinator = files;
    const auto batch = coordinator.begin_write();
    ASSERT_TRUE(batch);
    auto& guard = **batch.value();
    BoardStore::Records posts;
    posts.entries.emplace_back().body = "first";
    ASSERT_TRUE(boards.save_board(guard, 1, posts));
    posts.entries.front().body = "second";
    ASSERT_TRUE(boards.save_board(guard, 2, posts));
    posts.entries.clear();
    EXPECT_FALSE(boards.load_board(1));
    ASSERT_TRUE(guard.commit());
    const auto first = boards.load_board(1);
    const auto second = boards.load_board(2);
    ASSERT_TRUE(first);
    ASSERT_TRUE(second);
    ASSERT_EQ(first.value()->entries.size(), 1u);
    ASSERT_EQ(second.value()->entries.size(), 1u);
    EXPECT_EQ(first.value()->entries.front().body, "first");
    EXPECT_EQ(second.value()->entries.front().body, "second");
}

TEST_F(StorageFs, DiscardsAnAbandonedBatchAndConsumesACommitOnlyOnce)
{
    AtomicFileStore store(root, *this);
    TransactionCoordinator& coordinator = store;
    {
        const auto discarded = coordinator.begin_write();
        ASSERT_TRUE(discarded);
        ASSERT_TRUE(store.stage(**discarded.value(), "record", "abandoned"));
    }
    EXPECT_FALSE(present("record"));
    const auto batch = coordinator.begin_write();
    ASSERT_TRUE(batch);
    auto& guard = **batch.value();
    ASSERT_TRUE(store.stage(guard, "record", "committed"));
    ASSERT_TRUE(store.stage(guard, "other", "value"));
    EXPECT_FALSE(present("record"));
    ASSERT_TRUE(guard.commit());
    EXPECT_EQ(bytes("record"), "committed");
    EXPECT_EQ(bytes("other"), "value");
    EXPECT_FALSE(guard.commit());
    EXPECT_FALSE(store.stage(guard, "later", "data"));
    EXPECT_FALSE(present("later"));
}

TEST_F(StorageFs, RejectsDuplicateTargetsAndCrossStoreTransactionsBeforePublishing)
{
    AtomicFileStore store(root, *this);
    AtomicFileStore other(root, *this);
    const auto batch = store.begin_write();
    ASSERT_TRUE(batch);
    auto& guard = **batch.value();
    ASSERT_TRUE(store.stage(guard, "record", "first"));
    EXPECT_FALSE(store.stage(guard, "record", "duplicate"));
    EXPECT_FALSE(guard.commit());
    EXPECT_FALSE(present("record"));
    const auto foreign = store.begin_write();
    ASSERT_TRUE(foreign);
    auto& second = **foreign.value();
    ASSERT_TRUE(store.stage(second, "valid", "value"));
    const auto rejected = other.stage(second, "foreign", "value");
    ASSERT_FALSE(rejected);
    EXPECT_EQ(*rejected.error(), StoreError::InvalidArgument);
    const auto later = store.stage(second, "later", "value");
    ASSERT_FALSE(later);
    EXPECT_EQ(*later.error(), StoreError::Aborted);
    const auto aborted = second.commit();
    ASSERT_FALSE(aborted);
    EXPECT_EQ(*aborted.error(), StoreError::Aborted);
    const auto closed = second.commit();
    ASSERT_FALSE(closed);
    EXPECT_EQ(*closed.error(), StoreError::TransactionClosed);
    EXPECT_FALSE(present("valid"));
    EXPECT_FALSE(present("foreign"));
}

TEST_F(StorageFs, PreparationFailurePreservesOriginalAndForeignScratchFiles)
{
    AtomicFileStore store(root, *this);
    ASSERT_TRUE(store.replace("first", "old"));
    std::error_code error;
    ASSERT_TRUE(disk::create_directory(root / ".rots-txn-second", error));
    std::ofstream(root / ".rots-txn-second/old") << "untouched";
    const auto batch = store.begin_write();
    ASSERT_TRUE(batch);
    auto& guard = **batch.value();
    ASSERT_TRUE(store.stage(guard, "first", "new"));
    ASSERT_TRUE(store.stage(guard, "second", "new"));
    const auto result = guard.commit();
    ASSERT_FALSE(result);
    EXPECT_EQ(*result.error(), StoreError::Conflict);
    EXPECT_EQ(bytes("first"), "old");
    EXPECT_FALSE(present(".rots-txn-first"));
    EXPECT_EQ(bytes(".rots-txn-second/old"), "untouched");
}

// Fail selected operations while retaining real filesystem semantics on all others.
class FailingFiles final : public rots::storage_fs::detail::FileOperations {
public:
    std::error_code rename(const disk::path& from, const disk::path& destination) const noexcept override
    {
        if (destination.filename() == "third" || (fail_restore && from.filename() == "old")) {
            return std::make_error_code(std::errc::io_error);
        }
        return FileOperations::rename(from, destination);
    }

    std::error_code remove(const disk::path& file) const noexcept override
    {
        if (fail_remove && file.filename() == "second") {
            return std::make_error_code(std::errc::io_error);
        }

        if (fail_cleanup && file.filename() == "old") {
            return std::make_error_code(std::errc::io_error);
        }
        return FileOperations::remove(file);
    }

    bool fail_restore = false; // Refuse to restore a backup after the third publication fails.
    bool fail_remove = false; // Refuse to remove a newly published file.
    bool fail_cleanup = false; // Retain the backup after a complete commit.
};

TEST_F(StorageFs, ThirdPublicationFailureRestoresOriginalsRemovesCreatesAndAllowsRetry)
{
    AtomicFileStore store(root, *this);
    ASSERT_TRUE(store.replace("first", "one"));
    ASSERT_TRUE(store.replace("third", "three"));
    ASSERT_TRUE(store.replace("unrelated", "preserved"));
    const std::vector<rots::storage_fs::detail::Replacement> changes {
        { "first", "replacement" }, { "second", "created" }, { "third", "replacement" }
    };
    const FailingFiles operations;
    const auto result = rots::storage_fs::detail::commit_files(root, changes, operations);
    ASSERT_FALSE(result);
    EXPECT_EQ(*result.error(), StoreError::IoFailure);
    EXPECT_EQ(bytes("first"), "one");
    EXPECT_FALSE(present("second"));
    EXPECT_EQ(bytes("third"), "three");
    EXPECT_EQ(bytes("unrelated"), "preserved");
    ASSERT_TRUE(rots::storage_fs::detail::commit_files(root, changes, { }));
    EXPECT_EQ(bytes("second"), "created");
    EXPECT_EQ(bytes("third"), "replacement");
}

TEST_F(StorageFs, IncompleteRollbackPreservesARecoverableBackup)
{
    std::ofstream(root / "first") << "original";
    FailingFiles operations;
    operations.fail_restore = true;
    const auto result = rots::storage_fs::detail::commit_files(root, { { "first", "new" }, { "third", "fail" } }, operations);
    ASSERT_FALSE(result);
    EXPECT_EQ(*result.error(), StoreError::RecoveryRequired);
    EXPECT_EQ(bytes("first"), "new");
    EXPECT_EQ(bytes(".rots-txn-first/old"), "original");
}

TEST_F(StorageFs, RestrictsPublishedBytesAndRetainedBackupsToTheOwnerOnModeBasedFilesystems)
{
    if constexpr (disk::path::preferred_separator == '/') {
        AtomicFileStore store(root, *this);
        ASSERT_TRUE(store.replace("first", "original"));
        FailingFiles operations;
        operations.fail_restore = true;
        const auto result = rots::storage_fs::detail::commit_files(root,
            { { "first", "new" }, { "third", "fail" } }, operations);
        ASSERT_FALSE(result);
        ASSERT_EQ(*result.error(), StoreError::RecoveryRequired);
        const auto exposed = disk::perms::group_all | disk::perms::others_all;
        const std::vector<disk::path> paths { "first", ".rots-txn-first", ".rots-txn-first/old" };
        for (const auto& path : paths) {
            std::error_code error;
            const auto status = disk::status(root / path, error);
            ASSERT_FALSE(error) << error.message();
            EXPECT_EQ(status.permissions() & exposed, disk::perms::none) << path;
        }
    }
}

TEST_F(StorageFs, ContinuesRollbackWhenRemovingACreationFails)
{
    std::ofstream(root / "first") << "original";
    FailingFiles operations;
    operations.fail_remove = true;
    operations.fail_cleanup = true;
    const auto result = rots::storage_fs::detail::commit_files(root,
        { { "first", "new" }, { "second", "created" }, { "third", "fail" } }, operations);
    ASSERT_FALSE(result);
    EXPECT_FALSE(published(result));
    EXPECT_EQ(*result.error(), StoreError::RecoveryRequired);
    EXPECT_EQ(bytes("first"), "original");
    EXPECT_EQ(bytes("second"), "created");
    EXPECT_FALSE(present("third"));
}

TEST_F(StorageFs, ReportsUnpublishedCleanupFailureSeparately)
{
    std::ofstream(root / "first") << "original";
    std::error_code error;
    ASSERT_TRUE(disk::create_directory(root / ".rots-txn-second", error));
    FailingFiles operations;
    operations.fail_cleanup = true;
    const auto result = rots::storage_fs::detail::commit_files(root,
        { { "first", "new" }, { "second", "blocked" } }, operations);
    ASSERT_FALSE(result);
    EXPECT_FALSE(published(result));
    EXPECT_EQ(*result.error(), StoreError::CleanupFailed);
    EXPECT_EQ(bytes("first"), "original");
    EXPECT_EQ(bytes(".rots-txn-first/old"), "original");
    EXPECT_FALSE(present("second"));
}

TEST_F(StorageFs, ReportsCleanupSeparatelyAfterSuccessfulPublication)
{
    std::ofstream(root / "first") << "original";
    FailingFiles operations;
    operations.fail_cleanup = true;
    const auto result = rots::storage_fs::detail::commit_files(root, { { "first", "new" } }, operations);
    ASSERT_FALSE(result);
    EXPECT_TRUE(published(result));
    EXPECT_EQ(*result.error(), StoreError::CommittedCleanupFailed);
    EXPECT_EQ(bytes("first"), "new");
    EXPECT_EQ(bytes(".rots-txn-first/old"), "original");
}
} // namespace
