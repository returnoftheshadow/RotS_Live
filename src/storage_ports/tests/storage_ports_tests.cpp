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
#include <map>

namespace {
using namespace rots::storage_ports;
using namespace rots::persistence_dto;

// Finds no account by email and lists none.
class MissingAccount final : public AccountStore {
public:
    StoreResult<AccountRecord> load_by_email(std::string_view) const override
    {
        return StoreResult<AccountRecord>::failure(StoreError::NOT_FOUND);
    }

    StoreStatus save(TransactionGuard&, const AccountRecord&) override
    {
        return StoreStatus::failure(StoreError::CONFLICT);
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
    EXPECT_EQ(*loaded.error(), StoreError::NOT_FOUND);
    EXPECT_EQ(loaded.value(), nullptr);
    const auto scanned = accounts.list_all();
    ASSERT_TRUE(scanned);
    EXPECT_TRUE(scanned.value()->empty());
}

// Lists three mobile files and records the key of each one saved.
class MobileFiles final : public WorldDefinitionStore {
public:
    StoreResult<std::vector<DocumentKey>> index(Format format) const override
    {
        return StoreResult<std::vector<DocumentKey>>::success({ { format, "20.mob" },
            { format, "guildmaster-uruk.mob" }, { format, "guildmasters.mob" } });
    }

    StoreResult<WorldDocument> load(const DocumentKey& key) const override
    {
        WorldFileDocument<WorldMobDef> document;
        document.source = key.entry;
        return StoreResult<WorldDocument>::success(std::move(document));
    }

    StoreStatus save(
        TransactionGuard&, const DocumentKey& key, const WorldDocument& document) override
    {
        const auto* mobiles = std::get_if<WorldFileDocument<WorldMobDef>>(&document);
        if (!mobiles || key.format != Format::MOBILES || key.entry != mobiles->source) {
            return StoreStatus::failure(StoreError::INVALID_ARGUMENT);
        }
        staged.push_back(key.entry);
        return StoreStatus::success({ });
    }

    std::vector<std::string> staged; // Captured destinations in call order.
};

// A batch that stages nothing and fails its commit after abort().
class RecordingGuard final : public TransactionGuard {
public:
    void abort() noexcept override { aborted = true; }
    StoreStatus commit() override
    {
        if (aborted) {
            return StoreStatus::failure(StoreError::ABORTED);
        }
        return StoreStatus::success({ });
    }

private:
    bool aborted = false; // Set by abort(); makes commit() fail.
};

// Keeps mailboxes by delivery name and finds none for a character ID.
class LegacyMail final : public MailStore {
public:
    StoreResult<Records> load_mailbox(Recipient recipient) const override
    {
        const auto* name = std::get_if<std::string_view>(&recipient);
        if (name == nullptr) {
            return StoreResult<Records>::failure(StoreError::NOT_FOUND);
        }

        const auto found = mailboxes.find(*name);
        if (found == mailboxes.end()) {
            return StoreResult<Records>::failure(StoreError::NOT_FOUND);
        }
        return StoreResult<Records>::success(found->second);
    }

    StoreStatus save_mailbox(
        TransactionGuard&, Recipient recipient, const Records& records) override
    {
        const auto* name = std::get_if<std::string_view>(&recipient);
        if (!name) {
            return StoreStatus::failure(StoreError::INVALID_ARGUMENT);
        }
        mailboxes[std::string(*name)] = records;
        return StoreStatus::success({ });
    }

private:
    // Owned snapshots grouped by delivery name.
    std::map<std::string, Records, std::less<>> mailboxes;
};

TEST(StoragePorts, SeparatesUnresolvedLegacyRecipientsAndKeepsOldestMailFirst)
{
    LegacyMail adapter;
    MailStore& store = adapter;
    RecordingGuard batch;
    for (const std::string name : { "mira", "tala" }) {
        MailStore::Records letters;
        for (const int sent : { 10, 20 }) {
            auto& letter = letters.entries.emplace_back();
            letter.recipient_name = name;
            letter.sent_at = sent;
        }
        ASSERT_TRUE(store.save_mailbox(batch, std::string_view(name), letters));
    }
    ASSERT_TRUE(batch.commit());
    EXPECT_FALSE(store.load_mailbox(rots::domain_ids::PersistentId { 0u }));
    for (const std::string_view name : { "mira", "tala" }) {
        const auto saved = store.load_mailbox(name);
        ASSERT_TRUE(saved);
        const auto& letters = saved.value()->entries;
        ASSERT_EQ(letters.size(), 2u);
        EXPECT_EQ(letters.front().recipient_name, name);
        EXPECT_EQ(letters.front().sent_at, 10);
        EXPECT_EQ(letters.back().sent_at, 20);
    }
}

TEST(StoragePorts, KeepsNamedMobileFilesInIndexOrderThroughLoadAndSave)
{
    MobileFiles files;
    RecordingGuard batch;
    WorldDefinitionStore& store = files;
    const auto keys = store.index(WorldDefinitionStore::Format::MOBILES);
    ASSERT_TRUE(keys);
    const auto& entries = *keys.value();
    for (const auto& key : entries) {
        const auto loaded = store.load(key);
        ASSERT_TRUE(loaded);
        EXPECT_TRUE(store.save(batch, key, *loaded.value()));
    }
    const std::vector<std::string> expected {
        "20.mob", "guildmaster-uruk.mob", "guildmasters.mob"
    };
    EXPECT_EQ(files.staged, expected);
}

TEST(StoragePorts, TreatsACleanupFailureAfterCommitAsPublished)
{
    EXPECT_TRUE(published(StoreStatus::success({ })));
    EXPECT_TRUE(published(StoreStatus::failure(StoreError::COMMITTED_CLEANUP_FAILED)));
    EXPECT_FALSE(published(StoreStatus::failure(StoreError::RECOVERY_REQUIRED)));
    EXPECT_FALSE(published(StoreStatus::failure(StoreError::IO_FAILURE)));
}
} // namespace
