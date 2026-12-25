#include "operational_files.h"
#include "rots/storage_fs/ban_files.h"

namespace {
using namespace rots::storage_fs;
using namespace rots::storage_ports;
using BanFilesTest = testing_support::ScratchTree;
using GuardResult = StoreResult<std::unique_ptr<TransactionGuard>>;

constexpr std::size_t MAX_BYTES = 1024;

TEST_F(BanFilesTest, EnforcesCommittedReadsAndTheCallerOwnedTransaction)
{
    testing_support::check_collection<BanFiles>(
        root, *this, "badsites.json", &BanStore::load_bans, &BanStore::save_bans);
}

TEST_F(BanFilesTest, SavesOwnedRestrictionsAndAbortsTheEntireBatchOnAnInvalidReplacement)
{
    {
        AtomicFileStore files(root, *this);
        BanFiles adapter(files, MAX_BYTES, { });
        BanStore& port = adapter;
        const GuardResult started = files.begin_write();
        ASSERT_TRUE(started);
        BanStore::Records restrictions;
        restrictions.entries = { { "A", "X", 2, 11 }, { "z", "Y", 3, 7 }, { "B", "Z", 1, 7 } };
        ASSERT_TRUE(port.save_bans(**started.value(), restrictions));
        restrictions.entries.clear();
        ASSERT_TRUE((*started.value())->commit());
    }
    constexpr std::string_view EXPECTED = R"({"schema_version":1,"entries":[)"
                                          R"({"site_hex":"7a","actor_hex":"59","level":3,"created_at":7},)"
                                          R"({"site_hex":"42","actor_hex":"5a","level":1,"created_at":7},)"
                                          R"({"site_hex":"41","actor_hex":"58","level":2,"created_at":11}]})";
    EXPECT_EQ(bytes("badsites.json"), EXPECTED);

    AtomicFileStore reopened(root, *this);
    BanFiles adapter(reopened, MAX_BYTES, { });
    BanStore& port = adapter;
    const StoreResult<BanStore::Records> saved = port.load_bans();
    ASSERT_TRUE(saved);
    ASSERT_EQ(saved.value()->entries.size(), 3u);
    EXPECT_EQ(saved.value()->entries[0].site, "z");
    EXPECT_EQ(saved.value()->entries[1].site, "B");
    EXPECT_EQ(saved.value()->entries[2].site, "A");
    ASSERT_TRUE(reopened.replace("other", "unchanged"));
    const GuardResult attempt = reopened.begin_write();
    ASSERT_TRUE(attempt);
    TransactionGuard& batch = **attempt.value();
    ASSERT_TRUE(reopened.stage(batch, "other", "replacement"));
    BanStore::Records weaker = *saved.value();
    weaker.entries[0].level = 1;
    weaker.entries.back().actor.clear();
    const StoreStatus failed = port.save_bans(batch, weaker);
    ASSERT_FALSE(failed);
    EXPECT_EQ(*failed.error(), StoreError::INVALID_ARGUMENT);
    const StoreStatus result = batch.commit();
    ASSERT_FALSE(result);
    EXPECT_EQ(*result.error(), StoreError::ABORTED);
    EXPECT_EQ(bytes("other"), "unchanged");
    EXPECT_EQ(bytes("badsites.json"), EXPECTED);

    const GuardResult clear = reopened.begin_write();
    ASSERT_TRUE(clear);
    ASSERT_TRUE(port.save_bans(**clear.value(), { }));
    EXPECT_EQ(bytes("badsites.json"), EXPECTED);
    ASSERT_TRUE((*clear.value())->commit());
    EXPECT_EQ(bytes("badsites.json"), R"({"schema_version":1,"entries":[]})");
}
} // namespace
