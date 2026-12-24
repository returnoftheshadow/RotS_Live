#include "rots/storage_fs/mail_files.h"
#include "storage_fixture.h"
#include <limits>
#include <string>
#include <string_view>

namespace {
using namespace rots::storage_fs;
using namespace rots::storage_ports;
using rots::domain_ids::PersistentId;
using testing_support::NEW_WITH_PARENTS;
using testing_support::WITH_PARENTS;
using MailStorage = testing_support::ScratchTree;
using GuardResult = StoreResult<std::unique_ptr<TransactionGuard>>;

constexpr std::size_t BUDGET = 1024;
constexpr std::string_view BOB = "bob";
constexpr std::string_view EVE = "eve";
constexpr PersistentId PLAYER { 4294967297ULL };
constexpr std::string_view BOB_FILE = "mail/name-626f62.json";
constexpr std::string_view EVE_FILE = "mail/name-657665.json";
constexpr std::string_view PLAYER_FILE = "mail/id-4294967297.json";
constexpr std::string_view EMPTY = R"({"schema_version":1,"entries":[]})";
constexpr std::string_view LETTER = R"({"schema_version":1,"entries":[{"sender_name_hex":"416461","recipient_name_hex":"426f62","sent_at":42,"body_hex":"4869"}]})";
constexpr std::string_view BY_ID = R"({"schema_version":1,"entries":[{"recipient":4294967297,"sender_name_hex":"416461","recipient_name_hex":"426f62","sent_at":42,"body_hex":"4869"}]})";

// Builds a single-message mailbox addressed to Bob by name.
MailStore::Records letter()
{
    MailStore::Records records;
    records.entries.push_back({ { }, { }, "Ada", "Bob", 42, "Hi" });
    return records;
}

// Asserts that outcome failed with the expected StoreError.
template <class Value>
void expect_error(const StoreResult<Value>& outcome, StoreError error)
{
    EXPECT_EQ(outcome.value(), nullptr);
    ASSERT_NE(outcome.error(), nullptr);
    EXPECT_EQ(*outcome.error(), error);
}

TEST_F(MailStorage, OwnsTheStagedKeyAndLetterAndSeparatesBothNamespaces)
{
    {
        AtomicFileStore storage(root, *this);
        MailFiles files(storage, BUDGET, NEW_WITH_PARENTS);
        MailStore& port = files;
        const GuardResult batch = storage.begin_write();
        ASSERT_TRUE(batch);
        TransactionGuard& guard = **batch.value();
        {
            std::string key(BOB);
            MailStore::Records records = letter();
            ASSERT_TRUE(port.save_mailbox(guard, std::string_view(key), records));
            key.assign("eve");
            records.entries[0].recipient = PLAYER;
            ASSERT_TRUE(port.save_mailbox(guard, PLAYER, records));
            records.entries[0].body.assign("discarded");
        }

        expect_error(port.load_mailbox(BOB), StoreError::NOT_FOUND);
        expect_error(port.load_mailbox(PLAYER), StoreError::NOT_FOUND);
        ASSERT_TRUE(guard.commit());
        expect_error(guard.commit(), StoreError::TRANSACTION_CLOSED);
        expect_error(port.save_mailbox(guard, BOB, { }), StoreError::TRANSACTION_CLOSED);
    }
    EXPECT_EQ(bytes(BOB_FILE), LETTER);
    EXPECT_EQ(bytes(PLAYER_FILE), BY_ID);
    EXPECT_FALSE(present(EVE_FILE));
    AtomicFileStore reopened(root, *this);
    MailFiles files(reopened, BUDGET, WITH_PARENTS);
    MailStore& port = files;
    const StoreResult<MailStore::Records> loaded = port.load_mailbox(PLAYER);
    ASSERT_TRUE(loaded);
    ASSERT_EQ(loaded.value()->entries.size(), 1u);
    EXPECT_EQ(loaded.value()->entries.front().recipient, PLAYER);
    const GuardResult batch = reopened.begin_write();
    ASSERT_TRUE(batch);
    ASSERT_TRUE(port.save_mailbox(**batch.value(), BOB, { }));
    EXPECT_EQ(bytes(BOB_FILE), LETTER);
    ASSERT_TRUE((*batch.value())->commit());
    const StoreResult<MailStore::Records> empty = port.load_mailbox(BOB);
    ASSERT_TRUE(empty);
    EXPECT_TRUE(empty.value()->entries.empty());
    EXPECT_EQ(bytes(BOB_FILE), EMPTY);
    EXPECT_EQ(bytes(PLAYER_FILE), BY_ID);
    expect_error(port.load_mailbox(EVE), StoreError::NOT_FOUND);
}

TEST_F(MailStorage, RequiresCanonicalKeysEvenWhenTheMailboxIsEmpty)
{
    AtomicFileStore storage(root, *this);
    MailFiles files(storage, BUDGET, WITH_PARENTS);
    MailStore& port = files;
    const MailStore::Recipient invalid[] = { PersistentId { 0u }, std::string_view { }, std::string_view("Bob"), std::string_view("1234567890abcdef"), std::string_view("a\0b", 3), std::string_view("\xff") };
    for (const MailStore::Recipient& key : invalid) {
        EXPECT_TRUE(mailbox_key(key).empty());
        expect_error(port.load_mailbox(key), StoreError::INVALID_ARGUMENT);
        const GuardResult batch = storage.begin_write();
        ASSERT_TRUE(batch);
        expect_error(port.save_mailbox(**batch.value(), key, { }), StoreError::INVALID_ARGUMENT);
        expect_error((*batch.value())->commit(), StoreError::ABORTED);
    }
    EXPECT_FALSE(present("mail"));
    EXPECT_EQ(mailbox_key(PersistentId { std::numeric_limits<std::uint64_t>::max() }), "mail/id-18446744073709551615.json");
    EXPECT_EQ(mailbox_key(std::string_view("../a")), "mail/name-2e2e2f61.json");
}

TEST_F(MailStorage, ChecksEveryRecipientOnReadAndSaveWithoutFallingBack)
{
    AtomicFileStore storage(root, *this);
    MailFiles files(storage, BUDGET, WITH_PARENTS);
    MailStore& port = files;
    ASSERT_TRUE(storage.replace(BOB_FILE, std::string(BY_ID), WITH_PARENTS));
    ASSERT_TRUE(storage.replace(PLAYER_FILE, std::string(LETTER), WITH_PARENTS));
    ASSERT_TRUE(storage.replace(EVE_FILE, std::string(LETTER), WITH_PARENTS));
    expect_error(port.load_mailbox(BOB), StoreError::CORRUPT_DATA);
    expect_error(port.load_mailbox(PLAYER), StoreError::CORRUPT_DATA);
    expect_error(port.load_mailbox(EVE), StoreError::CORRUPT_DATA);
    ASSERT_TRUE(storage.replace("mail/id-1.json", std::string(BY_ID), WITH_PARENTS));
    expect_error(port.load_mailbox(PersistentId { 1u }), StoreError::CORRUPT_DATA);

    const auto reject = [&](MailStore::Recipient key, const MailStore::Records& records) -> void {
        const GuardResult batch = storage.begin_write();
        ASSERT_TRUE(batch);
        ASSERT_TRUE(storage.stage(**batch.value(), "other", "pending"));
        expect_error(port.save_mailbox(**batch.value(), key, records), StoreError::INVALID_ARGUMENT);
        expect_error((*batch.value())->commit(), StoreError::ABORTED);
        EXPECT_FALSE(present("other"));
    };
    MailStore::Records records = letter();
    reject(PLAYER, records);
    reject(EVE, records);
    records.entries[0].recipient = PLAYER;
    reject(BOB, records);
    reject(PersistentId { 1u }, records);
    records.entries.push_back({ { }, { }, "Ada", "Bob", 1, "wrong namespace" });
    reject(PLAYER, records);
    EXPECT_EQ(bytes(PLAYER_FILE), LETTER);
    EXPECT_EQ(bytes(BOB_FILE), BY_ID);
}

TEST_F(MailStorage, HonorsReadWriteBudgetsAndExistingFilePolicy)
{
    AtomicFileStore storage(root, *this);
    ASSERT_TRUE(storage.replace(BOB_FILE, std::string(LETTER), WITH_PARENTS));
    const MailStore::Records records = letter();
    MailFiles small(storage, LETTER.size() - 1, WITH_PARENTS);
    expect_error(small.load_mailbox(BOB), StoreError::CORRUPT_DATA);
    const GuardResult batch = storage.begin_write();
    ASSERT_TRUE(batch);
    expect_error(small.save_mailbox(**batch.value(), BOB, records), StoreError::INVALID_ARGUMENT);
    expect_error((*batch.value())->commit(), StoreError::ABORTED);

    MailFiles create(storage, LETTER.size(), NEW_WITH_PARENTS);
    ASSERT_TRUE(create.load_mailbox(BOB));
    const GuardResult collision = storage.begin_write();
    ASSERT_TRUE(collision);
    ASSERT_TRUE(create.save_mailbox(**collision.value(), BOB, { }));
    expect_error((*collision.value())->commit(), StoreError::ALREADY_EXISTS);
    EXPECT_EQ(bytes(BOB_FILE), LETTER);
    ASSERT_TRUE(storage.replace(BOB_FILE, "{}"));
    expect_error(create.load_mailbox(BOB), StoreError::CORRUPT_DATA);
}

TEST_F(MailStorage, LeavesTheTreeUnchangedForAbandonedForeignAndDuplicateBatches)
{
    AtomicFileStore storage(root, *this);
    MailFiles files(storage, BUDGET, WITH_PARENTS);
    {
        const GuardResult abandoned = storage.begin_write();
        ASSERT_TRUE(abandoned);
        ASSERT_TRUE(files.save_mailbox(**abandoned.value(), BOB, { }));
    }
    EXPECT_FALSE(present("mail"));
    AtomicFileStore other(root, *this);
    const GuardResult foreign = other.begin_write();
    ASSERT_TRUE(foreign);
    expect_error(files.save_mailbox(**foreign.value(), BOB, { }), StoreError::INVALID_ARGUMENT);
    expect_error((*foreign.value())->commit(), StoreError::ABORTED);
    const GuardResult batch = storage.begin_write();
    ASSERT_TRUE(batch);
    ASSERT_TRUE(files.save_mailbox(**batch.value(), BOB, { }));
    expect_error(files.save_mailbox(**batch.value(), BOB, { }), StoreError::CONFLICT);
    expect_error((*batch.value())->commit(), StoreError::ABORTED);
    EXPECT_FALSE(present("mail"));
}

} // namespace
