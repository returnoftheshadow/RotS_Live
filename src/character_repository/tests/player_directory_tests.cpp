#include "rots/character_repository/player_directory.h"

#include <gtest/gtest.h>

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
using namespace rots::character_repository;
using rots::domain_ids::PersistentId;
using rots::persistence_dto::AccountRecord;
using rots::storage_ports::StoreError;
using Summary = rots::storage_ports::CharacterStore::Summary;

AccountRecord make_account(const std::string& email, const std::vector<std::string>& characters)
{
    AccountRecord account;
    account.normalized_email = email;
    account.characters = characters;
    return account;
}

Summary make_summary(std::string name, std::uint64_t number, int level,
    std::string owner_email = "one@example.com")
{
    return { PersistentId { number }, std::move(name), level, std::move(owner_email) };
}

// Returns "owner id level" for name, or "unknown".
std::string describe(const PlayerDirectory& directory, std::string_view name)
{
    const PlayerDirectory::Entry* const entry = directory.find(name);
    if (entry == nullptr) {
        return "unknown";
    }
    return entry->owner_email + " " + std::to_string(entry->persistent_id.value()) + " "
        + std::to_string(entry->level);
}

// Returns a directory of aragorn and legolas on one account and gimli on another. legolas has no
// saved character.
PlayerDirectory make_directory()
{
    PlayerDirectory directory;
    const rots::storage_ports::StoreStatus built
        = directory.rebuild({ make_account("one@example.com", { "aragorn", "legolas" }),
                                make_account("two@example.com", { "gimli" }) },
            { make_summary("Gimli", 7, 30, "two@example.com"), make_summary("Aragorn", 5, 20) });
    EXPECT_TRUE(built);
    return directory;
}

TEST(PlayerDirectory, RebuildingListsEveryRosterNameWithWhatIsSavedForIt)
{
    const PlayerDirectory directory = make_directory();
    EXPECT_EQ(describe(directory, "aragorn"), "one@example.com 5 20");
    EXPECT_EQ(describe(directory, " GIMLI "), "two@example.com 7 30");
    EXPECT_EQ(directory.find("GIMLI")->name, "gimli");
    EXPECT_EQ(describe(directory, "legolas"), "one@example.com 0 0");
    EXPECT_EQ(describe(directory, "boromir"), "unknown");
}

TEST(PlayerDirectory, RecordsThatDisagreeAreRefusedAndLeaveTheDirectoryAlone)
{
    // Records that cannot all be true.
    struct BadRecords {
        std::string name; // Shown when the case fails.
        std::vector<AccountRecord> accounts; // The accounts given to rebuild.
        std::vector<Summary> characters; // The saved characters given to rebuild.
        StoreError error; // What rebuild must report.
    };
    const AccountRecord first = make_account("one@example.com", { "bilbo", "frodo" });
    const std::vector<BadRecords> cases {
        { "one name on two accounts", { first, make_account("two@example.com", { "Frodo" }) }, { },
            StoreError::CONFLICT },
        { "one ID for two characters", { first },
            { make_summary("bilbo", 5, 1), make_summary("frodo", 5, 1) }, StoreError::CONFLICT },
        { "one name saved twice", { first },
            { make_summary("bilbo", 5, 1), make_summary("Bilbo", 6, 1) }, StoreError::CONFLICT },
        { "a character on no roster", { first }, { make_summary("sam", 5, 1) },
            StoreError::CORRUPT_DATA },
        { "a character without an ID", { first }, { make_summary("bilbo", 0, 1) },
            StoreError::CORRUPT_DATA },
        { "a character filed under another account than the one that lists it",
            { first, make_account("two@example.com", { "gimli" }) },
            { make_summary("bilbo", 5, 1, "two@example.com") }, StoreError::CORRUPT_DATA },
        { "a character filed under no known account", { first },
            { make_summary("bilbo", 5, 1, "") }, StoreError::CORRUPT_DATA },
    };
    for (const BadRecords& bad : cases) {
        SCOPED_TRACE(bad.name);
        PlayerDirectory directory = make_directory();
        const rots::storage_ports::StoreStatus rebuilt = directory.rebuild(bad.accounts, bad.characters);
        ASSERT_FALSE(rebuilt);
        EXPECT_EQ(*rebuilt.error(), bad.error);
        EXPECT_EQ(describe(directory, "aragorn"), "one@example.com 5 20");
        EXPECT_EQ(describe(directory, "bilbo"), "unknown");
    }
}

TEST(PlayerDirectory, RebuildingForgetsWhatIsNoLongerStored)
{
    PlayerDirectory directory = make_directory();
    ASSERT_TRUE(directory.rebuild({ make_account("one@example.com", { "bilbo" }) }, { }));
    EXPECT_EQ(describe(directory, "bilbo"), "one@example.com 0 0");
    EXPECT_EQ(describe(directory, "aragorn"), "unknown");
    EXPECT_FALSE(directory.used_by_another(PersistentId { 5u }, "bilbo"));
}

TEST(PlayerDirectory, AnIdIsUsedByAnotherUntilItsCharacterIsRemoved)
{
    PlayerDirectory directory = make_directory();
    EXPECT_TRUE(directory.used_by_another(PersistentId { 5u }, "gimli"));
    EXPECT_FALSE(directory.used_by_another(PersistentId { 5u }, "Aragorn"));
    EXPECT_FALSE(directory.used_by_another(PersistentId { 6u }, "gimli"));

    EXPECT_TRUE(directory.remove("Aragorn"));
    EXPECT_FALSE(directory.remove("Aragorn"));
    EXPECT_EQ(describe(directory, "aragorn"), "unknown");
    EXPECT_FALSE(directory.used_by_another(PersistentId { 5u }, "gimli"));
    EXPECT_EQ(describe(directory, "gimli"), "two@example.com 7 30");
}

TEST(PlayerDirectory, ARenamedCharacterKeepsItsOwnerIdAndLevel)
{
    PlayerDirectory directory = make_directory();
    EXPECT_TRUE(directory.rename("aragorn", "Strider"));
    EXPECT_EQ(describe(directory, "aragorn"), "unknown");
    EXPECT_EQ(describe(directory, "strider"), "one@example.com 5 20");
    EXPECT_EQ(directory.find("strider")->name, "strider");
    EXPECT_FALSE(directory.used_by_another(PersistentId { 5u }, "strider"));
    EXPECT_TRUE(directory.used_by_another(PersistentId { 5u }, "aragorn"));
}

TEST(PlayerDirectory, RefusedRenameLeavesDirectoryIntact)
{
    PlayerDirectory directory = make_directory();
    EXPECT_FALSE(directory.rename("boromir", "Strider"));
    EXPECT_FALSE(directory.rename("aragorn", "Gimli"));
    EXPECT_EQ(describe(directory, "aragorn"), "one@example.com 5 20");
    EXPECT_EQ(describe(directory, "gimli"), "two@example.com 7 30");
    EXPECT_TRUE(directory.used_by_another(PersistentId { 5u }, "gimli"));
    EXPECT_TRUE(directory.used_by_another(PersistentId { 7u }, "aragorn"));
}

TEST(PlayerDirectory, ASavedCharacterReplacesItsIdAndLevel)
{
    PlayerDirectory directory = make_directory();
    EXPECT_TRUE(directory.update("Legolas", PersistentId { 9u }, 3));
    EXPECT_EQ(describe(directory, "legolas"), "one@example.com 9 3");
    EXPECT_TRUE(directory.used_by_another(PersistentId { 9u }, "gimli"));
    EXPECT_TRUE(directory.update("legolas", PersistentId { 10u }, 4));
    EXPECT_FALSE(directory.used_by_another(PersistentId { 9u }, "gimli"));
    EXPECT_TRUE(directory.used_by_another(PersistentId { 10u }, "gimli"));
}

TEST(PlayerDirectory, AConflictingUpdateLeavesBothCharactersAndIdsIntact)
{
    PlayerDirectory directory = make_directory();
    EXPECT_FALSE(directory.update("Boromir", PersistentId { 12u }, 5));
    EXPECT_FALSE(directory.update("Aragorn", PersistentId { 7u }, 42));
    EXPECT_EQ(describe(directory, "aragorn"), "one@example.com 5 20");
    EXPECT_EQ(describe(directory, "gimli"), "two@example.com 7 30");
    EXPECT_TRUE(directory.used_by_another(PersistentId { 5u }, "gimli"));
    EXPECT_TRUE(directory.used_by_another(PersistentId { 7u }, "aragorn"));

    EXPECT_FALSE(directory.update("Aragorn", PersistentId { 0u }, 42));
    EXPECT_EQ(describe(directory, "aragorn"), "one@example.com 5 20");
    EXPECT_TRUE(directory.used_by_another(PersistentId { 5u }, "gimli"));
    EXPECT_FALSE(directory.used_by_another(PersistentId { 0u }, "gimli"));
}

TEST(PlayerDirectory, AnAddedCharacterIsFoundAndHoldsItsId)
{
    PlayerDirectory directory = make_directory();
    directory.add({ "Boromir", "two@example.com", PersistentId { 11u }, 1 });
    EXPECT_EQ(describe(directory, "boromir"), "two@example.com 11 1");
    EXPECT_TRUE(directory.used_by_another(PersistentId { 11u }, "aragorn"));
}

} // namespace
