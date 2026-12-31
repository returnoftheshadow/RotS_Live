#include "operational_files.h"
#include "rots/storage_fs/pkill_files.h"
#include <optional>

namespace {
using namespace rots::storage_fs;
using namespace rots::storage_ports;
using rots::domain_ids::PersistentId;
using PkillFilesTest = testing_support::ScratchTree;
using GuardResult = StoreResult<std::unique_ptr<TransactionGuard>>;

constexpr std::size_t MAX_BYTES = 1024;

TEST_F(PkillFilesTest, EnforcesCommittedReadsAndTheCallerOwnedTransaction)
{
    testing_support::check_collection<PkillFiles>(
        root, *this, "pklist.json", &PkillStore::load_kills, &PkillStore::save_kills);
}

TEST_F(PkillFilesTest, RetainsExpiredAndDuplicateRowsAndRejectsAnInvalidLastRow)
{
    {
        AtomicFileStore files(root, *this);
        PkillFiles adapter(files, MAX_BYTES, { });
        PkillStore& port = adapter;
        ASSERT_TRUE(files.replace("pklist.json", R"({"schema_version":1,"entries":[]})"));
        const GuardResult started = files.begin_write();
        ASSERT_TRUE(started);
        PkillStore::Records records;
        const rots::persistence_dto::PkillRecord old {
            PersistentId { 7u }, PersistentId { 8u }, -1, 0, 1, 3, -2
        };
        records.entries = { { PersistentId { 1u }, PersistentId { 2u }, 11, 4, 5, 9, -6 }, old, old };
        ASSERT_TRUE(port.save_kills(**started.value(), records));
        records.entries.clear();
        const StoreResult<PkillStore::Records> pending = port.load_kills();
        ASSERT_TRUE(pending);
        EXPECT_TRUE(pending.value()->entries.empty());
        ASSERT_TRUE((*started.value())->commit());
    }
    constexpr std::string_view EXPECTED = R"({"schema_version":1,"entries":[)"
                                          R"({"killer":7,"victim":8,"occurred_at":-1,"killer_level":0,"victim_level":1,"killer_points":3,"victim_points":-2},)"
                                          R"({"killer":7,"victim":8,"occurred_at":-1,"killer_level":0,"victim_level":1,"killer_points":3,"victim_points":-2},)"
                                          R"({"killer":1,"victim":2,"occurred_at":11,"killer_level":4,"victim_level":5,"killer_points":9,"victim_points":-6}]})";
    EXPECT_EQ(bytes("pklist.json"), EXPECTED);

    AtomicFileStore reopened(root, *this);
    PkillFiles adapter(reopened, MAX_BYTES, { });
    PkillStore& port = adapter;
    const StoreResult<PkillStore::Records> saved = port.load_kills();
    ASSERT_TRUE(saved);
    ASSERT_EQ(saved.value()->entries.size(), 3u);
    EXPECT_EQ(saved.value()->entries[0].occurred_at, -1);
    EXPECT_EQ(saved.value()->entries[1].occurred_at, -1);
    EXPECT_EQ(saved.value()->entries[2].occurred_at, 11);
    const GuardResult attempt = reopened.begin_write();
    ASSERT_TRUE(attempt);
    PkillStore::Records invalid = *saved.value();
    invalid.entries.back().victim = PersistentId { 0u };
    const StoreStatus failed = port.save_kills(**attempt.value(), invalid);
    ASSERT_FALSE(failed);
    EXPECT_EQ(*failed.error(), StoreError::INVALID_ARGUMENT);
    const StoreStatus result = (*attempt.value())->commit();
    ASSERT_FALSE(result);
    EXPECT_EQ(*result.error(), StoreError::ABORTED);
    EXPECT_EQ(bytes("pklist.json"), EXPECTED);
}

TEST_F(PkillFilesTest, SavesAndReloadsKillsWithoutAKillerOrAVictim)
{
    AtomicFileStore files(root, *this);
    PkillFiles adapter(files, MAX_BYTES, { });
    PkillStore& port = adapter;
    const GuardResult started = files.begin_write();
    ASSERT_TRUE(started);
    PkillStore::Records records;
    records.entries = { { std::nullopt, PersistentId { 8u }, 5, 12, 30, 480, -480 },
        { PersistentId { 7u }, std::nullopt, 6, 12, 30, 480, -480 } };
    ASSERT_TRUE(port.save_kills(**started.value(), records));
    ASSERT_TRUE((*started.value())->commit());
    EXPECT_EQ(bytes("pklist.json"), R"({"schema_version":1,"entries":[)"
                                    R"({"victim":8,"occurred_at":5,"killer_level":12,"victim_level":30,"killer_points":480,"victim_points":-480},)"
                                    R"({"killer":7,"occurred_at":6,"killer_level":12,"victim_level":30,"killer_points":480,"victim_points":-480}]})");
    const StoreResult<PkillStore::Records> loaded = port.load_kills();
    ASSERT_TRUE(loaded);
    ASSERT_EQ(loaded.value()->entries.size(), 2u);
    const rots::persistence_dto::PkillRecord& kill = loaded.value()->entries.front();
    EXPECT_FALSE(kill.killer);
    EXPECT_EQ(kill.victim, PersistentId { 8u });
    EXPECT_EQ(kill.killer_points, 480);
    EXPECT_EQ(kill.victim_points, -480);
    const rots::persistence_dto::PkillRecord& lost_victim = loaded.value()->entries.back();
    EXPECT_EQ(lost_victim.killer, PersistentId { 7u });
    EXPECT_FALSE(lost_victim.victim);
}
} // namespace
