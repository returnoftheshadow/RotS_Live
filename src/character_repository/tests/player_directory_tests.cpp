#include "rots/character_repository/player_directory.h"

#include <gtest/gtest.h>

#include <algorithm>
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

// Returns "name owner id level" for each entry, in the order given.
std::vector<std::string> describe(const std::vector<PlayerDirectory::Entry>& entries)
{
    std::vector<std::string> lines;
    lines.reserve(entries.size());
    for (const PlayerDirectory::Entry& entry : entries) {
        lines.push_back(entry.name + " " + entry.owner_email + " "
            + std::to_string(entry.persistent_id.value()) + " " + std::to_string(entry.level));
    }
    return lines;
}

TEST(PlayerDirectory, RecordsNoStoreMayReturnAreRefusedAndLeaveTheDirectoryAlone)
{
    // Records that only a fault in the store can produce.
    struct BadRecords {
        std::string name; // Shown when the case fails.
        std::vector<AccountRecord> accounts; // The accounts given to rebuild.
        std::vector<Summary> characters; // The saved characters given to rebuild.
        StoreError error; // What rebuild must report.
    };
    const AccountRecord first = make_account("one@example.com", { "bilbo", "frodo" });
    const std::vector<BadRecords> cases {
        { "one name twice on one account", { make_account("one@example.com", { "frodo", "Frodo" }) },
            { }, StoreError::CONFLICT },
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
        PlayerDirectory directory;
        ASSERT_TRUE(directory.rebuild({ make_account("one@example.com", { "aragorn", "sam" }),
                                          make_account("two@example.com", { "sam" }) },
            { make_summary("Aragorn", 5, 20) }, { "boromir" }));
        const rots::storage_ports::StoreStatus rebuilt
            = directory.rebuild(bad.accounts, bad.characters, { "gollum" });
        ASSERT_FALSE(rebuilt);
        EXPECT_EQ(*rebuilt.error(), bad.error);
        EXPECT_EQ(describe(directory, "aragorn"), "one@example.com 5 20");
        EXPECT_EQ(describe(directory, "bilbo"), "unknown");
        EXPECT_TRUE(directory.shared("sam"));
        EXPECT_TRUE(directory.name_taken("boromir"));
        EXPECT_FALSE(directory.name_taken("gollum"));
    }
}

// Returns a directory where one@ and two@ both list sam, three characters have ID 5, and boromir is
// reserved although nobody lists him. bilbo is reserved too, and one@ lists him.
PlayerDirectory make_disputed_directory()
{
    PlayerDirectory directory;
    EXPECT_TRUE(directory.rebuild({ make_account("one@example.com", { "aragorn", "Sam", "bilbo" }),
                                      make_account("two@example.com", { "gimli", "sam" }) },
        { make_summary("Sam", 8, 3, "two@example.com"), make_summary("Aragorn", 5, 20),
            make_summary("Sam", 5, 2), make_summary("Gimli", 5, 30, "two@example.com") },
        { "boromir", "bilbo" }));
    return directory;
}

TEST(PlayerDirectory, ASharedNameHasNoEntryButIsTakenAndListed)
{
    PlayerDirectory directory = make_disputed_directory();
    for (const std::string_view name : { "sam", " SAM " }) {
        EXPECT_EQ(directory.find(name), nullptr);
        EXPECT_TRUE(directory.shared(name));
        EXPECT_TRUE(directory.name_taken(name));
        EXPECT_TRUE(directory.listed_by(name, "one@example.com"));
        EXPECT_TRUE(directory.listed_by(name, "two@example.com"));
        EXPECT_FALSE(directory.listed_by(name, "three@example.com"));
    }
    EXPECT_FALSE(directory.shared("aragorn"));
    EXPECT_FALSE(directory.shared("frodo"));
    EXPECT_TRUE(directory.listed_by("Aragorn", "one@example.com"));
    EXPECT_FALSE(directory.listed_by("aragorn", "two@example.com"));

    std::vector<std::string> sharers = describe(directory.sharing_a_name());
    std::sort(sharers.begin(), sharers.end());
    const std::vector<std::string> expected { "sam one@example.com 5 2", "sam two@example.com 8 3" };
    EXPECT_EQ(sharers, expected);

    EXPECT_FALSE(directory.update("sam", PersistentId { 9u }, 1));
    EXPECT_FALSE(directory.update("sam", PersistentId { 5u }, 1));
    EXPECT_FALSE(directory.rename("sam", "frodo"));
    EXPECT_FALSE(directory.rename("aragorn", "sam"));
    EXPECT_FALSE(directory.remove("sam"));
    EXPECT_TRUE(directory.shared("sam"));
    sharers = describe(directory.sharing_a_name());
    std::sort(sharers.begin(), sharers.end());
    EXPECT_EQ(sharers, expected);
    EXPECT_FALSE(directory.name_taken("frodo"));
}

TEST(PlayerDirectory, SharedNamesAreListedInTheirOrder)
{
    PlayerDirectory directory;
    ASSERT_TRUE(directory.rebuild({ make_account("one@example.com", { "sam", "gimli", "frodo" }),
                                      make_account("two@example.com", { "frodo", "sam" }) },
        { }));
    std::vector<std::string> names;
    for (const PlayerDirectory::Entry& entry : directory.sharing_a_name()) {
        names.push_back(entry.name);
    }
    EXPECT_EQ(names, (std::vector<std::string> { "frodo", "frodo", "sam", "sam" }));
    EXPECT_TRUE(directory.sharing_an_id().empty()) << "nobody has an ID";
    EXPECT_TRUE(make_directory().sharing_a_name().empty());
    EXPECT_TRUE(make_directory().sharing_an_id().empty());
}

TEST(PlayerDirectory, ASharedIdStaysInUseUntilItsLastCharacterIsRemoved)
{
    PlayerDirectory directory;
    ASSERT_TRUE(directory.rebuild({ make_account("one@example.com", { "aragorn", "frodo" }),
                                      make_account("two@example.com", { "gimli" }) },
        { make_summary("Gimli", 5, 30, "two@example.com"), make_summary("Frodo", 6, 1),
            make_summary("Aragorn", 5, 20) }));
    EXPECT_EQ(describe(directory.sharing_an_id()),
        (std::vector<std::string> { "aragorn one@example.com 5 20", "gimli two@example.com 5 30" }));
    EXPECT_EQ(describe(directory, "aragorn"), "one@example.com 5 20");
    EXPECT_EQ(describe(directory, "gimli"), "two@example.com 5 30");
    EXPECT_TRUE(directory.used_by_another(PersistentId { 5u }, "aragorn"));
    EXPECT_TRUE(directory.used_by_another(PersistentId { 5u }, "gimli"));
    EXPECT_TRUE(directory.used_by_another(PersistentId { 5u }, "frodo"));

    // A sharer keeps its ID in a save or a rename, and nobody else gets it.
    EXPECT_TRUE(directory.update("aragorn", PersistentId { 5u }, 21));
    EXPECT_EQ(describe(directory, "aragorn"), "one@example.com 5 21");
    EXPECT_EQ(describe(directory, "gimli"), "two@example.com 5 30");
    EXPECT_FALSE(directory.update("frodo", PersistentId { 5u }, 1));
    EXPECT_EQ(describe(directory, "frodo"), "one@example.com 6 1");
    EXPECT_TRUE(directory.rename("aragorn", "strider"));
    EXPECT_EQ(describe(directory.sharing_an_id()),
        (std::vector<std::string> { "gimli two@example.com 5 30", "strider one@example.com 5 21" }));

    EXPECT_TRUE(directory.remove("gimli"));
    EXPECT_TRUE(directory.sharing_an_id().empty()) << "one character is left";
    EXPECT_FALSE(directory.used_by_another(PersistentId { 5u }, "strider"));
    EXPECT_TRUE(directory.used_by_another(PersistentId { 5u }, "frodo"));
    EXPECT_TRUE(directory.remove("strider"));
    EXPECT_FALSE(directory.used_by_another(PersistentId { 5u }, "frodo"));
}

TEST(PlayerDirectory, CharactersOfASharedNameCountAsSharersOfTheirIds)
{
    PlayerDirectory directory = make_disputed_directory();
    EXPECT_EQ(describe(directory.sharing_an_id()),
        (std::vector<std::string> { "aragorn one@example.com 5 20", "gimli two@example.com 5 30",
            "sam one@example.com 5 2" }));
    EXPECT_TRUE(directory.used_by_another(PersistentId { 8u }, "frodo"));
    EXPECT_FALSE(directory.used_by_another(PersistentId { 8u }, "sam"));
    ASSERT_TRUE(directory.remove("aragorn"));
    ASSERT_TRUE(directory.remove("gimli"));
    EXPECT_TRUE(directory.used_by_another(PersistentId { 5u }, "frodo")) << "one Sam still has it";
    EXPECT_TRUE(directory.sharing_an_id().empty());
}

TEST(PlayerDirectory, ACopiedCharacterSharesBothItsNameAndItsId)
{
    PlayerDirectory directory;
    ASSERT_TRUE(directory.rebuild(
        { make_account("one@example.com", { "sam" }), make_account("two@example.com", { "sam" }) },
        { make_summary("sam", 5, 1), make_summary("sam", 5, 1, "two@example.com") }));
    EXPECT_EQ(directory.sharing_a_name().size(), 2u);
    EXPECT_EQ(directory.sharing_an_id().size(), 2u);
}

TEST(PlayerDirectory, AReservedNameIsTakenByNobodyAndOutlastsItsCharacter)
{
    PlayerDirectory directory = make_disputed_directory();
    EXPECT_TRUE(directory.name_taken(" BOROMIR"));
    EXPECT_EQ(directory.find("boromir"), nullptr);
    EXPECT_FALSE(directory.shared("boromir"));
    EXPECT_FALSE(directory.listed_by("boromir", "one@example.com"));
    EXPECT_FALSE(directory.remove("boromir"));
    EXPECT_FALSE(directory.update("boromir", PersistentId { 9u }, 1));
    EXPECT_FALSE(directory.rename("aragorn", "Boromir"));
    EXPECT_EQ(describe(directory, "aragorn"), "one@example.com 5 20");
    EXPECT_FALSE(directory.name_taken("frodo"));

    // The account that lists a reserved name uses it like any other.
    EXPECT_EQ(describe(directory, "bilbo"), "one@example.com 0 0");
    EXPECT_TRUE(directory.update("bilbo", PersistentId { 9u }, 2));
    EXPECT_TRUE(directory.rename("bilbo", "BILBO")) << "his own name";
    EXPECT_TRUE(directory.rename("bilbo", "frodo"));
    EXPECT_TRUE(directory.name_taken("bilbo"));
    EXPECT_FALSE(directory.rename("frodo", "bilbo")) << "nobody lists it now";
    EXPECT_TRUE(directory.remove("frodo"));
    EXPECT_FALSE(directory.name_taken("frodo"));
    EXPECT_TRUE(directory.name_taken("bilbo"));

    directory = make_disputed_directory();
    EXPECT_TRUE(directory.remove("bilbo"));
    EXPECT_EQ(directory.find("bilbo"), nullptr);
    EXPECT_TRUE(directory.name_taken("bilbo")) << "deleted under the reserved name itself";

    ASSERT_TRUE(directory.rebuild({ make_account("one@example.com", { "aragorn" }) }, { }));
    EXPECT_FALSE(directory.name_taken("bilbo"));
    EXPECT_FALSE(directory.name_taken("boromir"));
    EXPECT_FALSE(directory.name_taken("sam"));
    EXPECT_TRUE(directory.name_taken("ARAGORN"));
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
