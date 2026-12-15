#include "rots/storage_ports/account_store.h"
#include "rots/storage_ports/ban_store.h"
#include "rots/storage_ports/board_store.h"
#include "rots/storage_ports/character_store.h"
#include "rots/storage_ports/crime_store.h"
#include "rots/storage_ports/exploit_log_store.h"
#include "rots/storage_ports/mail_store.h"
#include "rots/storage_ports/pkill_store.h"
#include "rots/storage_ports/vault_store.h"
#include "rots/storage_ports/world_definition_store.h"
#include <gtest/gtest.h>

namespace {
using namespace rots::storage_ports;
using namespace rots::persistence_dto;

// Return an ordinary missing lookup with a successful empty index scan.
class MissingAccount final : public AccountStore {
public:
    StoreResult<AccountRecord> load_by_email(std::string_view) const override
    {
        return StoreResult<AccountRecord>::failure(StoreError::NotFound);
    }

    StoreStatus save(TransactionGuard&, const AccountRecord&) override
    {
        return StoreStatus::failure(StoreError::Conflict);
    }

    StoreResult<std::vector<AccountRecord>> list_all() const override
    {
        return StoreResult<std::vector<AccountRecord>>::success({ });
    }
};

TEST(StoragePorts, DistinguishesMissingAccountFromAnEmptySuccessfulScan)
{
    MissingAccount missing;
    const AccountStore& accounts = missing;
    const auto loaded = accounts.load_by_email("nobody@example.invalid");
    ASSERT_NE(loaded.error(), nullptr);
    EXPECT_EQ(*loaded.error(), StoreError::NotFound);
    EXPECT_EQ(loaded.value(), nullptr);
    const auto scanned = accounts.list_all();
    ASSERT_TRUE(scanned);
    EXPECT_TRUE(scanned.value()->empty());
}

// Capture the indexed destination independently of any record number.
class MobileFiles final : public WorldDefinitionStore {
public:
    StoreResult<std::vector<DocumentKey>> index(Format format) const override
    {
        return StoreResult<std::vector<DocumentKey>>::success({ { format, "20.mob" }, { format, "guildmaster-uruk.mob" }, { format, "guildmasters.mob" } });
    }

    StoreResult<WorldDocument> load(const DocumentKey& key) const override
    {
        WorldFileDocument<WorldMobDef> document;
        document.source = key.entry;
        return StoreResult<WorldDocument>::success(std::move(document));
    }

    StoreStatus save(TransactionGuard&, const DocumentKey& key, const WorldDocument& document) override
    {
        const auto* mobiles = std::get_if<WorldFileDocument<WorldMobDef>>(&document);
        if (!mobiles || key.format != Format::Mobiles || key.entry != mobiles->source) {
            return StoreStatus::failure(StoreError::InvalidArgument);
        }
        staged.push_back(key.entry);
        return StoreStatus::success({ });
    }

    std::vector<std::string> staged; // Captured destinations in call order.
};

// Accept a synthetic batch without a filesystem backend.
class RecordingGuard final : public TransactionGuard {
public:
    StoreStatus commit() override { return StoreStatus::success({ }); }
};

TEST(StoragePorts, KeepsNamedMobileFilesInIndexOrderThroughLoadAndSave)
{
    MobileFiles files;
    RecordingGuard batch;
    WorldDefinitionStore& store = files;
    const auto keys = store.index(WorldDefinitionStore::Format::Mobiles);
    ASSERT_TRUE(keys);
    const auto& entries = *keys.value();
    for (const auto& key : entries) {
        const auto loaded = store.load(key);
        ASSERT_TRUE(loaded);
        EXPECT_TRUE(store.save(batch, key, *loaded.value()));
    }
    const std::vector<std::string> expected { "20.mob", "guildmaster-uruk.mob", "guildmasters.mob" };
    EXPECT_EQ(files.staged, expected);
}

TEST(StoragePorts, IdentifiesTheOnlyFailureThatAlreadyPublishedTheWholeBatch)
{
    EXPECT_TRUE(published(StoreStatus::success({ })));
    EXPECT_TRUE(published(StoreStatus::failure(StoreError::CommittedCleanupFailed)));
    EXPECT_FALSE(published(StoreStatus::failure(StoreError::RecoveryRequired)));
    EXPECT_FALSE(published(StoreStatus::failure(StoreError::IoFailure)));
}
} // namespace
