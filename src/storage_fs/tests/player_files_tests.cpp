#include "rots/storage_fs/player_files.h"
#include "rots/persistence_codec/player_codec.h"
#include "rots/storage_fs/player_migration.h"
#include "storage_fixture.h"
#include <array>
#include <optional>
#include <utility>

namespace {
using namespace rots::storage_fs;
using namespace rots::storage_ports;
using namespace rots::persistence_dto;
namespace disk = std::filesystem;
using testing_support::NEW_WITH_PARENTS;
using PlayerStorage = testing_support::ScratchTree;
using GuardResult = StoreResult<std::unique_ptr<TransactionGuard>>;

constexpr CharacterKey HERO { "ann.smith@example.com", "Ada" };
constexpr std::string_view ACCOUNT_PATH = "accounts/A-E/ann.smith@example.com/account.json";
constexpr std::string_view PLAYER_PATH = "accounts/A-E/ann.smith@example.com/ada.character.json";
constexpr std::string_view VAULT_PATH = "accounts/A-E/ann.smith@example.com/vault_light.json";
constexpr std::string_view EXPLOITS_PATH = "accounts/A-E/ann.smith@example.com/ada.exploits.json";
constexpr std::string_view INVENTORY_PATH = "accounts/A-E/ann.smith@example.com/ada.objects.json";
// Where archiving the character with ID 65 puts its inventory.
constexpr std::string_view ARCHIVED_INVENTORY_PATH
    = "archive/65/accounts/A-E/ann.smith@example.com/ada.objects.json";

// A complete export of account "login", which owns the character Ada. Tests edit entries by
// position: 0 account, 1 light vault, 2 legacy player file, 3 legacy exploits (one zeroed
// record), 4 migration sidecar.
std::vector<SnapshotFile> fixture()
{
    return {
        { "accounts/A-E/ann.smith@example.com/account.json",
            R"({"version":1, "account_name":"login","normalized_email":"ann.smith@example.com","characters":["Ada"],"future":123})" },
        { "accounts/A-E/ann.smith@example.com/vault_light.json",
            R"({"version":1,"coins":2,"slots":[]})" },
        { "players/A-E/ada",
            "#player\nversion     1\nname        Ada\nidnum       65432\nlevel       47\nend\n" },
        { "exploits/A-E/ada.exploits", std::string(80, '\0') },
        { "accounts/A-E/ann.smith@example.com/ada.migration.json", "{}" }
    };
}

TEST_F(PlayerStorage, AcceptsAnIdenticalSecondImportAndLoadsWhatItImported)
{
    AtomicFileStore scratch(root, *this);
    const std::vector<SnapshotFile> original = fixture();
    ASSERT_TRUE(migrate_players(scratch, original));
    EXPECT_EQ(bytes(ACCOUNT_PATH), original[0].bytes);
    EXPECT_EQ(bytes(VAULT_PATH), original[1].bytes);
    EXPECT_FALSE(present(original[2].key));
    AtomicFileStore reopened(root, *this);
    ASSERT_TRUE(migrate_players(reopened, original));
    const PlayerFiles players(reopened);
    const StoreResult<AccountRecord> account = players.load_by_email(HERO.owner_email);
    ASSERT_TRUE(account);
    EXPECT_EQ(account.value()->account_name, "login");
    const StoreResult<CharacterRecord> character = players.load_character(HERO);
    ASSERT_TRUE(character);
    EXPECT_EQ(character.value()->persistent_id.value(), 65432u);
    EXPECT_EQ(character.value()->name, "Ada");
    const StoreResult<std::vector<CharacterStore::Summary>> index = players.scan_summaries();
    ASSERT_TRUE(index);
    ASSERT_EQ(index.value()->size(), 1u);
    EXPECT_EQ(index.value()->front().level, 47);
    EXPECT_EQ(index.value()->front().owner_email, HERO.owner_email);
    const StoreResult<ExploitHistory> history = players.load_history(HERO);
    ASSERT_TRUE(history);
    EXPECT_EQ(history.value()->entries.size(), 1u);
    const StoreResult<AccountRecord> capitalized = players.load_by_email("ANN.smith@example.com");
    ASSERT_FALSE(capitalized);
    EXPECT_EQ(*capitalized.error(), StoreError::INVALID_ARGUMENT);
    EXPECT_FALSE(players.load_character({ HERO.owner_email, "../Ada" }));
    EXPECT_TRUE(players.load_vault(HERO.owner_email, VaultStore::Side::LIGHT));
    EXPECT_FALSE(players.load_vault("login", VaultStore::Side::LIGHT));
    EXPECT_EQ(diagnostic.find("ann.smith"), std::string::npos);
}

TEST_F(PlayerStorage, KeepsNamesWindowsReservesOnlyWhereTheHostCan)
{
    constexpr CharacterKey DEVICE { "con.smith@example.com", "Aux" };
    AccountRecord account;
    account.account_name = "login";
    account.normalized_email = DEVICE.owner_email;
    account.characters = { "aux" };
    CharacterRecord character;
    character.name = DEVICE.name;
    character.persistent_id = rots::domain_ids::PersistentId { 65u };
    const auto save = [&](KeyRules rules) -> bool {
        AtomicFileStore scratch(root, *this, nullptr, rules);
        PlayerFiles players(scratch);
        const GuardResult guard = scratch.begin_write();
        EXPECT_TRUE(guard);
        TransactionGuard& batch = **guard.value();
        return players.save(batch, account)
            && players.save_character(batch, DEVICE.owner_email, character)
            && players.save_inventory(batch, DEVICE, { }) && batch.commit();
    };
    EXPECT_FALSE(save(KeyRules::PORTABLE));
    EXPECT_FALSE(present("accounts"));

    // Windows opens a device under these names, so no rule can allow them there.
    constexpr bool ON_WINDOWS = disk::path::preferred_separator == disk::path::value_type('\\');
    EXPECT_EQ(save(KeyRules::GAME_FOLDERS), !ON_WINDOWS);
    if (ON_WINDOWS) {
        return;
    }
    AtomicFileStore scratch(root, *this, nullptr, KeyRules::GAME_FOLDERS);
    const PlayerFiles players(scratch);
    EXPECT_TRUE(present("accounts/A-E/con.smith@example.com/aux.character.json"));
    EXPECT_TRUE(players.load_inventory(DEVICE));
    const StoreResult<std::vector<CharacterStore::Summary>> index = players.scan_summaries();
    ASSERT_TRUE(index);
    EXPECT_EQ(index.value()->size(), 1u);
}

TEST_F(PlayerStorage, ImportsNamesWindowsReservesTwiceWithTheSameResult)
{
    if (disk::path::preferred_separator == disk::path::value_type('\\')) {
        GTEST_SKIP() << "Windows cannot store these names";
    }
    const std::vector<SnapshotFile> snapshot {
        { "accounts/A-E/con.smith@example.com/account.json",
            R"({"version":1,"account_name":"login","normalized_email":"con.smith@example.com","characters":["aux"]})" },
        { "players/A-E/aux",
            "#player\nversion     1\nname        Aux\nidnum       65432\nlevel       47\nend\n" }
    };
    AtomicFileStore portable(root, *this);
    EXPECT_FALSE(migrate_players(portable, snapshot));
    EXPECT_FALSE(present("accounts"));

    AtomicFileStore scratch(root, *this, nullptr, KeyRules::GAME_FOLDERS);
    ASSERT_TRUE(migrate_players(scratch, snapshot));
    EXPECT_TRUE(migrate_players(scratch, snapshot));
    const PlayerFiles players(scratch);
    EXPECT_TRUE(players.load_character({ "con.smith@example.com", "Aux" }));
}

TEST_F(PlayerStorage, CreatesCharacterAndBothAssetsInOneBatchWithoutExposingPendingWrites)
{
    AtomicFileStore scratch(root, *this);
    PlayerFiles players(scratch);
    CharacterRecord character;
    character.name = "Ada";
    character.persistent_id = rots::domain_ids::PersistentId { 65u };
    const CharacterKey lower { HERO.owner_email, "ada" };
    const GuardResult guard = scratch.begin_write();
    ASSERT_TRUE(guard);
    TransactionGuard& batch = **guard.value();
    ASSERT_TRUE(players.save_character(batch, HERO.owner_email, character));
    ASSERT_TRUE(players.save_inventory(batch, lower, { }));
    ASSERT_TRUE(players.append(batch, lower, { ExploitEntry { } }));
    EXPECT_FALSE(players.load_character(HERO));
    EXPECT_FALSE(players.load_inventory(HERO));
    EXPECT_FALSE(players.load_history(HERO));
    ASSERT_TRUE(batch.commit());
    EXPECT_TRUE(players.load_character(HERO));
    EXPECT_TRUE(players.load_inventory(HERO));
    EXPECT_TRUE(players.load_history(HERO));
}

TEST_F(PlayerStorage, RejectsLateAssetsAfterDeletionAndAbortsOtherStagedWrites)
{
    AtomicFileStore scratch(root, *this);
    ASSERT_TRUE(migrate_players(scratch, fixture()));
    PlayerFiles players(scratch);
    const GuardResult erase = scratch.begin_write();
    ASSERT_TRUE(erase);
    ASSERT_TRUE(players.delete_character(**erase.value(), HERO, CharacterStore::Removal::ERASE));
    ASSERT_TRUE((*erase.value())->commit());
    for (const bool history : { true, false }) {
        SCOPED_TRACE(history);
        const GuardResult write = scratch.begin_write();
        ASSERT_TRUE(write);
        TransactionGuard& batch = **write.value();
        ASSERT_TRUE(scratch.stage(batch, "marker", "pending"));
        const auto stage_asset = [&]() -> StoreStatus {
            if (history) {
                return players.append(batch, HERO, { ExploitEntry { } });
            }
            return players.save_inventory(batch, HERO, { });
        };
        const StoreStatus result = stage_asset();
        ASSERT_FALSE(result);
        EXPECT_EQ(*result.error(), StoreError::NOT_FOUND);
        EXPECT_FALSE(batch.commit());
        EXPECT_FALSE(present("marker"));
    }
    EXPECT_FALSE(players.load_inventory(HERO));
    EXPECT_FALSE(players.load_history(HERO));
}

TEST_F(PlayerStorage, RejectsAssetsWithoutAMatchingReadableCharacter)
{
    AtomicFileStore scratch(root, *this);
    PlayerFiles players(scratch);
    CharacterRecord character;
    character.name = "Ada";
    character.persistent_id = rots::domain_ids::PersistentId { 65u };
    const GuardResult creation = scratch.begin_write();
    ASSERT_TRUE(creation);
    ASSERT_TRUE(players.save_character(**creation.value(), HERO.owner_email, character));
    const GuardResult separate = scratch.begin_write();
    ASSERT_TRUE(separate);
    EXPECT_FALSE(players.append(**separate.value(), HERO, { ExploitEntry { } }));
    EXPECT_FALSE((*separate.value())->commit());
    EXPECT_FALSE(players.save_inventory(**creation.value(), { "other@example.com", "Ada" }, { }));
    EXPECT_FALSE((*creation.value())->commit());
    EXPECT_FALSE(present("accounts"));
    ASSERT_TRUE(scratch.replace(PLAYER_PATH, "invalid", NEW_WITH_PARENTS));
    const GuardResult damaged = scratch.begin_write();
    ASSERT_TRUE(damaged);
    EXPECT_FALSE(players.save_inventory(**damaged.value(), HERO, { }));
    EXPECT_FALSE((*damaged.value())->commit());
}

TEST_F(PlayerStorage, AnUnsavedNameAndAStagedBackupCannotShareABatch)
{
    AtomicFileStore scratch(root, *this);
    PlayerFiles players(scratch);
    const char* const backup = "accounts/A-E/ann.smith@example.com/ada.migration.json";
    for (const bool backup_first : { false, true }) {
        const GuardResult guard = scratch.begin_write();
        ASSERT_TRUE(guard);
        TransactionGuard& batch = **guard.value();
        if (backup_first) {
            ASSERT_TRUE(scratch.stage(batch, backup, "backup", NEW_WITH_PARENTS));
            EXPECT_FALSE(players.reserve_unsaved(batch, HERO));
        } else {
            ASSERT_TRUE(players.reserve_unsaved(batch, HERO));
            EXPECT_FALSE(scratch.stage(batch, backup, "backup", NEW_WITH_PARENTS));
        }
        EXPECT_FALSE(batch.commit());
        EXPECT_FALSE(present(backup));
    }
}

TEST_F(PlayerStorage, BlocksNameReuseOverEachOrphanedAsset)
{
    AtomicFileStore scratch(root, *this);
    PlayerFiles players(scratch);
    CharacterRecord character;
    character.name = "Ada";
    character.persistent_id = rots::domain_ids::PersistentId { 66u };
    constexpr std::array<std::string_view, 3> ORPHAN_SUFFIXES {
        ".objects.json", ".exploits.json", ".migration.json"
    };
    for (const std::string_view suffix : ORPHAN_SUFFIXES) {
        SCOPED_TRACE(suffix);
        const std::string orphan = "accounts/A-E/ann.smith@example.com/ada" + std::string(suffix);
        ASSERT_TRUE(scratch.replace(orphan, "orphan", NEW_WITH_PARENTS));
        const GuardResult removal = scratch.begin_write();
        ASSERT_TRUE(removal);
        EXPECT_FALSE(players.reserve_unsaved(**removal.value(), HERO));
        EXPECT_FALSE((*removal.value())->commit());
        const GuardResult guard = scratch.begin_write();
        ASSERT_TRUE(guard);
        const StoreStatus saved = players.save_character(**guard.value(), HERO.owner_email, character);
        ASSERT_FALSE(saved);
        EXPECT_EQ(*saved.error(), StoreError::CONFLICT);
        EXPECT_FALSE((*guard.value())->commit());
        EXPECT_FALSE(present(PLAYER_PATH));
        EXPECT_EQ(bytes(orphan), "orphan");
        std::error_code error;
        ASSERT_TRUE(disk::remove(root / orphan, error));
    }
}

TEST_F(PlayerStorage, ArchivesReusedNamesSeparatelyWithoutInheritingOldAssets)
{
    AtomicFileStore scratch(root, *this);
    ASSERT_TRUE(migrate_players(scratch, fixture()));
    PlayerFiles players(scratch);
    const auto archive = [&]() -> void {
        const GuardResult guard = scratch.begin_write();
        ASSERT_TRUE(guard);
        ASSERT_TRUE(players.delete_character(
            **guard.value(), HERO, CharacterStore::Removal::ARCHIVE));
        ASSERT_TRUE((*guard.value())->commit());
    };
    const std::string first = bytes(PLAYER_PATH);
    ASSERT_NO_FATAL_FAILURE(archive());
    CharacterRecord character;
    character.name = "Ada";
    character.persistent_id = rots::domain_ids::PersistentId { 65433u };
    const GuardResult create = scratch.begin_write();
    ASSERT_TRUE(create);
    ASSERT_TRUE(players.save_character(**create.value(), HERO.owner_email, character));
    ASSERT_TRUE((*create.value())->commit());
    const std::string second = bytes(PLAYER_PATH);
    ASSERT_NO_FATAL_FAILURE(archive());
    EXPECT_EQ(bytes(disk::path("archive/65432") / PLAYER_PATH), first);
    EXPECT_EQ(bytes(disk::path("archive/65433") / PLAYER_PATH), second);
    EXPECT_TRUE(present("archive/65432/accounts/A-E/ann.smith@example.com/ada.exploits.json"));
    EXPECT_FALSE(present("archive/65433/accounts/A-E/ann.smith@example.com/ada.exploits.json"));
    EXPECT_FALSE(present(PLAYER_PATH));

    character.level = 9;
    const GuardResult restore = scratch.begin_write();
    ASSERT_TRUE(restore);
    ASSERT_TRUE(players.save_character(**restore.value(), HERO.owner_email, character));
    ASSERT_TRUE((*restore.value())->commit());
    const std::string updated = bytes(PLAYER_PATH);
    ASSERT_NE(updated, second);
    const GuardResult duplicate = scratch.begin_write();
    ASSERT_TRUE(duplicate);
    ASSERT_TRUE(
        players.delete_character(**duplicate.value(), HERO, CharacterStore::Removal::ARCHIVE));
    const StoreStatus rejected = (*duplicate.value())->commit();
    ASSERT_FALSE(rejected);
    EXPECT_EQ(*rejected.error(), StoreError::ALREADY_EXISTS);
    EXPECT_EQ(bytes(PLAYER_PATH), updated);
    EXPECT_EQ(bytes(disk::path("archive/65433") / PLAYER_PATH), second);
}

TEST_F(PlayerStorage, DistinguishesMissingRootsFromRecoveryAndKeepsFirstSavesQuiet)
{
    AtomicFileStore missing(root / "missing", *this);
    MigrationIssue issue { 3, MigrationIssue::Reason::INVALID_RECORD };
    const std::vector<SnapshotFile> source = fixture();
    const StoreStatus migration = migrate_players(missing, source, &issue);
    EXPECT_EQ(issue.position, 0u);
    EXPECT_EQ(issue.reason, MigrationIssue::Reason::NONE);
    ASSERT_FALSE(migration);
    EXPECT_EQ(*migration.error(), StoreError::NOT_FOUND);
    const StoreResult<rots::domain_ids::PersistentId> identity = allocate_player_id(missing);
    ASSERT_FALSE(identity);
    EXPECT_EQ(*identity.error(), StoreError::NOT_FOUND);
    EXPECT_FALSE(present("missing"));
    diagnostic.clear();
    AtomicFileStore scratch(root, *this);
    PlayerFiles players(scratch);
    ASSERT_TRUE(players.scan_summaries());
    AccountRecord account;
    account.normalized_email = HERO.owner_email;
    account.account_name = "login";
    CharacterRecord character;
    character.name = "Ada";
    character.persistent_id = rots::domain_ids::PersistentId { 65u };
    const GuardResult create = scratch.begin_write();
    ASSERT_TRUE(create);
    ASSERT_TRUE(players.save(**create.value(), account));
    ASSERT_TRUE(players.save_character(**create.value(), HERO.owner_email, character));
    ASSERT_TRUE((*create.value())->commit());
    EXPECT_TRUE(diagnostic.empty()) << diagnostic;
}

TEST_F(PlayerStorage, RefusesToAppendToAHistoryThatNamesAnUnissuedVictim)
{
    AtomicFileStore scratch(root, *this);
    ASSERT_TRUE(migrate_players(scratch, fixture()));
    PlayerFiles players(scratch);
    std::string original = bytes(EXPLOITS_PATH);
    const std::size_t position = original.find(R"("victim_id":0)");
    ASSERT_NE(position, original.npos);
    original.replace(position, 13, R"("victim_id":2147483648)");
    ASSERT_TRUE(scratch.replace(EXPLOITS_PATH, original));
    ASSERT_TRUE(players.load_history(HERO));
    const GuardResult guard = scratch.begin_write();
    ASSERT_TRUE(guard);
    const StoreStatus appended = players.append(**guard.value(), HERO, { ExploitEntry { } });
    ASSERT_FALSE(appended);
    EXPECT_EQ(*appended.error(), StoreError::CONFLICT);
    EXPECT_FALSE((*guard.value())->commit());
    EXPECT_EQ(bytes(EXPLOITS_PATH), original);
}

TEST_F(PlayerStorage, ReportsTheInputPositionAndReasonWithoutLoggingNames)
{
    AtomicFileStore scratch(root, *this);
    MigrationIssue issue;
    std::vector<SnapshotFile> snapshot = fixture();
    snapshot.push_back(snapshot.front());
    EXPECT_FALSE(migrate_players(scratch, snapshot, &issue));
    EXPECT_EQ(issue.position, 6u);
    EXPECT_EQ(issue.reason, MigrationIssue::Reason::DUPLICATE_KEY);
    snapshot.back() = { "players/ZZZ/private-marker", "deleted" };
    EXPECT_FALSE(migrate_players(scratch, snapshot, &issue));
    EXPECT_EQ(issue.position, 6u);
    EXPECT_EQ(issue.reason, MigrationIssue::Reason::UNCLAIMED);
    snapshot.back() = { "players/A-E/ada.47.1.65432.1700010000.0", "invalid" };
    EXPECT_FALSE(migrate_players(scratch, snapshot, &issue));
    EXPECT_EQ(issue.position, 6u);
    EXPECT_EQ(issue.reason, MigrationIssue::Reason::INVALID_RECORD);
    snapshot.back().bytes = snapshot[2].bytes;
    snapshot.back().key = "players/A-E/ada.47.1.65433.1700010000.0";
    EXPECT_FALSE(migrate_players(scratch, snapshot, &issue));
    EXPECT_EQ(issue.position, 6u);
    EXPECT_EQ(issue.reason, MigrationIssue::Reason::IDENTITY_CONFLICT);
    snapshot.pop_back();
    snapshot[1].bytes = "bad vault";
    EXPECT_FALSE(migrate_players(scratch, snapshot, &issue));
    EXPECT_EQ(issue.position, 2u);
    EXPECT_EQ(issue.reason, MigrationIssue::Reason::INVALID_RECORD);
    snapshot = fixture();
    snapshot[2].key = "players/A-E/missing";
    EXPECT_FALSE(migrate_players(scratch, snapshot, &issue));
    EXPECT_EQ(issue.position, 1u);
    EXPECT_EQ(issue.reason, MigrationIssue::Reason::MISSING_CHARACTER);
    EXPECT_FALSE(present("accounts"));
    EXPECT_FALSE(present("player-id"));
    EXPECT_EQ(diagnostic.find("private-marker"), diagnostic.npos);
    EXPECT_EQ(diagnostic.find("ann.smith"), diagnostic.npos);
    ASSERT_TRUE(migrate_players(scratch, fixture(), &issue));
    EXPECT_EQ(issue.position, 0u);
    EXPECT_EQ(issue.reason, MigrationIssue::Reason::NONE);
}

TEST_F(PlayerStorage, RejectsPaddedNamesBeforeImportAndResavesAcceptedCharacters)
{
    AtomicFileStore scratch(root, *this);
    std::vector<SnapshotFile> snapshot = fixture();
    std::string& text = snapshot[2].bytes;
    constexpr std::string_view NAME = "Ada";
    const std::size_t name_start = text.find(NAME);
    text.insert(name_start + NAME.size(), " ");
    EXPECT_FALSE(migrate_players(scratch, snapshot));
    EXPECT_FALSE(present(PLAYER_PATH));
    ASSERT_TRUE(migrate_players(scratch, fixture()));
    PlayerFiles players(scratch);
    const StoreResult<CharacterRecord> character = players.load_character(HERO);
    ASSERT_TRUE(character);
    const GuardResult guard = scratch.begin_write();
    ASSERT_TRUE(guard);
    TransactionGuard& batch = **guard.value();
    ASSERT_TRUE(players.save_character(batch, HERO.owner_email, *character.value()));
    ASSERT_TRUE(batch.commit());
    EXPECT_TRUE(players.load_character(HERO));
}

TEST_F(PlayerStorage, RejectsDuplicateAliasedMissingOrMixedInputsAndAConflictingDestination)
{
    AtomicFileStore scratch(root, *this);
    std::vector<SnapshotFile> snapshot = fixture();
    snapshot.push_back(snapshot.front());
    EXPECT_FALSE(migrate_players(scratch, snapshot));
    snapshot.back().key = "players/A-E/Ada";
    EXPECT_FALSE(migrate_players(scratch, snapshot));
    snapshot.back() = { "accounts/K-O/login.json", snapshot.front().bytes };
    EXPECT_FALSE(migrate_players(scratch, snapshot));
    snapshot.pop_back();
    snapshot[2].key = "players/A-E/other";
    EXPECT_FALSE(migrate_players(scratch, snapshot));
    EXPECT_FALSE(present("accounts"));
    ASSERT_TRUE(scratch.replace(ACCOUNT_PATH, "conflict", NEW_WITH_PARENTS));
    EXPECT_FALSE(migrate_players(scratch, fixture()));
    EXPECT_EQ(bytes(ACCOUNT_PATH), "conflict");
    EXPECT_FALSE(present(PLAYER_PATH));
    EXPECT_FALSE(present("player-id"));
}

TEST_F(PlayerStorage, RequiresManualRecoveryForInterruptedImportEvenIfRemainingFilesMatch)
{
    AtomicFileStore scratch(root, *this);
    const std::vector<SnapshotFile> source = fixture();
    ASSERT_TRUE(scratch.replace(ACCOUNT_PATH, source.front().bytes, NEW_WITH_PARENTS));
    std::error_code error;
    ASSERT_TRUE(disk::create_directory(root / ".rots-txn-player-id", error));
    const StoreStatus interrupted = migrate_players(scratch, source);
    ASSERT_FALSE(interrupted);
    EXPECT_EQ(*interrupted.error(), StoreError::RECOVERY_REQUIRED);
    ASSERT_TRUE(scratch.release_empty_reservation("player-id"));
    EXPECT_FALSE(migrate_players(scratch, source));
    EXPECT_FALSE(present("player-id"));
    EXPECT_EQ(bytes(ACCOUNT_PATH), source.front().bytes);
}

TEST_F(PlayerStorage, AllocatesAboveImportedReferencesAndNeverWrapsOrReseeds)
{
    AtomicFileStore scratch(root, *this);
    EXPECT_FALSE(allocate_player_id(scratch));
    std::vector<SnapshotFile> snapshot = fixture();
    snapshot[3] = { "accounts/A-E/ann.smith@example.com/ada.exploits.json",
        R"({"version":1,"records":[{"victim_id":18446744073709551613,"type":7,"chtime":"","victim_name":"","victim_level":0,"killer_level":0,"int_param":1}]})" };
    ASSERT_TRUE(migrate_players(scratch, snapshot));
    const StoreResult<rots::domain_ids::PersistentId> allocated = allocate_player_id(scratch);
    ASSERT_TRUE(allocated);
    EXPECT_EQ(allocated.value()->value(), UINT64_MAX - 1);
    AtomicFileStore restarted(root, *this);
    const StoreResult<rots::domain_ids::PersistentId> last = allocate_player_id(restarted);
    ASSERT_TRUE(last);
    EXPECT_EQ(last.value()->value(), UINT64_MAX);
    EXPECT_FALSE(allocate_player_id(scratch));
    EXPECT_FALSE(migrate_players(scratch, snapshot));
    ASSERT_TRUE(scratch.replace("player-id", "2147483647 8\n"));
    EXPECT_FALSE(allocate_player_id(restarted));
    EXPECT_EQ(bytes("player-id"), "2147483647 8\n");
}

TEST_F(PlayerStorage, RejectsTwoOwnersSharingAnIdentityAndKeepsTheLegacyRangeReserved)
{
    AtomicFileStore scratch(root, *this);
    std::vector<SnapshotFile> snapshot = fixture();
    snapshot.push_back({ "accounts/A-E/alt.json",
        R"({"version":1,"account_name":"alt","normalized_email":"u-ann.smith@example.com","characters":["Hero"]})" });
    snapshot.push_back({ "players/F-J/hero",
        "#player\nversion     1\nname        Hero\nidnum       65432\nend\n" });
    EXPECT_FALSE(migrate_players(scratch, snapshot));
    EXPECT_FALSE(present("player-id"));
    std::string& hero = snapshot.back().bytes;
    constexpr std::string_view SHARED_ID = "65432";
    const std::size_t id_start = hero.find(SHARED_ID);
    hero.replace(id_start, SHARED_ID.size(), "65433");
    ASSERT_TRUE(migrate_players(scratch, snapshot));
    const StoreResult<rots::domain_ids::PersistentId> identity = allocate_player_id(scratch);
    ASSERT_TRUE(identity);
    EXPECT_EQ(identity.value()->value(), 2147483648ULL);
    const PlayerFiles players(scratch);
    EXPECT_TRUE(players.load_by_email("u-ann.smith@example.com"));
    EXPECT_TRUE(players.load_by_email("ann.smith@example.com"));
}

TEST_F(PlayerStorage, KeepsPercentEscapesLiteralAndEnforcesTheMaximumEmailLength)
{
    AtomicFileStore scratch(root, *this);
    PlayerFiles players(scratch);
    const GuardResult guard = scratch.begin_write();
    ASSERT_TRUE(guard);
    AccountRecord account;
    account.account_name = "alpha";
    account.normalized_email = std::string(88, 'a') + "@example.org";
    ASSERT_EQ(account.normalized_email.size(), 100u);
    ASSERT_TRUE(players.save(**guard.value(), account));
    account.account_name = "beta";
    account.normalized_email = "a%2eb@example.com";
    ASSERT_TRUE(players.save(**guard.value(), account));
    account.account_name = "gamma";
    account.normalized_email = "a.b@example.com";
    ASSERT_TRUE(players.save(**guard.value(), account));
    ASSERT_TRUE((*guard.value())->commit());
    const StoreResult<std::vector<AccountRecord>> list = players.list_all();
    ASSERT_TRUE(list);
    EXPECT_EQ(list.value()->size(), 3u);
    EXPECT_TRUE(players.load_by_email("a%2eb@example.com"));
    EXPECT_FALSE(players.load_by_email(std::string(89, 'a') + "@example.org"));
}

TEST_F(PlayerStorage, StagesAllAssetsAndPrependsOneOrderedGroupWithoutOverwritingArchives)
{
    AtomicFileStore scratch(root, *this);
    ASSERT_TRUE(migrate_players(scratch, fixture()));
    PlayerFiles players(scratch);
    const GuardResult guard = scratch.begin_write();
    ASSERT_TRUE(guard);
    TransactionGuard& batch = **guard.value();
    InventoryBundleRecord inventory;
    inventory.gold = 92;
    ASSERT_TRUE(players.save_inventory(batch, HERO, inventory));
    BankVaultRecord vault;
    vault.coins = 54;
    ASSERT_TRUE(players.save_vault(batch, HERO.owner_email, VaultStore::Side::DARK, vault));
    ExploitEntry first;
    first.type = 4;
    ExploitEntry second;
    second.type = 9;
    ASSERT_TRUE(players.append(batch, HERO, { first, second }));
    const StoreResult<InventoryBundleRecord> prior_inventory = players.load_inventory(HERO);
    ASSERT_TRUE(prior_inventory);
    EXPECT_EQ(prior_inventory.value()->rent_code, 1);
    EXPECT_EQ(prior_inventory.value()->gold, 0);
    ASSERT_TRUE(batch.commit());
    const StoreResult<InventoryBundleRecord> saved = players.load_inventory(HERO);
    ASSERT_TRUE(saved);
    EXPECT_EQ(saved.value()->gold, 92);
    const StoreResult<BankVaultRecord> loaded = players.load_vault(HERO.owner_email, VaultStore::Side::DARK);
    ASSERT_TRUE(loaded);
    EXPECT_EQ(loaded.value()->coins, 54);
    const StoreResult<ExploitHistory> history = players.load_history(HERO);
    ASSERT_TRUE(history);
    ASSERT_EQ(history.value()->entries.size(), 3u);
    EXPECT_EQ(history.value()->entries[0].type, 4);
    EXPECT_EQ(history.value()->entries[1].type, 9);
    EXPECT_EQ(history.value()->entries[2].type, 0);
    const StoreResult<CharacterRecord> original = players.load_character(HERO);
    ASSERT_TRUE(original);
    const GuardResult archive = scratch.begin_write();
    ASSERT_TRUE(archive);
    ASSERT_TRUE(
        players.delete_character(**archive.value(), HERO, CharacterStore::Removal::ARCHIVE));
    ASSERT_TRUE((*archive.value())->commit());
    EXPECT_FALSE(players.load_character(HERO));
    EXPECT_FALSE(players.load_inventory(HERO));
    EXPECT_FALSE(players.load_history(HERO));
    EXPECT_TRUE(present("archive/65432/accounts/A-E/ann.smith@example.com/ada.migration.json"));
    const std::string prior = bytes(disk::path("archive/65432") / PLAYER_PATH);
    const GuardResult restore = scratch.begin_write();
    ASSERT_TRUE(restore);
    ASSERT_TRUE(players.save_character(**restore.value(), HERO.owner_email, *original.value()));
    ASSERT_TRUE((*restore.value())->commit());
    const GuardResult duplicate = scratch.begin_write();
    ASSERT_TRUE(duplicate);
    EXPECT_FALSE(
        players.delete_character(**duplicate.value(), HERO, CharacterStore::Removal::ARCHIVE));
    EXPECT_FALSE((*duplicate.value())->commit());
    EXPECT_EQ(bytes(PLAYER_PATH), prior);
    EXPECT_EQ(bytes(disk::path("archive/65432") / PLAYER_PATH), prior);
}

TEST_F(PlayerStorage, RenamesACharacterWithEveryByteOfItsOtherFiles)
{
    AtomicFileStore scratch(root, *this);
    ASSERT_TRUE(migrate_players(scratch, fixture()));
    PlayerFiles players(scratch);
    const std::string folder = "accounts/A-E/ann.smith@example.com/";
    const std::string history = R"({"later_field":"keep me","records":[],"version":1})";
    ASSERT_TRUE(scratch.replace(EXPLOITS_PATH, history));
    ASSERT_TRUE(scratch.replace(INVENTORY_PATH, "unreadable"));
    ASSERT_TRUE(scratch.replace(folder + "ada.migration.json", "opaque backup"));
    const StoreResult<CharacterRecord> loaded = players.load_character(HERO);
    ASSERT_TRUE(loaded);
    CharacterRecord renamed = *loaded.value();
    renamed.name = "Rob";

    const GuardResult guard = scratch.begin_write();
    ASSERT_TRUE(guard);
    TransactionGuard& batch = **guard.value();
    ASSERT_TRUE(players.rename_character(batch, HERO, renamed));
    EXPECT_EQ(bytes(EXPLOITS_PATH), history) << "Nothing may move before the commit";
    ASSERT_TRUE(batch.commit());
    EXPECT_EQ(bytes(folder + "rob.exploits.json"), history);
    EXPECT_EQ(bytes(folder + "rob.objects.json"), "unreadable");
    EXPECT_EQ(bytes(folder + "rob.migration.json"), "opaque backup");
    const StoreResult<CharacterRecord> moved = players.load_character({ HERO.owner_email, "rob" });
    ASSERT_TRUE(moved);
    EXPECT_EQ(moved.value()->name, "Rob");
    for (const std::string suffix : { "character", "objects", "exploits", "migration" }) {
        EXPECT_FALSE(present(folder + "ada." + suffix + ".json")) << suffix;
    }
}

TEST_F(PlayerStorage, RenamesACharacterWithNoOtherFiles)
{
    AtomicFileStore scratch(root, *this);
    ASSERT_TRUE(migrate_players(scratch, fixture()));
    PlayerFiles players(scratch);
    const std::string folder = "accounts/A-E/ann.smith@example.com/";
    std::error_code error;
    for (const std::string suffix : { "objects", "exploits", "migration" }) {
        disk::remove(root / (folder + "ada." + suffix + ".json"), error);
        ASSERT_FALSE(error) << error.message();
    }
    const StoreResult<CharacterRecord> loaded = players.load_character(HERO);
    ASSERT_TRUE(loaded);
    CharacterRecord renamed = *loaded.value();
    renamed.name = "Rob";
    const GuardResult guard = scratch.begin_write();
    ASSERT_TRUE(guard);
    ASSERT_TRUE(players.rename_character(**guard.value(), HERO, renamed));
    // The absent files are claimed, so a late save cannot leave one under the old name.
    EXPECT_FALSE(scratch.stage(**guard.value(), INVENTORY_PATH, "late"));
    const GuardResult retry = scratch.begin_write();
    ASSERT_TRUE(retry);
    ASSERT_TRUE(players.rename_character(**retry.value(), HERO, renamed));
    ASSERT_TRUE((*retry.value())->commit());
    EXPECT_TRUE(present(folder + "rob.character.json"));
    EXPECT_FALSE(present(folder + "rob.objects.json"));
    EXPECT_FALSE(present(PLAYER_PATH));
}

TEST_F(PlayerStorage, RefusesARenameThatWouldMixTwoCharacters)
{
    AtomicFileStore scratch(root, *this);
    ASSERT_TRUE(migrate_players(scratch, fixture()));
    PlayerFiles players(scratch);
    const StoreResult<CharacterRecord> loaded = players.load_character(HERO);
    ASSERT_TRUE(loaded);
    const CharacterRecord& saved = *loaded.value();
    const auto expect_refused = [&](CharacterKey key, const CharacterRecord& renamed, StoreError reason) -> void {
        const GuardResult guard = scratch.begin_write();
        ASSERT_TRUE(guard);
        const StoreStatus refused = players.rename_character(**guard.value(), key, renamed);
        ASSERT_FALSE(refused);
        EXPECT_EQ(*refused.error(), reason);
        const StoreStatus committed = (*guard.value())->commit();
        ASSERT_FALSE(committed);
        EXPECT_EQ(*committed.error(), StoreError::ABORTED);
    };
    CharacterRecord renamed = saved;
    renamed.name = "Rob";
    expect_refused({ HERO.owner_email, "Nobody" }, renamed, StoreError::NOT_FOUND);
    expect_refused(HERO, saved, StoreError::CONFLICT);
    renamed.persistent_id = rots::domain_ids::PersistentId { 66u };
    expect_refused(HERO, renamed, StoreError::CONFLICT);

    renamed.persistent_id = saved.persistent_id;
    renamed.name = "Not A Name";
    expect_refused(HERO, renamed, StoreError::INVALID_ARGUMENT);
    renamed.name = "Rob";
    const disk::path leftover = "accounts/A-E/ann.smith@example.com/rob.migration.json";
    ASSERT_TRUE(scratch.replace(leftover, "another character's"));
    expect_refused(HERO, renamed, StoreError::CONFLICT);
    EXPECT_EQ(bytes(leftover), "another character's");
    EXPECT_TRUE(present(PLAYER_PATH));
}

TEST_F(PlayerStorage, RefusesOrphanedOrConcurrentlyStagedArchiveAssets)
{
    AtomicFileStore scratch(root, *this);
    PlayerFiles players(scratch);
    CharacterRecord character;
    character.name = "Ada";
    character.persistent_id = rots::domain_ids::PersistentId { 65u };
    const GuardResult create = scratch.begin_write();
    ASSERT_TRUE(create);
    ASSERT_TRUE(players.save_character(**create.value(), HERO.owner_email, character));
    ASSERT_TRUE((*create.value())->commit());
    const GuardResult write = scratch.begin_write();
    ASSERT_TRUE(write);
    TransactionGuard& batch = **write.value();
    ASSERT_TRUE(players.delete_character(batch, HERO, CharacterStore::Removal::ARCHIVE));
    EXPECT_FALSE(scratch.stage(batch, ARCHIVED_INVENTORY_PATH, "stale", NEW_WITH_PARENTS));
    ASSERT_FALSE(batch.commit());
    ASSERT_TRUE(players.load_character(HERO));
    const GuardResult orphan = scratch.begin_write();
    ASSERT_TRUE(orphan);
    ASSERT_TRUE(scratch.stage(
        **orphan.value(), ARCHIVED_INVENTORY_PATH, "stale", NEW_WITH_PARENTS));
    ASSERT_TRUE((*orphan.value())->commit());
    const GuardResult archive = scratch.begin_write();
    ASSERT_TRUE(archive);
    EXPECT_FALSE(
        players.delete_character(**archive.value(), HERO, CharacterStore::Removal::ARCHIVE));
    EXPECT_FALSE((*archive.value())->commit());
    EXPECT_TRUE(players.load_character(HERO));
    EXPECT_EQ(bytes(ARCHIVED_INVENTORY_PATH), "stale");
    EXPECT_FALSE(present(disk::path("archive/65") / PLAYER_PATH));
}

TEST_F(PlayerStorage, AbortsTheBatchOnPreflightErrorsAndRejectsCorruptScans)
{
    AtomicFileStore scratch(root, *this);
    ASSERT_TRUE(migrate_players(scratch, fixture()));
    PlayerFiles players(scratch);
    const GuardResult guard = scratch.begin_write();
    ASSERT_TRUE(guard);
    TransactionGuard& batch = **guard.value();
    ASSERT_TRUE(players.save_inventory(batch, HERO, { }));
    BankVaultRecord invalid;
    invalid.coins = -1;
    EXPECT_FALSE(players.save_vault(batch, HERO.owner_email, VaultStore::Side::LIGHT, invalid));
    const StoreStatus refused = batch.commit();
    ASSERT_FALSE(refused);
    EXPECT_EQ(*refused.error(), StoreError::ABORTED);
    const StoreResult<InventoryBundleRecord> inventory = players.load_inventory(HERO);
    ASSERT_TRUE(inventory);
    EXPECT_EQ(inventory.value()->rent_code, 1);
    ASSERT_TRUE(scratch.replace(PLAYER_PATH, "bad"));
    EXPECT_FALSE(players.scan_summaries());
    EXPECT_TRUE(players.list_all());
    ASSERT_TRUE(scratch.replace(ACCOUNT_PATH, "bad"));
    EXPECT_FALSE(players.list_all());
}

TEST_F(PlayerStorage, SkipsOnlyAnAccountFolderThatIsCompletelyEmpty)
{
    AtomicFileStore scratch(root, *this);
    ASSERT_TRUE(migrate_players(scratch, fixture()));
    const PlayerFiles players(scratch);
    const disk::path folder = root / "accounts/A-E/bea@example.com";
    std::error_code error;
    ASSERT_TRUE(disk::create_directory(folder, error)) << error.message();
    const StoreResult<std::vector<AccountRecord>> accounts = players.list_all();
    ASSERT_TRUE(accounts);
    EXPECT_EQ(accounts.value()->size(), 1u);
    EXPECT_NE(diagnostic.find("empty account folder"), std::string::npos) << diagnostic;
    EXPECT_EQ(diagnostic.find("example.com"), std::string::npos) << diagnostic;
    EXPECT_TRUE(players.scan_summaries());

    // An unfinished write, a file and a folder each show that something was kept here.
    for (const std::string name : { ".rots-txn-account.json", "ada.character.json", "other" }) {
        SCOPED_TRACE(name);
        ASSERT_TRUE(disk::create_directory(folder / name, error)) << error.message();
        const StoreResult<std::vector<AccountRecord>> occupied = players.list_all();
        ASSERT_FALSE(occupied);
        EXPECT_EQ(*occupied.error(), StoreError::CORRUPT_DATA);
        const StoreResult<std::vector<CharacterStore::Summary>> summaries = players.scan_summaries();
        ASSERT_FALSE(summaries);
        EXPECT_EQ(*summaries.error(), StoreError::CORRUPT_DATA);
        ASSERT_TRUE(disk::remove(folder / name, error)) << error.message();
    }
    std::ofstream(folder / "ada.character.json") << "{}";
    EXPECT_FALSE(players.list_all());
}

TEST_F(PlayerStorage, ListsAccountsInEveryLetterFolderAndPassesOverUnrelatedFiles)
{
    AtomicFileStore scratch(root, *this);
    PlayerFiles players(scratch);
    const GuardResult guard = scratch.begin_write();
    ASSERT_TRUE(guard);
    for (const std::string name : { "ann", "finn", "kim", "pam", "una", "7up" }) {
        AccountRecord account;
        account.account_name = name;
        account.normalized_email = name + "@example.com";
        ASSERT_TRUE(players.save(**guard.value(), account));
    }
    ASSERT_TRUE((*guard.value())->commit());
    for (const char* const folder : { "A-E/ann", "F-J/finn", "K-O/kim", "P-T/pam", "U-Z/una", "ZZZ/7up" }) {
        EXPECT_TRUE(present("accounts/" + std::string(folder) + "@example.com/account.json")) << folder;
    }

    for (const char* const passed_over : { "accounts/notes.txt", "accounts/A-E/notes.txt",
             "accounts/A-E/.ann.json", "accounts/.old/ann.json" }) {
        ASSERT_TRUE(scratch.replace(passed_over, "unrelated", NEW_WITH_PARENTS)) << passed_over;
    }
    const StoreResult<std::vector<AccountRecord>> accounts = players.list_all();
    ASSERT_TRUE(accounts);
    EXPECT_EQ(accounts.value()->size(), 6u);
}

TEST_F(PlayerStorage, RefusesToListPastAnAccountInTheWrongPlace)
{
    AtomicFileStore scratch(root, *this);
    ASSERT_TRUE(migrate_players(scratch, fixture()));
    const PlayerFiles players(scratch);
    const std::string account = bytes(ACCOUNT_PATH);
    // An old record without a folder, one in another letter's folder, and one under another email.
    for (const char* const misplaced : { "accounts/K-O/login.json",
             "accounts/K-O/ann.smith@example.com/account.json",
             "accounts/K-O/kim@example.com/account.json" }) {
        SCOPED_TRACE(misplaced);
        ASSERT_TRUE(scratch.replace(misplaced, account, NEW_WITH_PARENTS));
        const StoreResult<std::vector<AccountRecord>> refused = players.list_all();
        ASSERT_FALSE(refused);
        EXPECT_EQ(*refused.error(), StoreError::CORRUPT_DATA);
        std::error_code error;
        disk::remove_all(root / "accounts/K-O", error);
        ASSERT_FALSE(error) << error.message();
        EXPECT_TRUE(players.list_all());
    }
}

// Starts with gear in a subfolder, which the account's link names.
class GearInASubfolder : public PlayerStorage {
protected:
    void SetUp() override
    {
        PlayerStorage::SetUp();
        ASSERT_FALSE(HasFatalFailure());
        scratch.emplace(root, *this);
        players.emplace(*scratch);
        ASSERT_TRUE(scratch->replace(
            ACCOUNT_PATH, account("old/ada.objects.json"), NEW_WITH_PARENTS));
        ASSERT_TRUE(scratch->replace(OLD_PATH, gear(15), NEW_WITH_PARENTS));
        character.name = "Ada";
        character.persistent_id = rots::domain_ids::PersistentId { 65u };
        const rots::persistence_codec::Result<std::string> encoded = rots::persistence_codec::encode_character(character);
        ASSERT_TRUE(encoded);
        ASSERT_TRUE(scratch->replace(PLAYER_PATH, *encoded.value(), NEW_WITH_PARENTS));
    }

    // Returns the record of an account whose character Ada keeps gear at this path.
    static std::string account(const std::string& object_path)
    {
        return R"({"version":1,"account_name":"login","normalized_email":"ann.smith@example.com","characters":["ada"],"character_links":[{"character_name":"ada","object_path":")"
            + object_path + R"("}]})";
    }

    // Returns a gear file holding this much gold.
    static std::string gear(int gold)
    {
        InventoryBundleRecord inventory;
        inventory.gold = gold;
        const rots::persistence_codec::Result<std::string> encoded = rots::persistence_codec::encode_inventory(inventory);
        EXPECT_TRUE(encoded);
        return *encoded.value();
    }

    // Opens a batch, applies change to it and returns the first failure, or the commit's result.
    template <class Change>
    StoreStatus apply(const Change& change)
    {
        const GuardResult guard = scratch->begin_write();
        EXPECT_TRUE(guard);
        const StoreStatus staged = change(**guard.value());
        if (!staged) {
            EXPECT_FALSE((*guard.value())->commit());
            return staged;
        }
        return (*guard.value())->commit();
    }

    // Expects a change to be refused as a conflict.
    static void expect_conflict(const StoreStatus& refused)
    {
        ASSERT_FALSE(refused);
        EXPECT_EQ(*refused.error(), StoreError::CONFLICT);
    }

    static constexpr std::string_view OLD_PATH = "accounts/A-E/ann.smith@example.com/old/ada.objects.json"; // Where the gear is.
    CharacterRecord character; // Ada, as stored.
    std::optional<AtomicFileStore> scratch; // Opened once the scratch folder exists.
    std::optional<PlayerFiles> players; // Under test.
};

TEST_F(GearInASubfolder, IsLoadedThereAndSavedAtTheUsualPath)
{
    StoreResult<InventoryBundleRecord> inventory = players->load_inventory(HERO);
    ASSERT_TRUE(inventory);
    InventoryBundleRecord changed = *inventory.value();
    EXPECT_EQ(changed.gold, 15);
    changed.gold = 27;
    ASSERT_TRUE(apply([&](TransactionGuard& batch) -> StoreStatus {
        return players->save_inventory(batch, HERO, changed);
    }));
    EXPECT_FALSE(present(OLD_PATH));
    EXPECT_TRUE(present(INVENTORY_PATH));
    const StoreResult<AccountRecord> owner = players->load_by_email(HERO.owner_email);
    ASSERT_TRUE(owner);
    EXPECT_EQ(owner.value()->character_links.front().object_path, "ada.objects.json");
    inventory = players->load_inventory(HERO);
    ASSERT_TRUE(inventory);
    EXPECT_EQ(inventory.value()->gold, 27);
}

// Blocks one file of the move at a time. The report then gives its place in the publishing order.
TEST_F(GearInASubfolder, IsRemovedOnlyAfterTheAccountNamesTheNewFile)
{
    const std::array<std::pair<std::string, std::string>, 3> order { {
        { "accounts/A-E/ann.smith@example.com/.rots-txn-ada.objects.json", "item=1 " },
        { "accounts/A-E/ann.smith@example.com/.rots-txn-account.json", "item=2 " },
        { "accounts/A-E/ann.smith@example.com/old/.rots-txn-ada.objects.json", "item=3 " },
    } };
    for (const std::pair<std::string, std::string>& step : order) {
        SCOPED_TRACE(step.first);
        std::error_code error;
        ASSERT_TRUE(disk::create_directory(root / step.first, error)) << error.message();
        diagnostic.clear();
        expect_conflict(apply([&](TransactionGuard& batch) -> StoreStatus {
            return players->save_inventory(batch, HERO, { });
        }));
        EXPECT_NE(diagnostic.find("storage reserve " + step.second), diagnostic.npos) << diagnostic;
        EXPECT_EQ(bytes(OLD_PATH), gear(15));
        ASSERT_TRUE(disk::remove(root / step.first, error)) << error.message();
    }
}

TEST_F(GearInASubfolder, LeavesAnotherCharactersGearAlone)
{
    constexpr std::string_view OTHER_PATH = "accounts/A-E/ann.smith@example.com/old/bea.objects.json";
    ASSERT_TRUE(scratch->replace(OTHER_PATH, gear(16)));
    ASSERT_TRUE(scratch->replace(ACCOUNT_PATH,
        R"({"version":1,"account_name":"login","normalized_email":"ann.smith@example.com","characters":["bea","ada"],"character_links":[{"character_name":"bea","object_path":"old/bea.objects.json"},{"character_name":"ada","object_path":"old/ada.objects.json"}]})"));
    ASSERT_TRUE(apply([&](TransactionGuard& batch) -> StoreStatus {
        return players->save_inventory(batch, HERO, { });
    }));
    const StoreResult<InventoryBundleRecord> other = players->load_inventory({ HERO.owner_email, "Bea" });
    ASSERT_TRUE(other);
    EXPECT_EQ(other.value()->gold, 16);
    EXPECT_TRUE(present(OTHER_PATH));
}

// Putting back an older copy of the account names a file that has since moved.
TEST_F(GearInASubfolder, IsFoundAtTheUsualPathWhenTheAccountNamesAMissingFile)
{
    ASSERT_TRUE(scratch->replace(INVENTORY_PATH, gear(16)));
    std::error_code error;
    ASSERT_TRUE(disk::remove(root / OLD_PATH, error)) << error.message();
    const StoreResult<InventoryBundleRecord> found = players->load_inventory(HERO);
    ASSERT_TRUE(found);
    EXPECT_EQ(found.value()->gold, 16);
    ASSERT_TRUE(apply([&](TransactionGuard& batch) -> StoreStatus {
        return players->save_inventory(batch, HERO, *found.value());
    }));
    const StoreResult<AccountRecord> owner = players->load_by_email(HERO.owner_email);
    ASSERT_TRUE(owner);
    EXPECT_EQ(owner.value()->character_links.front().object_path, "ada.objects.json");
}

TEST_F(GearInASubfolder, MovesToTheUsualPathInARename)
{
    character.name = "Rob";
    ASSERT_TRUE(apply([&](TransactionGuard& batch) -> StoreStatus {
        return players->rename_character(batch, HERO, character);
    }));
    EXPECT_EQ(bytes("accounts/A-E/ann.smith@example.com/rob.objects.json"), gear(15));
    EXPECT_FALSE(present(OLD_PATH));
}

TEST_F(GearInASubfolder, AnAccountCannotChangeItsPathAndLeaveItBehind)
{
    StoreResult<AccountRecord> owner = players->load_by_email(HERO.owner_email);
    ASSERT_TRUE(owner);
    AccountRecord repointed = *owner.value();
    repointed.character_links.front().object_path = "ada.objects.json";
    expect_conflict(apply([&](TransactionGuard& batch) -> StoreStatus {
        return players->save(batch, repointed);
    }));
    AccountRecord unlisted = *owner.value();
    unlisted.characters.clear();
    unlisted.character_links.clear();
    const auto unlist = [&](TransactionGuard& batch) -> StoreStatus { return players->save(batch, unlisted); };
    expect_conflict(apply(unlist));
    EXPECT_EQ(bytes(OLD_PATH), gear(15));
    EXPECT_TRUE(players->load_inventory(HERO));

    // Once the gear leaves in the same batch, the account no longer has to name it.
    ASSERT_TRUE(apply([&](TransactionGuard& batch) -> StoreStatus {
        const StoreStatus erased = players->delete_character(batch, HERO, CharacterStore::Removal::ERASE);
        if (!erased) {
            return erased;
        }
        return unlist(batch);
    }));
}

// The server writes the usual file before it removes the old one, so a crash can leave both.
TEST_F(GearInASubfolder, BothFilesLeaveWithADeletedCharacter)
{
    ASSERT_TRUE(scratch->replace(INVENTORY_PATH, gear(16)));
    ASSERT_TRUE(apply([&](TransactionGuard& batch) -> StoreStatus {
        return players->delete_character(batch, HERO, CharacterStore::Removal::ARCHIVE);
    }));
    EXPECT_FALSE(present(OLD_PATH));
    EXPECT_FALSE(present(INVENTORY_PATH));
    EXPECT_EQ(bytes(disk::path("archive/65") / OLD_PATH), gear(15));
    EXPECT_EQ(bytes(disk::path("archive/65") / INVENTORY_PATH), gear(16));
}

TEST_F(GearInASubfolder, BothFilesAreErasedWithTheirCharacter)
{
    ASSERT_TRUE(scratch->replace(INVENTORY_PATH, gear(16)));
    ASSERT_TRUE(apply([&](TransactionGuard& batch) -> StoreStatus {
        return players->delete_character(batch, HERO, CharacterStore::Removal::ERASE);
    }));
    EXPECT_FALSE(present(OLD_PATH));
    EXPECT_FALSE(present(INVENTORY_PATH));
    EXPECT_FALSE(present("archive"));
}

TEST_F(GearInASubfolder, WithBothFilesOnlyASaveDecidesWhichIsKept)
{
    ASSERT_TRUE(scratch->replace(INVENTORY_PATH, gear(16)));
    CharacterRecord renamed = character;
    renamed.name = "Rob";
    const auto rename = [&](TransactionGuard& batch) -> StoreStatus {
        return players->rename_character(batch, HERO, renamed);
    };
    expect_conflict(apply(rename));
    InventoryBundleRecord inventory;
    inventory.gold = 27;
    ASSERT_TRUE(apply([&](TransactionGuard& batch) -> StoreStatus {
        return players->save_inventory(batch, HERO, inventory);
    }));
    EXPECT_FALSE(present(OLD_PATH));
    ASSERT_TRUE(apply(rename));
    EXPECT_EQ(bytes("accounts/A-E/ann.smith@example.com/rob.objects.json"), gear(27));
}

TEST_F(GearInASubfolder, EitherFileBlocksANewCharacterOfThatName)
{
    std::error_code error;
    ASSERT_TRUE(disk::remove(root / PLAYER_PATH, error)) << error.message();
    for (const std::string_view leftover : { OLD_PATH, INVENTORY_PATH }) {
        SCOPED_TRACE(leftover);
        disk::remove(root / OLD_PATH, error);
        disk::remove(root / INVENTORY_PATH, error);
        ASSERT_TRUE(scratch->replace(leftover, gear(16)));
        expect_conflict(apply([&](TransactionGuard& batch) -> StoreStatus {
            return players->save_character(batch, HERO.owner_email, character);
        }));
        expect_conflict(apply([&](TransactionGuard& batch) -> StoreStatus {
            return players->reserve_unsaved(batch, HERO);
        }));
    }
}

TEST_F(GearInASubfolder, IsRefusedWhenTheAccountCannotSayWhereItIs)
{
    for (const std::string& record : { account("../ada.objects.json"), account("old/rob.objects.json"), std::string("damaged") }) {
        SCOPED_TRACE(record);
        ASSERT_TRUE(scratch->replace(ACCOUNT_PATH, record));
        const StoreResult<InventoryBundleRecord> loaded = players->load_inventory(HERO);
        ASSERT_FALSE(loaded);
        EXPECT_EQ(*loaded.error(), StoreError::CORRUPT_DATA);
        EXPECT_FALSE(apply([&](TransactionGuard& batch) -> StoreStatus {
            return players->save_inventory(batch, HERO, { });
        }));
        EXPECT_EQ(bytes(OLD_PATH), gear(15));
        EXPECT_FALSE(present(INVENTORY_PATH));
    }
}

TEST_F(PlayerStorage, RejectsDeletingAndStagingAssetsInOneBatchInEitherOrder)
{
    AtomicFileStore scratch(root, *this);
    PlayerFiles players(scratch);
    const GuardResult guard = scratch.begin_write();
    ASSERT_TRUE(guard);
    CharacterRecord character;
    character.name = "Ada";
    character.persistent_id = rots::domain_ids::PersistentId { 65u };
    ASSERT_TRUE(players.save_character(**guard.value(), HERO.owner_email, character));
    ASSERT_TRUE((*guard.value())->commit());
    for (const bool deleting_first : { true, false }) {
        SCOPED_TRACE(deleting_first);
        const GuardResult write = scratch.begin_write();
        ASSERT_TRUE(write);
        TransactionGuard& batch = **write.value();
        if (deleting_first) {
            EXPECT_TRUE(players.delete_character(batch, HERO, CharacterStore::Removal::ARCHIVE));
            EXPECT_FALSE(players.append(batch, HERO, { ExploitEntry { } }));
        } else {
            EXPECT_TRUE(players.save_inventory(batch, HERO, { }));
            EXPECT_FALSE(players.delete_character(batch, HERO, CharacterStore::Removal::ERASE));
        }
        EXPECT_FALSE(batch.commit());
        EXPECT_TRUE(players.load_character(HERO));
        EXPECT_FALSE(players.load_inventory(HERO));
        EXPECT_FALSE(players.load_history(HERO));
    }
}

TEST_F(PlayerStorage, RejectsUnissuedPlayerAndVictimIdsBeforeCommit)
{
    AtomicFileStore scratch(root, *this);
    ASSERT_TRUE(migrate_players(scratch, fixture()));
    PlayerFiles players(scratch);
    CharacterRecord character;
    character.name = "Hero";
    character.persistent_id = rots::domain_ids::PersistentId { 2147483648ULL };
    const GuardResult guard = scratch.begin_write();
    ASSERT_TRUE(guard);
    EXPECT_FALSE(players.save_character(**guard.value(), HERO.owner_email, character));
    EXPECT_FALSE((*guard.value())->commit());
    ExploitEntry event;
    event.victim = character.persistent_id;
    const GuardResult attempt = scratch.begin_write();
    ASSERT_TRUE(attempt);
    EXPECT_FALSE(players.append(**attempt.value(), HERO, { event }));
    EXPECT_FALSE((*attempt.value())->commit());
    const StoreResult<rots::domain_ids::PersistentId> issued = allocate_player_id(scratch);
    ASSERT_TRUE(issued);
    EXPECT_EQ(*issued.value(), character.persistent_id);
    const GuardResult write = scratch.begin_write();
    ASSERT_TRUE(write);
    ASSERT_TRUE(players.save_character(**write.value(), HERO.owner_email, character));
    ASSERT_TRUE(players.append(**write.value(), HERO, { event }));
    EXPECT_TRUE((*write.value())->commit());
}

TEST_F(PlayerStorage, RejectsUnownedLinksImportsBinaryInventoryAsSchemaOneAndScansPastForeignFiles)
{
    AtomicFileStore scratch(root, *this);
    std::vector<SnapshotFile> snapshot = fixture();
    std::string& account = snapshot.front().bytes;
    account
        = R"({"version":1,"account_name":"login","normalized_email":"ann.smith@example.com","characters":[],"character_links":[{"character_name":"ada"}]})";
    EXPECT_FALSE(migrate_players(scratch, snapshot));
    EXPECT_FALSE(present("accounts"));
    snapshot = fixture();
    // Header, one object record whose prototype -17 ends the list, 22 board points, blank alias.
    std::string binary(48 + 56 + 44 + 20, '\0');
    binary[48] = static_cast<char>(239);
    binary[49] = static_cast<char>(255);
    snapshot.push_back({ "plrobjs/A-E/ada.obj", binary });
    ASSERT_TRUE(migrate_players(scratch, snapshot));
    const PlayerFiles players(scratch);
    const StoreResult<InventoryBundleRecord> inventory = players.load_inventory(HERO);
    ASSERT_TRUE(inventory);
    EXPECT_EQ(inventory.value()->schema_version, 1u);
    ASSERT_TRUE(scratch.replace(
        "accounts/A-E/ann.smith@example.com/                    a", "extension"));
    EXPECT_TRUE(players.scan_summaries());
    ASSERT_TRUE(scratch.replace("accounts/A-E/ann.smith@example.com/other.character.json", "bad"));
    EXPECT_FALSE(players.scan_summaries());
}

TEST_F(PlayerStorage, ResolvesOnlyValidatedObjectSubdirectoriesFromSnapshotKeys)
{
    AtomicFileStore scratch(root, *this);
    std::vector<SnapshotFile> snapshot = fixture();
    snapshot.front().bytes
        = R"({"version":1,"account_name":"login","normalized_email":"ann.smith@example.com","characters":["ada"],"character_links":[{"character_name":"ada","object_path":"../ada.objects.json"}]})";
    EXPECT_FALSE(migrate_players(scratch, snapshot));
    std::string& source = snapshot.front().bytes;
    constexpr std::string_view PARENT = "../";
    const std::size_t parent_start = source.find(PARENT);
    source.replace(parent_start, PARENT.size(), "old/");
    snapshot.push_back({ "accounts/A-E/ann.smith@example.com/old/ada.objects.json",
        R"({"version":2,"rent":{"gold":15},"objects":[],"board_points":[0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0],"aliases":[],"followers":[]})" });
    ASSERT_TRUE(migrate_players(scratch, snapshot));
    EXPECT_TRUE(migrate_players(scratch, snapshot)) << "A second import finds the subfolder's file";
    const PlayerFiles players(scratch);
    const StoreResult<InventoryBundleRecord> inventory = players.load_inventory(HERO);
    ASSERT_TRUE(inventory);
    EXPECT_EQ(inventory.value()->schema_version, 2u);
    EXPECT_EQ(inventory.value()->gold, 15);
}

TEST_F(PlayerStorage, RejectsHostContinuationsThatCouldOverrideSavedFields)
{
    constexpr std::array<std::string_view, 5> CONTINUATIONS {
        "name", "idnum", "level", "name\v", "idnum\f"
    };
    for (const std::string_view continuation : CONTINUATIONS) {
        SCOPED_TRACE(continuation);
        AtomicFileStore scratch(root, *this);
        std::vector<SnapshotFile> snapshot = fixture();
        std::string& player = snapshot[2].bytes;
        const std::size_t terminator = player.find("end");
        player.insert(terminator, "host        example\n" + std::string(continuation) + "\n");
        EXPECT_FALSE(migrate_players(scratch, snapshot));
        EXPECT_FALSE(present("accounts"));
        EXPECT_FALSE(present("player-id"));
    }
}

TEST_F(PlayerStorage, RejectsAffectBitsThatWouldBeLostBeforePublishingAnyFiles)
{
    AtomicFileStore scratch(root, *this);
    // Each value sets an affect bit the JSON record has no name for.
    constexpr std::array<std::string_view, 2> UNMAPPED_FLAGS { "268435464", "16384" };
    for (const std::string_view flags : UNMAPPED_FLAGS) {
        SCOPED_TRACE(flags);
        std::vector<SnapshotFile> snapshot = fixture();
        std::string& player = snapshot[2].bytes;
        const std::size_t terminator = player.find("end");
        player.insert(terminator, "affect      0 5 10 0 0 " + std::string(flags) + "\n");
        EXPECT_FALSE(migrate_players(scratch, snapshot));
        EXPECT_FALSE(present("accounts"));
        EXPECT_FALSE(present("player-id"));
    }
}

TEST_F(PlayerStorage, RejectsVersionedIdsThatDisagreeWithTheRecordOrExceedLegacyRange)
{
    AtomicFileStore scratch(root, *this);
    const std::vector<std::string> invalid_ids {
        "65433", "0", "2147483648", "999999999999999999999999999999",
        // The zero-padded ID pushes the file name past the 79 bytes the legacy index reads.
        std::string(66, '0') + "65432"
    };
    for (const std::string& identifier : invalid_ids) {
        std::vector<SnapshotFile> snapshot = fixture();
        snapshot[2].key += ".47.1." + identifier + ".1700010000.0";
        EXPECT_FALSE(migrate_players(scratch, snapshot)) << identifier;
        EXPECT_FALSE(present("accounts"));
        EXPECT_FALSE(present("player-id"));
    }
}

TEST_F(PlayerStorage, RejectsVersionedNamesWithoutFiveNumbers)
{
    AtomicFileStore scratch(root, *this);
    constexpr std::array<std::string_view, 8> INVALID_VERSIONS {
        "..1.65432.17.0", ".47.1..17.0", ".47.1.65432.17.", ".x.y.65432.z.w",
        ".47.1.65432.17", ".47.1.65432.17.0.0", ".47.1.65432.17.-1",
        ".47/ada.47.1.65432.17.0"
    };
    for (const std::string_view version : INVALID_VERSIONS) {
        std::vector<SnapshotFile> snapshot = fixture();
        snapshot[2].key.append(version);
        EXPECT_FALSE(migrate_players(scratch, snapshot)) << version;
        EXPECT_FALSE(present("accounts")) << version;
    }

    std::vector<SnapshotFile> snapshot = fixture();
    snapshot[2].key += ".47.1.0065432.17.0";
    EXPECT_TRUE(migrate_players(scratch, snapshot));
}

TEST_F(PlayerStorage, PreservesOriginalInventoryWhenAMoveExceedsTheDocumentDepthLimit)
{
    AtomicFileStore scratch(root, *this);
    ASSERT_TRUE(migrate_players(scratch, fixture()));
    PlayerFiles players(scratch);
    InventoryBundleRecord bundle;
    bundle.objects.emplace_back();
    bundle.followers.emplace_back();
    {
        const GuardResult guard = scratch.begin_write();
        ASSERT_TRUE(guard);
        TransactionGuard& batch = **guard.value();
        ASSERT_TRUE(players.save_inventory(batch, HERO, bundle));
        ASSERT_TRUE(batch.commit());
    }
    std::string original = bytes(INVENTORY_PATH);
    const std::size_t position = original.find(R"("timer":)");
    ASSERT_NE(position, original.npos);
    // These arrays just fit the codec's depth limit here, and exceed it two levels down in a
    // follower.
    original.insert(
        position, R"("extension":)" + std::string(45, '[') + "0" + std::string(45, ']') + ",");
    std::ofstream(root / INVENTORY_PATH, std::ios::binary) << original;
    const StoreResult<InventoryBundleRecord> loaded = players.load_inventory(HERO);
    ASSERT_TRUE(loaded);
    InventoryBundleRecord edited = *loaded.value();
    edited.followers.front().objects.swap(edited.objects);
    const GuardResult guard = scratch.begin_write();
    ASSERT_TRUE(guard);
    TransactionGuard& batch = **guard.value();
    EXPECT_FALSE(players.save_inventory(batch, HERO, edited));
    EXPECT_FALSE(batch.commit());
    EXPECT_EQ(bytes(INVENTORY_PATH), original);
}

TEST_F(PlayerStorage, SelectsOneVersionedSaveAheadOfTheStaleFlatFile)
{
    AtomicFileStore scratch(root, *this);
    std::vector<SnapshotFile> snapshot = fixture();
    SnapshotFile current = snapshot[2];
    current.key += ".47.1.65432.1700010000.0";
    {
        std::string& stale = snapshot[2].bytes;
        constexpr std::string_view LEVEL = "47";
        const std::size_t level_start = stale.find(LEVEL);
        stale.replace(level_start, LEVEL.size(), "15");
    }

    snapshot.push_back(current);
    current.key += "1";
    snapshot.push_back(current);
    EXPECT_FALSE(migrate_players(scratch, snapshot));
    EXPECT_FALSE(present("accounts"));
    snapshot.pop_back();
    ASSERT_TRUE(migrate_players(scratch, snapshot));
    const PlayerFiles players(scratch);
    const StoreResult<CharacterRecord> record = players.load_character(HERO);
    ASSERT_TRUE(record);
    EXPECT_EQ(record.value()->level, 47);
    EXPECT_NE(snapshot[2].bytes.find("level       15"), std::string::npos);
}

TEST_F(PlayerStorage, RefusesToReplaceAnotherOwnersCredentialsOrUnreadableRecords)
{
    AtomicFileStore missing(root / "not-created", *this);
    const PlayerFiles rootless(missing);
    EXPECT_FALSE(rootless.list_all());
    AtomicFileStore scratch(root, *this);
    PlayerFiles players(scratch);
    EXPECT_TRUE(players.list_all());
    ASSERT_TRUE(migrate_players(scratch, fixture()));
    const std::string original = bytes(ACCOUNT_PATH);
    AccountRecord replacement;
    replacement.account_name = "impostor";
    replacement.normalized_email = HERO.owner_email;
    replacement.password_hash = "test";
    const GuardResult write = scratch.begin_write();
    ASSERT_TRUE(write);
    EXPECT_FALSE(players.save(**write.value(), replacement));
    EXPECT_FALSE((*write.value())->commit());
    EXPECT_EQ(bytes(ACCOUNT_PATH), original);
    ASSERT_TRUE(scratch.replace(ACCOUNT_PATH, "broken"));
    const GuardResult again = scratch.begin_write();
    ASSERT_TRUE(again);
    EXPECT_FALSE(players.save(**again.value(), replacement));
    EXPECT_FALSE((*again.value())->commit());
    EXPECT_EQ(bytes(ACCOUNT_PATH), "broken");
}

TEST_F(PlayerStorage, RejectsCharacterMaskOverflowBeforePublishingAnAccount)
{
    AtomicFileStore original(root, *this);
    std::vector<SnapshotFile> snapshot = fixture();
    ASSERT_TRUE(migrate_players(original, snapshot));
    snapshot[2].key = "accounts/A-E/ann.smith@example.com/ada.character.json";
    snapshot[2].bytes = bytes(PLAYER_PATH);
    std::error_code error;
    const disk::path destination = root / "another";
    ASSERT_TRUE(disk::create_directory(destination, error));
    AtomicFileStore scratch(destination, *this);
    for (const char* key : { R"("color_mask":)", R"("will_teach":)" }) {
        SCOPED_TRACE(key);
        std::vector<SnapshotFile> changed = snapshot;
        std::string& data = changed[2].bytes;
        const std::size_t position = data.find(key);
        ASSERT_NE(position, data.npos);
        data.replace(position + std::string_view(key).size(), 1, "2147483648");
        EXPECT_FALSE(migrate_players(scratch, changed));
        EXPECT_FALSE(present("another/accounts"));
        EXPECT_FALSE(present("another/player-id"));
    }
    ASSERT_TRUE(migrate_players(scratch, snapshot));
}

TEST_F(PlayerStorage, RejectsUnrepresentableVaultBalancesBeforePublication)
{
    AtomicFileStore scratch(root, *this);
    std::vector<SnapshotFile> snapshot = fixture();
    snapshot[1].bytes = R"({"version":1,"coins":2147483648,"slots":[]})";
    EXPECT_FALSE(migrate_players(scratch, snapshot));
    EXPECT_FALSE(present("accounts"));
    EXPECT_FALSE(present("player-id"));
}

TEST_F(PlayerStorage, SeedsTheAllocatorFromVaultItemsAndChecksFollowerAndOwnerReferences)
{
    AtomicFileStore scratch(root, *this);
    std::vector<SnapshotFile> snapshot = fixture();
    snapshot[1].bytes
        = R"({"version":1,"coins":1,"slots":[{"deposited":1,"objects":[{"item_number":1122,"values":[0,0,0,0,-65432],"weight":1,"timer":0,"wear_pos":0,"loaded_by":9223372036854775808,"extra_flags":-65432,"bitvector":0,"affects":[{"location":0,"modifier":0},{"location":0,"modifier":0}]}]}]})";
    ASSERT_TRUE(migrate_players(scratch, snapshot));
    EXPECT_EQ(bytes(VAULT_PATH), snapshot[1].bytes);
    PlayerFiles players(scratch);
    const StoreResult<rots::domain_ids::PersistentId> allocated = allocate_player_id(scratch);
    ASSERT_TRUE(allocated);
    EXPECT_EQ(allocated.value()->value(), 9223372036854775809ULL);
    const auto unissued = rots::domain_ids::PersistentId { UINT64_MAX };
    InventoryBundleRecord inventory;
    inventory.followers.emplace_back().objects.emplace_back().loaded_by = unissued;
    const GuardResult inventory_write = scratch.begin_write();
    ASSERT_TRUE(inventory_write);
    EXPECT_FALSE(players.save_inventory(**inventory_write.value(), HERO, inventory));
    const StoreResult<CharacterRecord> loaded = players.load_character(HERO);
    ASSERT_TRUE(loaded);
    CharacterRecord character = *loaded.value();
    character.owner = unissued;
    const GuardResult player_write = scratch.begin_write();
    ASSERT_TRUE(player_write);
    EXPECT_FALSE(players.save_character(**player_write.value(), HERO.owner_email, character));
}
} // namespace
