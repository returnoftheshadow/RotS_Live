#include "../publication.h"
#include "rots/storage_fs/atomic_file_store.h"
#include "rots/storage_ports/board_store.h"
#include "rots/storage_ports/exploit_log_store.h"
#include "storage_fixture.h"
#include <algorithm>
#include <array>
#include <fstream>
#include <gtest/gtest.h>
#include <string>
#include <utility>
#include <vector>

namespace {
namespace disk = std::filesystem;
using namespace rots::storage_fs;
using namespace rots::storage_ports;

using testing_support::NEW_WITH_PARENTS;
using StorageFs = testing_support::ScratchTree;
using GuardResult = StoreResult<std::unique_ptr<TransactionGuard>>;

// Keep a fixed-size trace even while the store is rolling back.
struct IssueTrace final : FileIssueSink {
    void record(const FileIssue& issue) noexcept override
    {
        if (count < events.size()) {
            events[count] = issue;
            children[count] = disk::path::string_type(issue.child);
            events[count].child = { };
        }
        ++count;
    }

    std::array<FileIssue, 8> events { }; // Captured in callback order, without the entry name.
    // Copied entry names, which the issue only borrows.
    std::array<disk::path::string_type, 8> children { };
    std::size_t count = 0; // Counts callbacks beyond the buffer as well.
};

TEST_F(StorageFs, BoundsEveryReadIncludingTheShortTailWithoutReturningAPrefix)
{
    constexpr std::array<std::size_t, 4> LENGTHS { 0u, 8191u, 8192u, 8193u };
    for (const std::size_t length : LENGTHS) {
        SCOPED_TRACE(length);
        IssueTrace trace;
        AtomicFileStore store(root, *this, &trace);
        std::string data(length, 'a');
        if (!data.empty()) {
            data.back() = '\0';
        }
        std::ofstream(root / "private", std::ios::binary) << data;
        const std::array<std::size_t, 2> limits { length, length + 1 };
        for (const std::size_t limit : limits) {
            const StoreResult<std::string> loaded = store.read_bounded("private", limit);
            ASSERT_TRUE(loaded);
            EXPECT_EQ(*loaded.value(), data);
        }
        EXPECT_EQ(trace.count, 0u);
        if (length > 0) {
            const StoreResult<std::string> excess = store.read_bounded("private", length - 1);
            ASSERT_FALSE(excess);
            EXPECT_EQ(excess.value(), nullptr);
            EXPECT_EQ(*excess.error(), StoreError::CORRUPT_DATA);
            ASSERT_EQ(trace.count, 1u);
            EXPECT_EQ(trace.events[0].scope, FileScope::SINGLE);
            EXPECT_EQ(trace.events[0].item, 1u);
            EXPECT_EQ(trace.events[0].action, "read_limit");
            EXPECT_EQ(trace.events[0].reason, StoreError::CORRUPT_DATA);
            EXPECT_EQ(trace.events[0].platform_error, 0);
        }
    }
    EXPECT_EQ(diagnostic.find("private"), std::string::npos);
}

TEST_F(StorageFs, RejectsAnOversizedFileBeforeOpeningItsPayload)
{
    IssueTrace trace;
    AtomicFileStore store(root, *this, &trace);
    const disk::path file = root / "oversized";
    std::ofstream(file) << "too large";
    disk::permissions(file, disk::perms::none);
    const StoreResult<std::string> result = store.read_bounded("oversized", 1);
    disk::permissions(file, disk::perms::owner_all);
    ASSERT_FALSE(result);
    EXPECT_EQ(*result.error(), StoreError::CORRUPT_DATA);
    ASSERT_EQ(trace.count, 1u);
    EXPECT_EQ(trace.events[0].action, "read_limit");
}

TEST_F(StorageFs, DistinguishesMissingInputFromInvalidKeysAndAnUnavailableRoot)
{
    IssueTrace trace;
    AtomicFileStore store(root, *this, &trace);
    const StoreResult<std::string> missing = store.read_bounded("missing", 0);
    ASSERT_FALSE(missing);
    EXPECT_EQ(*missing.error(), StoreError::NOT_FOUND);
    const StoreResult<std::string> traversal = store.read_bounded("../invalid", 0);
    ASSERT_FALSE(traversal);
    EXPECT_EQ(*traversal.error(), StoreError::INVALID_ARGUMENT);
    AtomicFileStore absent(root / "missing", *this, &trace);
    EXPECT_FALSE(absent.begin_write());
    ASSERT_EQ(trace.count, 3u);
    EXPECT_EQ(trace.events[0].reason, StoreError::NOT_FOUND);
    EXPECT_EQ(trace.events[0].scope, FileScope::SINGLE);
    EXPECT_EQ(trace.events[1].reason, StoreError::INVALID_ARGUMENT);
    EXPECT_EQ(trace.events[2].scope, FileScope::ROOT);
    EXPECT_EQ(trace.events[2].item, 0u);
    EXPECT_EQ(trace.events[2].reason, StoreError::NOT_FOUND);
    std::error_code error;
    const disk::file_status status = disk::symlink_status(root / "missing", error);
    ASSERT_EQ(status.type(), disk::file_type::not_found);
    EXPECT_EQ(trace.events[2].platform_error, error.value());
}

TEST_F(StorageFs, AssociatesStageAndPreparationFailuresWithTheAttemptedTarget)
{
    IssueTrace trace;
    AtomicFileStore store(root, *this, &trace);
    ASSERT_TRUE(store.replace("occupied", "original"));
    const GuardResult invalid = store.begin_write();
    ASSERT_TRUE(invalid);
    TransactionGuard& invalid_guard = **invalid.value();
    ASSERT_TRUE(store.stage(invalid_guard, "first", "one"));
    EXPECT_FALSE(store.stage(invalid_guard, "FIRST", "alias"));
    ASSERT_EQ(trace.count, 1u);
    EXPECT_EQ(trace.events[0].scope, FileScope::BATCH);
    EXPECT_EQ(trace.events[0].action, "stage");
    EXPECT_EQ(trace.events[0].item, 2u);
    EXPECT_EQ(trace.events[0].reason, StoreError::CONFLICT);

    const GuardResult valid = store.begin_write();
    ASSERT_TRUE(valid);
    TransactionGuard& valid_guard = **valid.value();
    ASSERT_TRUE(store.stage(valid_guard, "new/first", "one", NEW_WITH_PARENTS));
    ASSERT_TRUE(store.stage(valid_guard, "occupied", "replacement", NEW_WITH_PARENTS));
    const StoreStatus result = valid_guard.commit();
    ASSERT_FALSE(result);
    EXPECT_EQ(*result.error(), StoreError::ALREADY_EXISTS);
    ASSERT_EQ(trace.count, 2u);
    EXPECT_EQ(trace.events[1].scope, FileScope::BATCH);
    EXPECT_EQ(trace.events[1].action, "target");
    EXPECT_EQ(trace.events[1].item, 2u);
    EXPECT_EQ(trace.events[1].reason, StoreError::ALREADY_EXISTS);
    EXPECT_FALSE(present("new"));
    EXPECT_EQ(bytes("occupied"), "original");
}

TEST_F(StorageFs, ReportsReadErrorsSeparatelyFromExcessBytesWhenPermissionsAreEnforced)
{
    if constexpr (disk::path::preferred_separator == '/') {
        IssueTrace trace;
        AtomicFileStore store(root, *this, &trace);
        ASSERT_TRUE(store.replace("restricted", "data"));
        std::error_code error;
        disk::permissions(root / "restricted", disk::perms::none, error);
        ASSERT_FALSE(error);
        if (std::ifstream(root / "restricted")) {
            GTEST_SKIP() << "Current user can read files with no permission bits";
        }
        const StoreResult<std::string> failed = store.read_bounded("restricted", 4);
        ASSERT_FALSE(failed);
        EXPECT_EQ(*failed.error(), StoreError::IO_FAILURE);
        ASSERT_EQ(trace.count, 1u);
        EXPECT_EQ(trace.events[0].action, "read");
        EXPECT_NE(trace.events[0].platform_error, 0);
    }
}

TEST_F(StorageFs, CountsHiddenReservationsAndRefusesToTreatTheDirectoryAsEmpty)
{
    IssueTrace trace;
    AtomicFileStore store(root, *this, &trace);
    ASSERT_TRUE(store.list_bounded({ }, 0));
    std::error_code error;
    ASSERT_TRUE(disk::create_directory(root / ".rots-txn-private", error));
    const StoreResult<std::vector<DirectoryEntry>> ordinary = store.list();
    ASSERT_TRUE(ordinary);
    EXPECT_TRUE(ordinary.value()->empty());
    const StoreResult<std::vector<DirectoryEntry>> oversized = store.list_bounded({ }, 0);
    ASSERT_FALSE(oversized);
    EXPECT_EQ(*oversized.error(), StoreError::CORRUPT_DATA);
    const StoreResult<std::vector<DirectoryEntry>> reserved = store.list_bounded({ }, 1);
    ASSERT_FALSE(reserved);
    EXPECT_EQ(*reserved.error(), StoreError::CONFLICT);
    ASSERT_EQ(trace.count, 2u);
    EXPECT_EQ(trace.events[0].scope, FileScope::LISTING);
    EXPECT_EQ(trace.events[0].item, 1u);
    EXPECT_TRUE(trace.children[0].empty());
    EXPECT_EQ(trace.events[1].action, "list_reservation");
    EXPECT_EQ(trace.children[1], disk::path(".rots-txn-private").native());
    EXPECT_EQ(diagnostic.find(".rots-txn-private"), std::string::npos);
    const StoreResult<std::vector<Reservation>> inspected = store.inspect_recovery();
    ASSERT_TRUE(inspected);
    ASSERT_EQ(inspected.value()->size(), 1u);
    EXPECT_TRUE(inspected.value()->front().empty);
    EXPECT_TRUE(present(".rots-txn-private"));
}

TEST_F(StorageFs, BoundsSortedInventoryAndReportsTheFirstExcessPosition)
{
    IssueTrace trace;
    AtomicFileStore store(root, *this, &trace);
    const StoreResult<std::vector<DirectoryEntry>> absent = store.list_bounded("nested", 1);
    ASSERT_FALSE(absent);
    EXPECT_EQ(*absent.error(), StoreError::NOT_FOUND);
    ASSERT_TRUE(store.replace("nested/z", "", NEW_WITH_PARENTS));
    ASSERT_TRUE(store.replace("nested/a", "", NEW_WITH_PARENTS));
    const StoreResult<std::vector<DirectoryEntry>> listing = store.list_bounded("nested", 2);
    ASSERT_TRUE(listing);
    ASSERT_EQ(listing.value()->size(), 2u);
    EXPECT_EQ(listing.value()->front().key, "nested/a");
    EXPECT_EQ(listing.value()->back().key, "nested/z");
    const StoreResult<std::vector<DirectoryEntry>> overflow = store.list_bounded("nested", 1);
    ASSERT_FALSE(overflow);
    EXPECT_EQ(*overflow.error(), StoreError::CORRUPT_DATA);
    ASSERT_EQ(trace.count, 2u);
    EXPECT_EQ(trace.events[0].scope, FileScope::LISTING);
    EXPECT_EQ(trace.events[0].item, 0u);
    EXPECT_EQ(trace.events[1].scope, FileScope::LISTING);
    EXPECT_EQ(trace.events[1].item, 2u);
    EXPECT_EQ(trace.events[1].action, "list_limit");
}

TEST_F(StorageFs, NamesTheRefusedEntryOnlyToTheTypedObserver)
{
    IssueTrace trace;
    AtomicFileStore store(root, *this, &trace);
    ASSERT_TRUE(store.replace("nested/good", "", NEW_WITH_PARENTS));
    ASSERT_TRUE(std::ofstream(root / "nested/bad~name"));
    const StoreResult<std::vector<DirectoryEntry>> refused = store.list_bounded("nested", 4);
    ASSERT_FALSE(refused);
    EXPECT_EQ(*refused.error(), StoreError::INVALID_ARGUMENT);
    ASSERT_EQ(trace.count, 1u);
    EXPECT_EQ(trace.events[0].action, "list_name");
    EXPECT_EQ(trace.children[0], disk::path("bad~name").native());
    EXPECT_EQ(diagnostic.find("bad~name"), std::string::npos);
    ASSERT_TRUE(disk::remove(root / "nested/bad~name"));
    ASSERT_TRUE(disk::remove(root / "nested/good"));
    const StoreResult<std::string> missing = store.read_bounded("nested/absent", 8);
    ASSERT_FALSE(missing);
    ASSERT_EQ(trace.count, 2u);
    EXPECT_EQ(trace.events[1].scope, FileScope::SINGLE);
    EXPECT_TRUE(trace.children[1].empty());
}

TEST_F(StorageFs, CountsPendingCleanupEvenWhenVerifyingOnlyPublishedFiles)
{
    AtomicFileStore store(root, *this);
    ASSERT_TRUE(store.replace("published", "saved"));
    std::error_code error;
    ASSERT_TRUE(disk::create_directory(root / ".rots-txn-published", error));
    std::ofstream(root / ".rots-txn-published/old") << "retained";
    const StoreResult<std::vector<DirectoryEntry>> excess = store.list_bounded({ }, 1, ReservationPolicy::IGNORE);
    ASSERT_FALSE(excess);
    EXPECT_EQ(*excess.error(), StoreError::CORRUPT_DATA);
    const StoreResult<std::vector<DirectoryEntry>> visible = store.list_bounded({ }, 2, ReservationPolicy::IGNORE);
    ASSERT_TRUE(visible);
    ASSERT_EQ(visible.value()->size(), 1u);
    EXPECT_EQ(visible.value()->front().key, "published");
    const StoreResult<std::vector<DirectoryEntry>> strict = store.list_bounded({ }, 2);
    ASSERT_FALSE(strict);
    EXPECT_EQ(*strict.error(), StoreError::CONFLICT);
    EXPECT_EQ(bytes(".rots-txn-published/old"), "retained");
}

TEST_F(StorageFs, RefusesAmbiguousCaseVariantsOnCaseSensitiveVolumes)
{
    AtomicFileStore store(root, *this);
    ASSERT_TRUE(store.replace("Alias", "one"));
    if (present("alias")) {
        GTEST_SKIP() << "Volume aliases ASCII case";
    }
    ASSERT_TRUE(store.replace("alias", "two"));
    const StoreResult<std::vector<DirectoryEntry>> ambiguous = store.list_bounded({ }, 2);
    ASSERT_FALSE(ambiguous);
    EXPECT_EQ(*ambiguous.error(), StoreError::CONFLICT);
    EXPECT_EQ(bytes("Alias"), "one");
    EXPECT_EQ(bytes("alias"), "two");
}

TEST_F(StorageFs, ReplacesBinaryContentWithoutTouchingTheOtherRootOrWorkingDirectory)
{
    std::error_code error;
    const disk::path before = disk::current_path(error);
    ASSERT_FALSE(error);
    ASSERT_TRUE(disk::create_directory(root / "nested", error));
    AtomicFileStore first(root, *this);
    AtomicFileStore second(root / "nested", *this);
    ASSERT_TRUE(first.replace("state", "longer previous content"));
    ASSERT_TRUE(second.replace("state", "second"));
    const std::string binary("A\0B\r\n\xff", 6);
    ASSERT_TRUE(first.replace("state", binary));
    EXPECT_EQ(bytes("state"), binary);
    const StoreResult<std::string> loaded = first.read("state");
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
        SCOPED_TRACE(extra);
        ASSERT_TRUE(store.replace("records/account", payload));
        const StoreResult<std::string> result = store.read("records/account");
        ASSERT_TRUE(result);
        EXPECT_EQ(*result.value(), payload);
        payload.push_back('\0');
    }
}

TEST_F(StorageFs, DistinguishesMissingFromEmptyAndRejectsNonFiles)
{
    AtomicFileStore store(root, *this);
    const StoreResult<std::string> missing = store.read("missing");
    ASSERT_FALSE(missing);
    EXPECT_EQ(*missing.error(), StoreError::NOT_FOUND);
    ASSERT_TRUE(store.replace("empty", ""));
    const StoreResult<std::string> empty = store.read("empty");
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
    const GuardResult opened = relative.begin_write();
    ASSERT_FALSE(opened);
    EXPECT_EQ(*opened.error(), StoreError::INVALID_ARGUMENT);
    const std::vector<disk::path> invalid { "", ".", "../escape", "dir/../file", root / "absolute",
        "C:other", "..\\other", "NuL.txt", "name.", "file:stream", ".RoTs-txn-state/new",
        "COM1.device", std::string("hidden\0suffix", 13) };
    for (const disk::path& key : invalid) {
        const StoreStatus saved = store.replace(key, "secret");
        ASSERT_FALSE(saved) << key;
        EXPECT_EQ(*saved.error(), StoreError::INVALID_ARGUMENT) << key;
        const StoreResult<std::string> loaded = store.read(key);
        ASSERT_FALSE(loaded) << key;
        EXPECT_EQ(*loaded.error(), StoreError::INVALID_ARGUMENT) << key;
    }
    EXPECT_EQ(bytes("escape"), "outside");
    EXPECT_FALSE(present("owned/hidden"));
    EXPECT_FALSE(present("absolute"));
    EXPECT_FALSE(diagnostic.empty());
    EXPECT_EQ(diagnostic.find("secret"), std::string::npos);
}

TEST_F(StorageFs, RefusesEveryDeviceNameWhateverItsCaseOrExtension)
{
    AtomicFileStore store(root, *this);
    constexpr std::array<std::string_view, 16> RESERVED_DEVICES {
        "con", "prn", "aux", "nul", "conin$", "conout$", "com0", "com1",
        "com9", "lpt0", "lpt1", "lpt9", "CON", "Com0.txt", "con .txt", "ConIn$.a.b"
    };
    for (const std::string_view device : RESERVED_DEVICES) {
        const StoreStatus saved = store.replace(device, "data");
        ASSERT_FALSE(saved) << device;
        EXPECT_EQ(*saved.error(), StoreError::INVALID_ARGUMENT) << device;
    }

    constexpr std::array<std::string_view, 7> ALLOWED_NAMES {
        "conx", "com", "com10", "lptx", "u-con", "a.con", "con-1"
    };
    for (const std::string_view name : ALLOWED_NAMES) {
        EXPECT_TRUE(store.replace(name, "data")) << name;
    }
}

TEST_F(StorageFs, RefusesNamesSomeSystemsCannotStore)
{
    AtomicFileStore store(root, *this);
    constexpr std::string_view REFUSED_CHARS = "<>:\"\\|?*~\x01\x1f\x7f\x80\xe9";
    for (const char refused : REFUSED_CHARS) {
        const std::string name = std::string("a") + refused + "b";
        EXPECT_FALSE(store.replace(name, "data")) << static_cast<int>(refused);
    }

    constexpr std::array<std::string_view, 5> REFUSED_NAMES {
        "a ", "a.", " ", ".rots-txn-", ".ROTS-TXN-a"
    };
    for (const std::string_view name : REFUSED_NAMES) {
        EXPECT_FALSE(store.replace(name, "data")) << name;
    }

    constexpr std::array<std::string_view, 6> ACCEPTED_NAMES {
        " a", ".a", "a b", "a@b.c", "%+-_$!", ".rots-tx"
    };
    for (const std::string_view name : ACCEPTED_NAMES) {
        EXPECT_TRUE(store.replace(name, "data")) << name;
    }
}

TEST_F(StorageFs, RejectsRedirectedLeavesAndParents)
{
    std::error_code error;
    ASSERT_TRUE(disk::create_directory(root / "owned", error));
    AtomicFileStore store(root / "owned", *this);
    std::ofstream(root / "other") << "outside";
    disk::create_symlink(root / "other", root / "owned/link", error);
    constexpr int WINDOWS_PRIVILEGE_NOT_HELD = 1314;
    if (error == std::errc::operation_not_permitted || error == std::errc::permission_denied
        || error.value() == WINDOWS_PRIVILEGE_NOT_HELD) {
        GTEST_SKIP() << error.message();
    }
    ASSERT_FALSE(error) << error.message();
    disk::create_directory_symlink(root, root / "owned/parent", error);
    ASSERT_FALSE(error) << error.message();
    const disk::path link = root / "owned/parent";
    const std::vector<disk::path> redirected { link, link / "", link / ".", link / "owned" };
    for (const disk::path& directory : redirected) {
        AtomicFileStore redirected_store(directory, *this);
        EXPECT_FALSE(redirected_store.begin_write()) << directory;
        EXPECT_FALSE(redirected_store.read("other")) << directory;
    }
    EXPECT_FALSE(store.list());
    EXPECT_FALSE(store.list("parent"));
    EXPECT_FALSE(store.list_bounded({ }, 10));
    EXPECT_FALSE(store.list_bounded("parent", 10));
    EXPECT_FALSE(store.read_bounded("link", 10));
    EXPECT_FALSE(store.inspect_recovery("parent"));
    WriteOptions options;
    options.create_parents = true;
    EXPECT_FALSE(store.replace("parent/created/record", "changed", options));
    EXPECT_FALSE(present("created"));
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

// An exploit log kept as one byte per event, its type, newest first, in a file named for the
// character.
class ScratchExploitLog final : public ExploitLogStore {
public:
    explicit ScratchExploitLog(AtomicFileStore& store)
        : files(store)
    {
    }

    StoreResult<rots::persistence_dto::ExploitHistory> load_history(CharacterKey key) const override
    {
        using History = rots::persistence_dto::ExploitHistory;
        const StoreResult<std::string> saved = files.read(key.name);
        if (!saved) {
            return StoreResult<History>::failure(*saved.error());
        }
        History history;
        const std::string& codes = *saved.value();
        for (const char code : codes) {
            history.entries.emplace_back().type = code;
        }
        return StoreResult<History>::success(std::move(history));
    }

    StoreStatus append(TransactionGuard& batch, CharacterKey key,
        const std::vector<rots::persistence_dto::ExploitEntry>& events) override
    {
        const StoreResult<std::string> previous = files.read(key.name);
        if (!previous) {
            return StoreStatus::failure(*previous.error());
        }
        std::string encoded;
        for (const rots::persistence_dto::ExploitEntry& event : events) {
            encoded.push_back(static_cast<char>(event.type));
        }
        return files.stage(batch, key.name, encoded + *previous.value());
    }

private:
    AtomicFileStore& files; // Borrowed store of the logs, so a batch can carry other files too.
};

TEST_F(StorageFs, StagesMultipleExploitsNewestFirstWithTheCharacterSave)
{
    AtomicFileStore store(root, *this);
    ScratchExploitLog adapter(store);
    ExploitLogStore& log = adapter;
    const CharacterKey key { "owner@example.invalid", "Mira" };
    ASSERT_TRUE(store.replace("Mira", "P"));
    const GuardResult batch = store.begin_write();
    ASSERT_TRUE(batch);
    TransactionGuard& guard = **batch.value();
    std::vector<rots::persistence_dto::ExploitEntry> events(2);
    events.front().type = 'S';
    events.back().type = 'L';
    ASSERT_TRUE(log.append(guard, key, events));
    events.clear();
    ASSERT_TRUE(store.stage(guard, "character", "updated"));
    EXPECT_EQ(bytes("Mira"), "P");
    ASSERT_TRUE(guard.commit());
    EXPECT_EQ(bytes("character"), "updated");
    EXPECT_EQ(bytes("Mira"), "SLP");
    const StoreResult<rots::persistence_dto::ExploitHistory> saved = log.load_history(key);
    ASSERT_TRUE(saved);
    ASSERT_EQ(saved.value()->entries.size(), 3u);
    EXPECT_EQ(saved.value()->entries.front().type, 'S');
    EXPECT_EQ(saved.value()->entries.back().type, 'P');
}

// A board store that keeps one post body per board, in a file named for the board number.
class ScratchBoard final : public BoardStore {
public:
    explicit ScratchBoard(AtomicFileStore& store)
        : files(store)
    {
    }

    StoreResult<Records> load_board(std::int32_t board) const override
    {
        const std::string key = std::to_string(board);
        const StoreResult<std::string> result = files.read(key);
        if (!result) {
            return StoreResult<Records>::failure(*result.error());
        }
        Records posts;
        posts.entries.emplace_back().body = *result.value();
        return StoreResult<Records>::success(std::move(posts));
    }

    StoreStatus save_board(
        TransactionGuard& batch, std::int32_t board, const Records& records) override
    {
        if (records.entries.size() != 1) {
            return StoreStatus::failure(StoreError::INVALID_ARGUMENT);
        }
        const std::string key = std::to_string(board);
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
    const GuardResult batch = coordinator.begin_write();
    ASSERT_TRUE(batch);
    TransactionGuard& guard = **batch.value();
    BoardStore::Records posts;
    posts.entries.emplace_back().body = "first";
    ASSERT_TRUE(boards.save_board(guard, 1, posts));
    posts.entries.front().body = "second";
    ASSERT_TRUE(boards.save_board(guard, 2, posts));
    posts.entries.clear();
    EXPECT_FALSE(boards.load_board(1));
    ASSERT_TRUE(guard.commit());
    const StoreResult<BoardStore::Records> first = boards.load_board(1);
    const StoreResult<BoardStore::Records> second = boards.load_board(2);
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
        const GuardResult discarded = coordinator.begin_write();
        ASSERT_TRUE(discarded);
        ASSERT_TRUE(store.stage(**discarded.value(), "record", "abandoned"));
    }
    EXPECT_FALSE(present("record"));
    const GuardResult batch = coordinator.begin_write();
    ASSERT_TRUE(batch);
    TransactionGuard& guard = **batch.value();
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

TEST_F(StorageFs, RejectsCaseAliasesAndNestedTargetsInEitherReservationOrder)
{
    AtomicFileStore store(root, *this);
    for (const char* conflict : { "Archive/GEAR", "archive/gear/child", "ARCHIVE" }) {
        SCOPED_TRACE(conflict);
        for (const bool reserve_first : { false, true }) {
            SCOPED_TRACE(reserve_first);
            const GuardResult batch = store.begin_write();
            ASSERT_TRUE(batch);
            TransactionGuard& guard = **batch.value();
            const auto reserve = [&]() -> StoreStatus {
                return store.reserve_absent(guard, "archive/gear");
            };
            const auto stage = [&]() -> StoreStatus {
                return store.stage(guard, conflict, "data", NEW_WITH_PARENTS);
            };
            const auto claim_first = [&]() -> StoreStatus {
                if (reserve_first) {
                    return reserve();
                }
                return stage();
            };
            const auto claim_second = [&]() -> StoreStatus {
                if (reserve_first) {
                    return stage();
                }
                return reserve();
            };
            ASSERT_TRUE(claim_first());
            const StoreStatus rejected = claim_second();
            ASSERT_FALSE(rejected) << conflict;
            EXPECT_EQ(*rejected.error(), StoreError::CONFLICT);
            EXPECT_FALSE(guard.commit());
            EXPECT_FALSE(present(conflict));
        }
    }
    const GuardResult siblings = store.begin_write();
    ASSERT_TRUE(siblings);
    TransactionGuard& guard = **siblings.value();
    ASSERT_TRUE(store.reserve_absent(guard, "archive/gear"));
    ASSERT_TRUE(store.stage(guard, "archive/gear.json", "data", NEW_WITH_PARENTS));
    ASSERT_TRUE(guard.commit());
    EXPECT_EQ(bytes("archive/gear.json"), "data");
}

TEST_F(StorageFs, RejectsTargetsInFoldersWhoseNamesDifferOnlyInCase)
{
    AtomicFileStore store(root, *this);
    const std::vector<std::pair<std::string, std::string>> cases {
        { "Sub/a.json", "sub/b.json" },
        { "sub/b.json", "Sub/a.json" },
        { "top/Sub/a.json", "top/sub/deeper/b.json" },
        { "Top/sub/a.json", "top/other/b.json" }
    };
    for (const std::pair<std::string, std::string>& keys : cases) {
        SCOPED_TRACE(keys.first + " and " + keys.second);
        const GuardResult batch = store.begin_write();
        ASSERT_TRUE(batch);
        TransactionGuard& guard = **batch.value();
        ASSERT_TRUE(store.stage(guard, keys.first, "data", NEW_WITH_PARENTS));
        const StoreStatus rejected = store.stage(guard, keys.second, "data", NEW_WITH_PARENTS);
        ASSERT_FALSE(rejected);
        EXPECT_EQ(*rejected.error(), StoreError::CONFLICT);
        EXPECT_FALSE(guard.commit());
        EXPECT_FALSE(present(keys.first));
        EXPECT_FALSE(present(keys.second));
    }

    const GuardResult same_folder = store.begin_write();
    ASSERT_TRUE(same_folder);
    TransactionGuard& guard = **same_folder.value();
    ASSERT_TRUE(store.stage(guard, "Sub/a.json", "data", NEW_WITH_PARENTS));
    ASSERT_TRUE(store.stage(guard, "Sub/deeper/b.json", "data", NEW_WITH_PARENTS));
    ASSERT_TRUE(store.stage(guard, "Sub/c.json", "data", NEW_WITH_PARENTS));
    ASSERT_TRUE(guard.commit());
    EXPECT_EQ(bytes("Sub/c.json"), "data");
}

TEST_F(StorageFs, RejectsDuplicateTargetsAndCrossStoreTransactionsBeforePublishing)
{
    AtomicFileStore store(root, *this);
    AtomicFileStore other(root, *this);
    const GuardResult batch = store.begin_write();
    ASSERT_TRUE(batch);
    TransactionGuard& guard = **batch.value();
    ASSERT_TRUE(store.stage(guard, "record", "first"));
    EXPECT_FALSE(store.stage(guard, "record", "duplicate"));
    EXPECT_NE(diagnostic.find("stage item=2 cause=conflict"), std::string::npos);
    EXPECT_FALSE(guard.commit());
    EXPECT_FALSE(present("record"));
    const GuardResult foreign = store.begin_write();
    ASSERT_TRUE(foreign);
    TransactionGuard& second = **foreign.value();
    ASSERT_TRUE(store.stage(second, "valid", "value"));
    const StoreStatus rejected = other.stage(second, "foreign", "value");
    ASSERT_FALSE(rejected);
    EXPECT_EQ(*rejected.error(), StoreError::INVALID_ARGUMENT);
    const StoreStatus later = store.stage(second, "later", "value");
    ASSERT_FALSE(later);
    EXPECT_EQ(*later.error(), StoreError::ABORTED);
    const StoreStatus aborted = second.commit();
    ASSERT_FALSE(aborted);
    EXPECT_EQ(*aborted.error(), StoreError::ABORTED);
    const StoreStatus closed = second.commit();
    ASSERT_FALSE(closed);
    EXPECT_EQ(*closed.error(), StoreError::TRANSACTION_CLOSED);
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
    const GuardResult batch = store.begin_write();
    ASSERT_TRUE(batch);
    TransactionGuard& guard = **batch.value();
    ASSERT_TRUE(store.stage(guard, "first", "new"));
    ASSERT_TRUE(store.stage(guard, "second", "new"));
    const StoreStatus result = guard.commit();
    ASSERT_FALSE(result);
    EXPECT_EQ(*result.error(), StoreError::CONFLICT);
    EXPECT_EQ(bytes("first"), "old");
    EXPECT_FALSE(present(".rots-txn-first"));
    EXPECT_EQ(bytes(".rots-txn-second/old"), "untouched");
}

TEST_F(StorageFs, CreatesParentsAtCommitAndListsSortedRelativeKeys)
{
    AtomicFileStore store(root, *this);
    const StoreResult<std::vector<DirectoryEntry>> missing = store.list("accounts");
    ASSERT_FALSE(missing);
    EXPECT_EQ(*missing.error(), StoreError::NOT_FOUND);
    EXPECT_FALSE(store.replace("accounts/a/first", "one"));
    WriteOptions options;
    options.create_parents = true;
    const GuardResult batch = store.begin_write();
    ASSERT_TRUE(batch);
    TransactionGuard& guard = **batch.value();
    ASSERT_TRUE(store.stage(guard, "accounts/a/second", "two", options));
    ASSERT_TRUE(store.stage(guard, "accounts/a/first", "one", options));
    EXPECT_FALSE(present("accounts"));
    ASSERT_TRUE(guard.commit());
    const StoreResult<std::vector<DirectoryEntry>> folders = store.list("accounts");
    ASSERT_TRUE(folders);
    ASSERT_EQ(folders.value()->size(), 1u);
    EXPECT_TRUE(folders.value()->front().directory);
    EXPECT_EQ(folders.value()->front().key, disk::path("accounts/a"));
    const StoreResult<std::vector<DirectoryEntry>> entries = store.list("accounts/a");
    ASSERT_TRUE(entries);
    ASSERT_EQ(entries.value()->size(), 2u);
    EXPECT_FALSE(entries.value()->front().directory);
    EXPECT_EQ(entries.value()->front().key, disk::path("accounts/a/first"));
    EXPECT_EQ(entries.value()->back().key, disk::path("accounts/a/second"));
    EXPECT_FALSE(store.list("../"));
    EXPECT_FALSE(store.replace("accounts/a/first/child", "bad", options));
    EXPECT_EQ(bytes("accounts/a/first"), "one");
}

TEST_F(StorageFs, ArchivesAndErasesOnlyAtCommitAndRefusesToOverwriteAnArchive)
{
    AtomicFileStore store(root, *this);
    const std::string original("a\0b", 3);
    ASSERT_TRUE(store.replace("player", original));
    WriteOptions options;
    options.create_only = true;
    for (const bool commit : { false, true }) {
        SCOPED_TRACE(commit);
        const GuardResult batch = store.begin_write();
        ASSERT_TRUE(batch);
        TransactionGuard& guard = **batch.value();
        ASSERT_TRUE(store.stage(guard, "archive", original, options));
        ASSERT_TRUE(store.stage_erase(guard, "player"));
        EXPECT_EQ(bytes("player"), original);
        EXPECT_FALSE(present("archive"));
        if (commit) {
            ASSERT_TRUE(guard.commit());
        }
    }
    EXPECT_FALSE(present("player"));
    EXPECT_EQ(bytes("archive"), original);
    ASSERT_TRUE(store.replace("player", "next"));
    const GuardResult blocked = store.begin_write();
    ASSERT_TRUE(blocked);
    TransactionGuard& second = **blocked.value();
    ASSERT_TRUE(store.stage_erase(second, "player"));
    ASSERT_TRUE(store.stage(second, "archive", "next", options));
    const StoreStatus result = second.commit();
    ASSERT_FALSE(result);
    EXPECT_EQ(*result.error(), StoreError::ALREADY_EXISTS);
    EXPECT_EQ(bytes("archive"), original);
    EXPECT_EQ(bytes("player"), "next");
}

TEST_F(StorageFs, EraseRejectsMissingAndDuplicateTargetsWithoutPublishingOtherWrites)
{
    AtomicFileStore store(root, *this);
    for (const bool duplicate : { false, true }) {
        SCOPED_TRACE(duplicate);
        std::string_view target = "missing";
        StoreError expected = StoreError::NOT_FOUND;
        if (duplicate) {
            target = "other";
            expected = StoreError::ABORTED;
        }

        const GuardResult batch = store.begin_write();
        ASSERT_TRUE(batch);
        TransactionGuard& guard = **batch.value();
        ASSERT_TRUE(store.stage(guard, "other", "new"));
        const StoreStatus erased = store.stage_erase(guard, target);
        EXPECT_EQ(static_cast<bool>(erased), !duplicate);
        const StoreStatus result = guard.commit();
        ASSERT_FALSE(result);
        EXPECT_EQ(*result.error(), expected);
        EXPECT_FALSE(present("other"));
    }
}

TEST_F(StorageFs, ReleasesOnlyEmptyReservationsAfterRestartAndPreservesAmbiguousEvidence)
{
    std::error_code error;
    ASSERT_TRUE(disk::create_directory(root / ".rots-txn-first", error));
    ASSERT_TRUE(disk::create_directory(root / ".rots-txn-second", error));
    ASSERT_TRUE(disk::create_directory(root / ".rots-txn-third", error));
    std::ofstream(root / ".rots-txn-second/old") << "partial";
    std::ofstream(root / ".rots-txn-third/new") << "pending";
    std::ofstream(root / "third") << "published";
    AtomicFileStore restarted(root, *this);
    const StoreResult<std::vector<DirectoryEntry>> visible = restarted.list();
    ASSERT_TRUE(visible);
    ASSERT_EQ(visible.value()->size(), 1u);
    EXPECT_EQ(visible.value()->front().key, "third");
    const StoreResult<std::vector<Reservation>> report = restarted.inspect_recovery();
    ASSERT_TRUE(report);
    ASSERT_EQ(report.value()->size(), 3u);
    EXPECT_EQ(report.value()->front().key, "first");
    EXPECT_TRUE(report.value()->front().empty);
    EXPECT_TRUE(report.value()->at(1).backup);
    EXPECT_FALSE(report.value()->at(1).target);
    EXPECT_TRUE(report.value()->back().replacement);
    EXPECT_TRUE(report.value()->back().target);
    EXPECT_FALSE(restarted.replace("first", "blocked"));
    ASSERT_TRUE(restarted.release_empty_reservation("first"));
    ASSERT_TRUE(restarted.replace("first", "retried"));
    EXPECT_FALSE(restarted.release_empty_reservation("second"));
    EXPECT_FALSE(restarted.release_empty_reservation("third"));
    EXPECT_FALSE(restarted.release_empty_reservation("../outside"));
    EXPECT_EQ(bytes(".rots-txn-second/old"), "partial");
    EXPECT_EQ(bytes(".rots-txn-third/new"), "pending");
    EXPECT_EQ(bytes("third"), "published");
    EXPECT_FALSE(present("second"));
}

TEST_F(StorageFs, NeverCreatesParentsOverAnInterruptedErase)
{
    std::error_code error;
    ASSERT_TRUE(disk::create_directory(root / ".rots-txn-player", error));
    std::ofstream(root / ".rots-txn-player/old") << "only copy";
    AtomicFileStore store(root, *this);
    WriteOptions options;
    options.create_parents = true;
    const StoreStatus result = store.replace("player/child", "data", options);
    ASSERT_FALSE(result);
    EXPECT_EQ(*result.error(), StoreError::CONFLICT);
    EXPECT_FALSE(present("player"));
    EXPECT_EQ(bytes(".rots-txn-player/old"), "only copy");
    const StoreResult<std::vector<Reservation>> report = store.inspect_recovery();
    ASSERT_TRUE(report);
    ASSERT_EQ(report.value()->size(), 1u);
    EXPECT_TRUE(report.value()->front().backup);
}

TEST_F(StorageFs, NeverReleasesUnexpectedOrChangedRecoveryContents)
{
    AtomicFileStore store(root, *this);
    std::error_code error;
    ASSERT_TRUE(disk::create_directory(root / ".rots-txn-earlier", error));
    ASSERT_TRUE(disk::create_directory(root / ".rots-txn-record", error));
    ASSERT_TRUE(store.inspect_recovery());
    std::ofstream(root / ".rots-txn-record/extra") << "keep";
    const StoreResult<std::vector<Reservation>> unexpected = store.inspect_recovery();
    ASSERT_FALSE(unexpected);
    EXPECT_EQ(*unexpected.error(), StoreError::RECOVERY_REQUIRED);
    EXPECT_EQ(unexpected.value(), nullptr);
    EXPECT_FALSE(store.release_empty_reservation("record"));
    EXPECT_EQ(bytes(".rots-txn-record/extra"), "keep");
    std::ofstream(root / ".rots-txn-other") << "foreign";
    EXPECT_FALSE(store.release_empty_reservation("other"));
    EXPECT_EQ(bytes(".rots-txn-other"), "foreign");
}

TEST_F(StorageFs, ReportsNestedReservationsWithoutChoosingWhichVersionToRestore)
{
    std::error_code error;
    ASSERT_TRUE(disk::create_directories(root / "bucket/.rots-txn-record", error));
    std::ofstream(root / "bucket/record") << "current";
    std::ofstream(root / "bucket/.rots-txn-record/old") << "previous";
    std::ofstream(root / "bucket/.rots-txn-record/new") << "pending";
    AtomicFileStore store(root, *this);
    const StoreResult<std::vector<Reservation>> report = store.inspect_recovery("bucket");
    ASSERT_TRUE(report);
    ASSERT_EQ(report.value()->size(), 1u);
    const Reservation& state = report.value()->front();
    EXPECT_EQ(state.key, disk::path("bucket/record"));
    EXPECT_FALSE(state.empty);
    EXPECT_TRUE(state.target);
    EXPECT_TRUE(state.backup);
    EXPECT_TRUE(state.replacement);
    EXPECT_FALSE(store.release_empty_reservation(state.key));
    EXPECT_EQ(bytes("bucket/record"), "current");
    EXPECT_EQ(bytes("bucket/.rots-txn-record/old"), "previous");
    EXPECT_EQ(bytes("bucket/.rots-txn-record/new"), "pending");
}

TEST_F(StorageFs, ReadsOnlyTheOwningOpenBatchAndHonorsPendingErases)
{
    AtomicFileStore store(root, *this);
    const AtomicFileStore separate(root, *this);
    ASSERT_TRUE(store.replace("current", "old"));
    const GuardResult guard = store.begin_write();
    ASSERT_TRUE(guard);
    TransactionGuard& batch = **guard.value();
    ASSERT_TRUE(store.stage(batch, "pending", "new"));
    const StoreResult<std::string> pending = store.read_for_update(batch, "pending");
    ASSERT_TRUE(pending);
    EXPECT_EQ(*pending.value(), "new");
    EXPECT_FALSE(store.read("pending"));
    EXPECT_FALSE(separate.read_for_update(batch, "pending"));
    const StoreResult<std::string> current = store.read_for_update(batch, "current");
    ASSERT_TRUE(current);
    EXPECT_EQ(*current.value(), "old");
    ASSERT_TRUE(store.stage_erase(batch, "current"));
    const StoreResult<std::string> erased = store.read_for_update(batch, "current");
    ASSERT_FALSE(erased);
    EXPECT_EQ(*erased.error(), StoreError::NOT_FOUND);
    batch.abort();
    EXPECT_FALSE(store.read_for_update(batch, "pending"));
    EXPECT_FALSE(batch.commit());
    EXPECT_FALSE(store.read_for_update(batch, "current"));
    EXPECT_EQ(bytes("current"), "old");
    EXPECT_FALSE(present("pending"));
}

TEST_F(StorageFs, LogsOperationAndBatchPositionWithoutPathsOrPayloads)
{
    AtomicFileStore store(root, *this);
    EXPECT_FALSE(store.replace("private@example.invalid/data", "sensitive"));
    EXPECT_NE(diagnostic.find("parent"), std::string::npos);
    EXPECT_NE(diagnostic.find("item=1"), std::string::npos);
    EXPECT_NE(diagnostic.find("not_found"), std::string::npos);
    std::error_code error;
    ASSERT_TRUE(disk::create_directory(root / ".rots-txn-private@example.invalid", error));
    EXPECT_FALSE(store.replace("private@example.invalid", "sensitive"));
    EXPECT_NE(diagnostic.find("reserve"), std::string::npos);
    EXPECT_NE(diagnostic.find("conflict"), std::string::npos);
    EXPECT_EQ(diagnostic.find("private"), std::string::npos);
    EXPECT_EQ(diagnostic.find("sensitive"), std::string::npos);
}

TEST_F(StorageFs, PreservesExistingModesOnlyWhenRequestedAndSupportsGroupAccess)
{
    using Mode = disk::perms;
    const Mode owner = Mode::owner_read | Mode::owner_write;
    const Mode shared = owner | Mode::group_read | Mode::group_write;
    AtomicFileStore store(root, *this);
    std::error_code error;
    ASSERT_TRUE(store.replace("world", "created", { FileAccess::PRESERVE }));
    if constexpr (disk::path::preferred_separator == '/') {
        EXPECT_EQ(disk::status(root / "world", error).permissions(), owner);
        ASSERT_FALSE(error);
    }
    ASSERT_TRUE(store.replace("world", "group", { FileAccess::GROUP_READ_WRITE }));
    EXPECT_EQ(bytes("world"), "group");
    if constexpr (disk::path::preferred_separator == '/') {
        EXPECT_EQ(disk::status(root / "world", error).permissions(), shared);
        ASSERT_FALSE(error);
        disk::permissions(root / "world", shared | Mode::others_read, error);
        ASSERT_FALSE(error);
    }
    ASSERT_TRUE(store.replace("world", "preserved", { FileAccess::PRESERVE }));
    EXPECT_EQ(bytes("world"), "preserved");
    if constexpr (disk::path::preferred_separator == '/') {
        EXPECT_EQ(disk::status(root / "world", error).permissions(), shared | Mode::others_read);
        ASSERT_FALSE(error);
    }
    ASSERT_TRUE(store.replace("world", "private"));
    EXPECT_EQ(bytes("world"), "private");
    if constexpr (disk::path::preferred_separator == '/') {
        EXPECT_EQ(disk::status(root / "world", error).permissions(), owner);
        ASSERT_FALSE(error);
    }
}

// Real file operations, except that publishing "third" always fails. Each flag adds one more
// failure.
class FailingFiles final : public rots::storage_fs::detail::FileOperations {
public:
    std::error_code rename(
        const disk::path& from, const disk::path& destination) const noexcept override
    {
        if (destination.filename() == "third"
            || (fail_erase && destination.filename() == "old")
            || (fail_restore && from.filename() == "old")) {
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

    bool fail_erase = false; // Refuse the move from an original into its reservation.
    bool fail_restore = false; // Refuse to move a backup, the entry named "old", to its target.
    bool fail_remove = false; // Refuse to remove the entry "second", a file or a created parent.
    bool fail_cleanup = false; // Refuse to remove a backup, the entry named "old".
};

TEST_F(StorageFs, KeepsInheritedGroupSelectionOnPrivateDirectoriesWhereSupported)
{
    if constexpr (disk::path::preferred_separator == '/') {
        using Mode = disk::perms;
        std::error_code error;
        disk::permissions(root, Mode::owner_all | Mode::set_gid, error);
        if (error || !disk::create_directory(root / "probe", error)) {
            GTEST_SKIP() << "Cannot set up group inheritance";
        }
        const disk::file_status probe_status = disk::status(root / "probe", error);
        const Mode inherited = probe_status.permissions() & Mode::set_gid;
        ASSERT_FALSE(error);
        if (inherited == Mode::none) {
            GTEST_SKIP() << "Filesystem does not propagate setgid";
        }
        WriteOptions options;
        options.create_parents = true;
        AtomicFileStore store(root, *this);
        ASSERT_TRUE(store.replace("bucket/world", "first", options));
        FailingFiles operations;
        operations.fail_cleanup = true;
        const StoreStatus result = rots::storage_fs::detail::commit_files(root,
            { { "bucket/world", "second" } }, operations);
        ASSERT_FALSE(result);
        EXPECT_EQ(*result.error(), StoreError::COMMITTED_CLEANUP_FAILED);
        for (const char* name : { "bucket", "bucket/.rots-txn-world" }) {
            SCOPED_TRACE(name);
            const Mode mode = disk::status(root / name, error).permissions();
            ASSERT_FALSE(error);
            EXPECT_EQ(mode & Mode::set_gid, Mode::set_gid);
            EXPECT_EQ(mode & (Mode::group_all | Mode::others_all), Mode::none);
        }
    }
}

TEST_F(StorageFs, RestoresErasedFileAndRemovesOnlyNewParentsWhenLaterPublicationFails)
{
    using namespace rots::storage_fs::detail;
    std::error_code error;
    ASSERT_TRUE(disk::create_directory(root / "existing", error));
    std::ofstream(root / "existing/other") << "unrelated";
    std::ofstream(root / "original") << "source";
    const disk::perms access = disk::status(root / "original", error).permissions();
    ASSERT_FALSE(error);
    WriteOptions archive;
    archive.create_only = true;
    archive.create_parents = true;
    const std::vector<Replacement> changes {
        { "existing/archives/bucket/saved", "source", archive },
        { "original", std::nullopt }, { "third", "blocked" }
    };
    const FailingFiles operations;
    const StoreStatus result = commit_files(root, changes, operations, this);
    ASSERT_FALSE(result);
    EXPECT_EQ(*result.error(), StoreError::IO_FAILURE);
    EXPECT_EQ(bytes("original"), "source");
    EXPECT_EQ(disk::status(root / "original", error).permissions(), access);
    EXPECT_FALSE(error);
    EXPECT_FALSE(present("existing/archives"));
    EXPECT_EQ(bytes("existing/other"), "unrelated");
    EXPECT_NE(diagnostic.find("publish item=3"), std::string::npos);
    const std::string code = std::to_string(std::make_error_code(std::errc::io_error).value());
    EXPECT_NE(diagnostic.find("code=" + code), std::string::npos);
    EXPECT_EQ(diagnostic.find("original"), std::string::npos);
}

TEST_F(StorageFs, RemovesAnAlreadyPublishedArchiveWhenEraseFailsAndAllowsRetry)
{
    using namespace rots::storage_fs::detail;
    std::ofstream(root / "player") << "source";
    WriteOptions archive;
    archive.create_only = true;
    const std::vector<Replacement> changes {
        { "archive", "source", archive }, { "player", std::nullopt }
    };
    FailingFiles operations;
    operations.fail_erase = true;
    const StoreStatus result = commit_files(root, changes, operations, this);
    ASSERT_FALSE(result);
    EXPECT_EQ(*result.error(), StoreError::IO_FAILURE);
    EXPECT_NE(diagnostic.find("erase item=2"), std::string::npos);
    EXPECT_EQ(bytes("player"), "source");
    EXPECT_FALSE(present("archive"));
    EXPECT_FALSE(present(".rots-txn-archive"));
    EXPECT_FALSE(present(".rots-txn-player"));
    ASSERT_TRUE(commit_files(root, changes, { }));
    EXPECT_FALSE(present("player"));
    EXPECT_EQ(bytes("archive"), "source");
}

TEST_F(StorageFs, KeepsTheOnlyCopyWhenRestoringAnEraseFails)
{
    std::ofstream(root / "original") << "recover me";
    FailingFiles operations;
    operations.fail_restore = true;
    const StoreStatus result = rots::storage_fs::detail::commit_files(root,
        { { "original", std::nullopt }, { "third", "blocked" } }, operations, this);
    ASSERT_FALSE(result);
    EXPECT_EQ(*result.error(), StoreError::RECOVERY_REQUIRED);
    EXPECT_NE(diagnostic.find("rollback item=1"), std::string::npos);
    EXPECT_FALSE(present("original"));
    EXPECT_EQ(bytes(".rots-txn-original/old"), "recover me");
    AtomicFileStore restarted(root, *this);
    const StoreResult<std::vector<Reservation>> report = restarted.inspect_recovery();
    ASSERT_TRUE(report);
    ASSERT_EQ(report.value()->size(), 1u);
    EXPECT_TRUE(report.value()->front().backup);
    EXPECT_FALSE(report.value()->front().target);
    EXPECT_FALSE(restarted.release_empty_reservation("original"));
    EXPECT_FALSE(restarted.replace("original", "retry"));
    EXPECT_EQ(bytes(".rots-txn-original/old"), "recover me");
}

TEST_F(StorageFs, ReportsTheWriteThatLeftAnEmptyParentAfterRollback)
{
    IssueTrace trace;
    WriteOptions options;
    options.create_parents = true;
    FailingFiles operations;
    operations.fail_remove = true;
    const StoreStatus result = rots::storage_fs::detail::commit_files(root,
        { { "second/record", "data", options }, { "third", "blocked" } }, operations, this, &trace);
    ASSERT_EQ(trace.count, 2u);
    EXPECT_EQ(trace.events[0].action, "publish");
    EXPECT_EQ(trace.events[0].item, 2u);
    EXPECT_EQ(trace.events[1].scope, FileScope::BATCH);
    EXPECT_EQ(trace.events[1].action, "remove_parent");
    EXPECT_EQ(trace.events[1].item, 1u);
    ASSERT_FALSE(result);
    EXPECT_EQ(*result.error(), StoreError::CLEANUP_FAILED);
    EXPECT_FALSE(published(result));
    std::error_code error;
    EXPECT_TRUE(disk::is_empty(root / "second", error));
    ASSERT_FALSE(error);
    const std::string code = std::to_string(std::make_error_code(std::errc::io_error).value());
    EXPECT_NE(diagnostic.find("remove_parent item=1 cause=cleanup_failed code=" + code),
        std::string::npos);
}

TEST_F(StorageFs, RemovesCreatedParentsAfterAReservationConflict)
{
    std::error_code error;
    ASSERT_TRUE(disk::create_directory(root / ".rots-txn-blocked", error));
    WriteOptions options;
    options.create_parents = true;
    AtomicFileStore store(root, *this);
    const GuardResult batch = store.begin_write();
    ASSERT_TRUE(batch);
    TransactionGuard& guard = **batch.value();
    ASSERT_TRUE(store.stage(guard, "new/bucket/account", "unpublished", options));
    ASSERT_TRUE(store.stage(guard, "blocked", "conflict"));
    const StoreStatus result = guard.commit();
    ASSERT_FALSE(result);
    EXPECT_EQ(*result.error(), StoreError::CONFLICT);
    EXPECT_FALSE(present("new"));
    EXPECT_TRUE(present(".rots-txn-blocked"));
}

// Commits a replacement of "original" and a new file "fresh/first", then a write to second_key that
// must fail while it is prepared, and expects the tree to end as it began.
void expect_second_write_undone(AtomicFileStore& store, IssueTrace& trace, const disk::path& root,
    const disk::path& second_key, std::string_view failed_action)
{
    const auto list_tree = [&root]() -> std::vector<disk::path> {
        std::vector<disk::path> entries;
        std::error_code error;
        disk::recursive_directory_iterator entry(root, error);
        for (; !error && entry != disk::recursive_directory_iterator(); entry.increment(error)) {
            entries.push_back(entry->path().lexically_relative(root));
        }
        EXPECT_FALSE(error) << error.message();
        std::sort(entries.begin(), entries.end());
        return entries;
    };
    ASSERT_TRUE(store.replace("original", "one"));
    const std::vector<disk::path> before = list_tree();
    trace.count = 0;
    const GuardResult batch = store.begin_write();
    ASSERT_TRUE(batch);
    TransactionGuard& guard = **batch.value();
    ASSERT_TRUE(store.stage(guard, "original", "replacement"));
    ASSERT_TRUE(store.stage(guard, "fresh/first", "created", NEW_WITH_PARENTS));
    ASSERT_TRUE(store.stage(guard, second_key, "replacement"));
    const StoreStatus result = guard.commit();
    ASSERT_FALSE(result);
    EXPECT_FALSE(published(result));
    ASSERT_GE(trace.count, 1u);
    EXPECT_EQ(trace.events[0].action, failed_action);
    EXPECT_EQ(trace.events[0].item, 3u);
    EXPECT_EQ(trace.events[0].reason, StoreError::IO_FAILURE);
    EXPECT_EQ(list_tree(), before);
    const StoreResult<std::string> original = store.read("original");
    ASSERT_TRUE(original);
    EXPECT_EQ(*original.value(), "one");
}

TEST_F(StorageFs, UndoesTheBatchWhenALaterOriginalCannotBeBackedUp)
{
    IssueTrace trace;
    AtomicFileStore store(root, *this, &trace);
    ASSERT_TRUE(store.replace("secret", "two"));
    std::error_code error;
    disk::permissions(root / "secret", disk::perms::none, error);
    ASSERT_FALSE(error) << error.message();
    if (std::ifstream(root / "secret")) {
        disk::permissions(root / "secret", disk::perms::owner_all, error);
        GTEST_SKIP() << "This user or system ignores file permissions";
    }

    expect_second_write_undone(store, trace, root, "secret", "backup");
    disk::permissions(root / "secret", disk::perms::owner_all, error);
    ASSERT_FALSE(error) << error.message();
    EXPECT_EQ(bytes("secret"), "two");
}

TEST_F(StorageFs, UndoesTheBatchWhenALaterFolderIsReadOnly)
{
    IssueTrace trace;
    AtomicFileStore store(root, *this, &trace);
    ASSERT_TRUE(store.replace("closed/file", "two", NEW_WITH_PARENTS));
    std::error_code error;
    const disk::perms read_only = disk::perms::owner_read | disk::perms::owner_exec;
    disk::permissions(root / "closed", read_only, error);
    ASSERT_FALSE(error) << error.message();
    const bool enforced = !std::ofstream(root / "closed/probe");
    if (enforced) {
        expect_second_write_undone(store, trace, root, "closed/file", "reserve");
    }
    disk::permissions(root / "closed", disk::perms::owner_all, error);
    ASSERT_FALSE(error) << error.message();
    if (!enforced) {
        GTEST_SKIP() << "This user or system ignores directory permissions";
    }
    EXPECT_EQ(bytes("closed/file"), "two");
}

// Returns a key whose reservation folder can be created although its path leaves no room for a file
// inside, or an empty path when the system sets no such limit. This makes preparing a file fail
// after its folder was made, without filling a disk.
disk::path find_key_too_long_to_write(const disk::path& root)
{
    constexpr std::size_t FOLDER_LENGTH = 50;
    constexpr int MOST_FOLDERS = 200;
    std::error_code error;
    disk::path parent;
    int depth = 0;
    while (depth < MOST_FOLDERS
        && disk::create_directory(root / parent / std::string(FOLDER_LENGTH, 'd'), error)) {
        parent /= std::string(FOLDER_LENGTH, 'd');
        ++depth;
    }
    if (!error || depth < 2) {
        return { };
    }

    // One level up, there is room for the reservation's longer name.
    parent = parent.parent_path();
    for (std::size_t length = 1; length <= 3 * FOLDER_LENGTH; ++length) {
        const std::string leaf(length, 'f');
        const disk::path scratch = root / parent / (".rots-txn-" + leaf);
        if (!disk::create_directory(scratch, error)) {
            return { };
        }

        const bool writable = static_cast<bool>(std::ofstream(scratch / "new"));
        disk::remove(scratch / "new", error);
        disk::remove(scratch, error);
        if (!writable) {
            return parent / leaf;
        }
    }
    return { };
}

TEST_F(StorageFs, UndoesTheBatchWhenALaterFileCannotBeWritten)
{
    const disk::path unwritable = find_key_too_long_to_write(root);
    if (unwritable.empty()) {
        GTEST_SKIP() << "This system has no path length at which only the file fails";
    }

    IssueTrace trace;
    AtomicFileStore store(root, *this, &trace);
    expect_second_write_undone(store, trace, root, unwritable, "write");
}

TEST_F(StorageFs, ThirdPublicationFailureRestoresOriginalsRemovesCreatedFilesAndAllowsRetry)
{
    AtomicFileStore store(root, *this);
    ASSERT_TRUE(store.replace("first", "one"));
    ASSERT_TRUE(store.replace("third", "three"));
    ASSERT_TRUE(store.replace("unrelated", "preserved"));
    const std::vector<rots::storage_fs::detail::Replacement> changes {
        { "first", "replacement" }, { "second", "created" }, { "third", "replacement" }
    };
    const FailingFiles operations;
    const StoreStatus result = rots::storage_fs::detail::commit_files(root, changes, operations);
    ASSERT_FALSE(result);
    EXPECT_EQ(*result.error(), StoreError::IO_FAILURE);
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
    const StoreStatus result = rots::storage_fs::detail::commit_files(root,
        { { "first", "new" }, { "third", "fail" } }, operations);
    ASSERT_FALSE(result);
    EXPECT_EQ(*result.error(), StoreError::RECOVERY_REQUIRED);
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
        const StoreStatus result = rots::storage_fs::detail::commit_files(root,
            { { "first", "new" }, { "third", "fail" } }, operations);
        ASSERT_FALSE(result);
        ASSERT_EQ(*result.error(), StoreError::RECOVERY_REQUIRED);
        const disk::perms exposed = disk::perms::group_all | disk::perms::others_all;
        const std::vector<disk::path> paths { "first", ".rots-txn-first", ".rots-txn-first/old" };
        for (const disk::path& path : paths) {
            std::error_code error;
            const disk::file_status status = disk::status(root / path, error);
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
    const StoreStatus result = rots::storage_fs::detail::commit_files(root,
        { { "first", "new" }, { "second", "created" }, { "third", "fail" } }, operations);
    ASSERT_FALSE(result);
    EXPECT_FALSE(published(result));
    EXPECT_EQ(*result.error(), StoreError::RECOVERY_REQUIRED);
    EXPECT_EQ(bytes("first"), "original");
    EXPECT_EQ(bytes("second"), "created");
    EXPECT_FALSE(present("third"));
}

TEST_F(StorageFs, PreservesThePrimaryFailureAndBothRollbackFailuresInReverseOrder)
{
    IssueTrace trace;
    std::ofstream(root / "first") << "original";
    FailingFiles operations;
    operations.fail_remove = true;
    operations.fail_restore = true;
    const StoreStatus result = rots::storage_fs::detail::commit_files(root,
        { { "first", "new" }, { "second", "created" }, { "third", "fail" } },
        operations, nullptr, &trace);
    ASSERT_FALSE(result);
    EXPECT_EQ(*result.error(), StoreError::RECOVERY_REQUIRED);
    ASSERT_EQ(trace.count, 3u);
    EXPECT_EQ(trace.events[0].action, "publish");
    EXPECT_EQ(trace.events[0].reason, StoreError::IO_FAILURE);
    const std::error_code error = std::make_error_code(std::errc::io_error);
    for (std::size_t index = 0; index < trace.count; ++index) {
        const FileIssue& issue = trace.events[index];
        EXPECT_EQ(issue.scope, FileScope::BATCH);
        EXPECT_EQ(issue.item, 3u - index);
        EXPECT_EQ(issue.platform_error, error.value());
        if (index > 0) {
            EXPECT_EQ(issue.action, "rollback");
            EXPECT_EQ(issue.reason, StoreError::RECOVERY_REQUIRED);
        }
    }
    EXPECT_EQ(bytes(".rots-txn-first/old"), "original");
    EXPECT_EQ(bytes("first"), "new");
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
    const StoreStatus result = rots::storage_fs::detail::commit_files(root,
        { { "first", "new" }, { "second", "blocked" } }, operations);
    ASSERT_FALSE(result);
    EXPECT_FALSE(published(result));
    EXPECT_EQ(*result.error(), StoreError::CLEANUP_FAILED);
    EXPECT_EQ(bytes("first"), "original");
    EXPECT_EQ(bytes(".rots-txn-first/old"), "original");
    EXPECT_FALSE(present("second"));
}

TEST_F(StorageFs, ReportsCleanupFailureSeparatelyAfterSuccessfulPublication)
{
    IssueTrace trace;
    std::ofstream(root / "first") << "original";
    FailingFiles operations;
    operations.fail_cleanup = true;
    const StoreStatus result = rots::storage_fs::detail::commit_files(root,
        { { "first", "new" } }, operations, nullptr, &trace);
    ASSERT_GE(trace.count, 1u);
    EXPECT_EQ(trace.events[0].action, "cleanup");
    EXPECT_EQ(trace.events[0].scope, FileScope::BATCH);
    EXPECT_EQ(trace.events[0].item, 1u);
    EXPECT_EQ(trace.events[0].reason, StoreError::CLEANUP_FAILED);
    ASSERT_FALSE(result);
    EXPECT_TRUE(published(result));
    EXPECT_EQ(*result.error(), StoreError::COMMITTED_CLEANUP_FAILED);
    EXPECT_EQ(bytes("first"), "new");
    EXPECT_EQ(bytes(".rots-txn-first/old"), "original");
}
} // namespace
