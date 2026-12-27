#include "rots/storage_fs/player_files.h"
#include "rots/persistence_codec/player_codec.h"
#include "rots/storage_fs/player_id_counter.h"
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
// Where the game and the storage both remember the highest player ID.
constexpr std::string_view RECORD_PATH = PlayerIdCounter::RECORD_PATH;
// The counter file the storage kept before it shared the game's.
constexpr std::string_view OLD_COUNTER_PATH = "player-id";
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
    const StoreResult<CharacterStore::CharacterScan> index = players.scan_characters();
    ASSERT_TRUE(index);
    ASSERT_EQ(index.value()->characters.size(), 1u);
    EXPECT_EQ(index.value()->characters.front().level, 47);
    EXPECT_EQ(index.value()->characters.front().owner_email, HERO.owner_email);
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
    const StoreResult<CharacterStore::CharacterScan> index = players.scan_characters();
    ASSERT_TRUE(index);
    EXPECT_EQ(index.value()->characters.size(), 1u);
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
    const StoreResult<rots::domain_ids::PersistentId> identity = PlayerIdCounter(missing).allocate();
    ASSERT_FALSE(identity);
    EXPECT_EQ(*identity.error(), StoreError::NOT_FOUND);
    EXPECT_FALSE(present("missing"));
    diagnostic.clear();
    AtomicFileStore scratch(root, *this);
    PlayerFiles players(scratch);
    ASSERT_TRUE(players.scan_characters());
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

TEST_F(PlayerStorage, RefusesToAppendToAHistoryThatNamesAVictimTheServerCannotHold)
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
    EXPECT_FALSE(present(RECORD_PATH));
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
    EXPECT_FALSE(present(RECORD_PATH));
}

TEST_F(PlayerStorage, RequiresManualRecoveryForInterruptedImportEvenIfRemainingFilesMatch)
{
    AtomicFileStore scratch(root, *this);
    const std::vector<SnapshotFile> source = fixture();
    ASSERT_TRUE(scratch.replace(ACCOUNT_PATH, source.front().bytes, NEW_WITH_PARENTS));
    std::error_code error;
    ASSERT_TRUE(disk::create_directories(root / "misc/.rots-txn-highest_player_id", error));
    const StoreStatus interrupted = migrate_players(scratch, source);
    ASSERT_FALSE(interrupted);
    EXPECT_EQ(*interrupted.error(), StoreError::RECOVERY_REQUIRED);
    ASSERT_TRUE(scratch.release_empty_reservation(RECORD_PATH));
    EXPECT_FALSE(migrate_players(scratch, source));
    // Without the empty folder too, everything left matches.
    ASSERT_TRUE(disk::remove(root / "misc", error)) << error.message();
    const StoreStatus incomplete = migrate_players(scratch, source);
    ASSERT_FALSE(incomplete);
    EXPECT_EQ(*incomplete.error(), StoreError::CONFLICT);
    EXPECT_FALSE(present(RECORD_PATH));
    EXPECT_EQ(bytes(ACCOUNT_PATH), source.front().bytes);
}

TEST_F(PlayerStorage, AllocatesAboveImportedReferencesUpToTheLimitAndNeverReseeds)
{
    AtomicFileStore scratch(root, *this);
    PlayerIdCounter counter(scratch);
    const StoreResult<rots::domain_ids::PersistentId> too_early = counter.allocate();
    ASSERT_FALSE(too_early);
    EXPECT_EQ(*too_early.error(), StoreError::NOT_FOUND);
    std::vector<SnapshotFile> snapshot = fixture();
    snapshot[3] = { "accounts/A-E/ann.smith@example.com/ada.exploits.json",
        R"({"version":1,"records":[{"victim_id":2147483644,"type":7,"chtime":"","victim_name":"","victim_level":0,"killer_level":0,"int_param":1}]})" };
    ASSERT_TRUE(migrate_players(scratch, snapshot));
    const StoreResult<rots::domain_ids::PersistentId> allocated = counter.allocate();
    ASSERT_TRUE(allocated);
    EXPECT_EQ(allocated.value()->value(), HIGHEST_PLAYER_ID - 1);
    AtomicFileStore restarted(root, *this);
    PlayerIdCounter restarted_counter(restarted);
    const StoreResult<rots::domain_ids::PersistentId> last = restarted_counter.allocate();
    ASSERT_TRUE(last);
    EXPECT_EQ(last.value()->value(), HIGHEST_PLAYER_ID);
    const StoreResult<rots::domain_ids::PersistentId> none_left = counter.allocate();
    ASSERT_FALSE(none_left);
    EXPECT_EQ(*none_left.error(), StoreError::CONFLICT);
    const StoreStatus reimported = migrate_players(scratch, snapshot);
    ASSERT_FALSE(reimported);
    EXPECT_EQ(*reimported.error(), StoreError::CONFLICT);
    EXPECT_EQ(bytes(RECORD_PATH), "2147483646\n");
    ASSERT_TRUE(scratch.replace(RECORD_PATH, "2147483645 8\n"));
    const StoreResult<rots::domain_ids::PersistentId> damaged = restarted_counter.allocate();
    ASSERT_FALSE(damaged);
    EXPECT_EQ(*damaged.error(), StoreError::CORRUPT_DATA);
    EXPECT_EQ(bytes(RECORD_PATH), "2147483645 8\n");
}

TEST_F(PlayerStorage, RejectsTwoOwnersSharingAnIdentityAndCountsTheCharactersOfBoth)
{
    AtomicFileStore scratch(root, *this);
    std::vector<SnapshotFile> snapshot = fixture();
    snapshot.push_back({ "accounts/A-E/alt.json",
        R"({"version":1,"account_name":"alt","normalized_email":"u-ann.smith@example.com","characters":["Hero"]})" });
    snapshot.push_back({ "players/F-J/hero",
        "#player\nversion     1\nname        Hero\nidnum       65432\nend\n" });
    EXPECT_FALSE(migrate_players(scratch, snapshot));
    EXPECT_FALSE(present(RECORD_PATH));
    std::string& hero = snapshot.back().bytes;
    constexpr std::string_view SHARED_ID = "65432";
    const std::size_t id_start = hero.find(SHARED_ID);
    hero.replace(id_start, SHARED_ID.size(), "65433");
    ASSERT_TRUE(migrate_players(scratch, snapshot));
    const StoreResult<rots::domain_ids::PersistentId> identity = PlayerIdCounter(scratch).allocate();
    ASSERT_TRUE(identity);
    EXPECT_EQ(identity.value()->value(), 65434u);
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
    const StoreResult<AccountStore::AccountScan> list = players.scan_accounts();
    ASSERT_TRUE(list);
    EXPECT_EQ(list.value()->accounts.size(), 3u);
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

TEST_F(PlayerStorage, AbortsTheBatchOnPreflightErrorsAndScansPastCorruptRecords)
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
    const StoreResult<CharacterStore::CharacterScan> characters = players.scan_characters();
    ASSERT_TRUE(characters);
    EXPECT_TRUE(characters.value()->characters.empty());
    ASSERT_EQ(characters.value()->problems.size(), 1u);
    EXPECT_EQ(characters.value()->problems.front().kind, ScanProblem::Kind::DAMAGED_CHARACTER);
    const StoreResult<AccountStore::AccountScan> healthy = players.scan_accounts();
    ASSERT_TRUE(healthy);
    EXPECT_EQ(healthy.value()->accounts.size(), 1u);
    EXPECT_TRUE(healthy.value()->problems.empty());

    ASSERT_TRUE(scratch.replace(ACCOUNT_PATH, "bad"));
    const StoreResult<AccountStore::AccountScan> damaged = players.scan_accounts();
    ASSERT_TRUE(damaged);
    EXPECT_TRUE(damaged.value()->accounts.empty());
    ASSERT_EQ(damaged.value()->problems.size(), 1u);
    EXPECT_EQ(damaged.value()->problems.front().kind, ScanProblem::Kind::DAMAGED_ACCOUNT);
}

// Expects both scans to carry on with one healthy account, and one other folder to be reported as an
// account without a record.
void expect_no_account_record(const PlayerFiles& players)
{
    const StoreResult<AccountStore::AccountScan> accounts = players.scan_accounts();
    ASSERT_TRUE(accounts);
    EXPECT_EQ(accounts.value()->accounts.size(), 1u);
    ASSERT_EQ(accounts.value()->problems.size(), 1u);
    EXPECT_EQ(accounts.value()->problems.front().kind, ScanProblem::Kind::ACCOUNT_WITHOUT_RECORD);
    const StoreResult<CharacterStore::CharacterScan> characters = players.scan_characters();
    ASSERT_TRUE(characters);
    EXPECT_EQ(characters.value()->characters.size(), 1u);
}

TEST_F(PlayerStorage, SkipsOnlyAnAccountFolderThatIsCompletelyEmpty)
{
    AtomicFileStore scratch(root, *this);
    ASSERT_TRUE(migrate_players(scratch, fixture()));
    const PlayerFiles players(scratch);
    const disk::path folder = root / "accounts/A-E/bea@example.com";
    std::error_code error;
    ASSERT_TRUE(disk::create_directory(folder, error)) << error.message();
    const StoreResult<AccountStore::AccountScan> accounts = players.scan_accounts();
    ASSERT_TRUE(accounts);
    EXPECT_EQ(accounts.value()->accounts.size(), 1u);
    EXPECT_TRUE(accounts.value()->problems.empty());
    EXPECT_NE(diagnostic.find("empty account folder"), std::string::npos) << diagnostic;
    EXPECT_EQ(diagnostic.find("example.com"), std::string::npos) << diagnostic;
    EXPECT_TRUE(players.scan_characters());

    // An unfinished write, a file and a folder each show that something was kept here.
    for (const std::string name : { ".rots-txn-account.json", "ada.character.json", "other" }) {
        SCOPED_TRACE(name);
        ASSERT_TRUE(disk::create_directory(folder / name, error)) << error.message();
        expect_no_account_record(players);
        ASSERT_TRUE(disk::remove(folder / name, error)) << error.message();
    }
    std::ofstream(folder / "ada.character.json") << "{}";
    expect_no_account_record(players);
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
    const StoreResult<AccountStore::AccountScan> accounts = players.scan_accounts();
    ASSERT_TRUE(accounts);
    EXPECT_EQ(accounts.value()->accounts.size(), 6u);
}

TEST_F(PlayerStorage, ListsPastAnAccountInTheWrongPlaceAndReportsIt)
{
    AtomicFileStore scratch(root, *this);
    ASSERT_TRUE(migrate_players(scratch, fixture()));
    const PlayerFiles players(scratch);
    const std::string account = bytes(ACCOUNT_PATH);
    // An old record without a folder, one in another letter's folder, and one under another email.
    const std::vector<std::pair<std::string, ScanProblem::Kind>> cases {
        { "accounts/K-O/login.json", ScanProblem::Kind::OLD_ACCOUNT_RECORD },
        { "accounts/K-O/ann.smith@example.com/account.json", ScanProblem::Kind::MISPLACED_ACCOUNT },
        { "accounts/K-O/kim@example.com/account.json", ScanProblem::Kind::MISPLACED_ACCOUNT }
    };
    for (const auto& [misplaced, kind] : cases) {
        SCOPED_TRACE(misplaced);
        ASSERT_TRUE(scratch.replace(misplaced, account, NEW_WITH_PARENTS));
        const StoreResult<AccountStore::AccountScan> accounts = players.scan_accounts();
        ASSERT_TRUE(accounts);
        EXPECT_EQ(accounts.value()->accounts.size(), 1u);
        ASSERT_EQ(accounts.value()->problems.size(), 1u);
        EXPECT_EQ(accounts.value()->problems.front().kind, kind);
        EXPECT_EQ(accounts.value()->problems.front().record_email, HERO.owner_email);
        std::error_code error;
        disk::remove_all(root / "accounts/K-O", error);
        ASSERT_FALSE(error) << error.message();
        EXPECT_TRUE(players.scan_accounts());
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

TEST_F(PlayerStorage, NoAllocationMakesRoomForAnIdTheServerCannotHold)
{
    AtomicFileStore scratch(root, *this);
    ASSERT_TRUE(migrate_players(scratch, fixture()));
    PlayerFiles players(scratch);
    PlayerIdCounter counter(scratch);
    ASSERT_TRUE(counter.raise_to(rots::domain_ids::PersistentId { HIGHEST_PLAYER_ID - 1 }));
    const StoreResult<rots::domain_ids::PersistentId> last = counter.allocate();
    ASSERT_TRUE(last);
    CharacterRecord character;
    character.name = "Hero";
    character.persistent_id = rots::domain_ids::PersistentId { 2147483648ULL };
    const GuardResult guard = scratch.begin_write();
    ASSERT_TRUE(guard);
    const StoreStatus saved = players.save_character(**guard.value(), HERO.owner_email, character);
    ASSERT_FALSE(saved);
    EXPECT_EQ(*saved.error(), StoreError::CONFLICT);
    EXPECT_FALSE((*guard.value())->commit());
    ExploitEntry event;
    event.victim = character.persistent_id;
    const GuardResult attempt = scratch.begin_write();
    ASSERT_TRUE(attempt);
    const StoreStatus appended = players.append(**attempt.value(), HERO, { event });
    ASSERT_FALSE(appended);
    EXPECT_EQ(*appended.error(), StoreError::CONFLICT);
    EXPECT_FALSE((*attempt.value())->commit());

    character.persistent_id = *last.value();
    event.victim = *last.value();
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
    EXPECT_TRUE(players.scan_characters());
    ASSERT_TRUE(scratch.replace("accounts/A-E/ann.smith@example.com/other.character.json", "bad"));
    const StoreResult<CharacterStore::CharacterScan> scan = players.scan_characters();
    ASSERT_TRUE(scan);
    EXPECT_EQ(scan.value()->characters.size(), 1u);
    ASSERT_EQ(scan.value()->problems.size(), 1u);
    EXPECT_EQ(scan.value()->problems.front().kind, ScanProblem::Kind::UNLISTED_CHARACTER);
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
        EXPECT_FALSE(present(RECORD_PATH));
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
        EXPECT_FALSE(present(RECORD_PATH));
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
        EXPECT_FALSE(present(RECORD_PATH));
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
    EXPECT_FALSE(rootless.scan_accounts());
    AtomicFileStore scratch(root, *this);
    PlayerFiles players(scratch);
    EXPECT_TRUE(players.scan_accounts());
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
        EXPECT_FALSE(present("another/misc"));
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
    EXPECT_FALSE(present(RECORD_PATH));
}

TEST_F(PlayerStorage, CountsTheLoadersOfVaultItemsAndChecksFollowerAndOwnerReferences)
{
    AtomicFileStore scratch(root, *this);
    std::vector<SnapshotFile> snapshot = fixture();
    snapshot[1].bytes
        = R"({"version":1,"coins":1,"slots":[{"deposited":1,"objects":[{"item_number":1122,"values":[0,0,0,0,-65432],"weight":1,"timer":0,"wear_pos":0,"loaded_by":70000,"extra_flags":-65432,"bitvector":0,"affects":[{"location":0,"modifier":0},{"location":0,"modifier":0}]}]}]})";
    ASSERT_TRUE(migrate_players(scratch, snapshot));
    EXPECT_EQ(bytes(VAULT_PATH), snapshot[1].bytes);
    PlayerFiles players(scratch);
    const StoreResult<rots::domain_ids::PersistentId> allocated = PlayerIdCounter(scratch).allocate();
    ASSERT_TRUE(allocated);
    EXPECT_EQ(allocated.value()->value(), 70001u);
    const auto too_high = rots::domain_ids::PersistentId { UINT64_MAX };
    InventoryBundleRecord inventory;
    inventory.followers.emplace_back().objects.emplace_back().loaded_by = too_high;
    const GuardResult inventory_write = scratch.begin_write();
    ASSERT_TRUE(inventory_write);
    const StoreStatus inventory_saved = players.save_inventory(**inventory_write.value(), HERO, inventory);
    ASSERT_FALSE(inventory_saved);
    EXPECT_EQ(*inventory_saved.error(), StoreError::CONFLICT);
    const StoreResult<CharacterRecord> loaded = players.load_character(HERO);
    ASSERT_TRUE(loaded);
    CharacterRecord character = *loaded.value();
    character.owner = too_high;
    const GuardResult player_write = scratch.begin_write();
    ASSERT_TRUE(player_write);
    const StoreStatus player_saved = players.save_character(**player_write.value(), HERO.owner_email, character);
    ASSERT_FALSE(player_saved);
    EXPECT_EQ(*player_saved.error(), StoreError::CONFLICT);
}

// The highest ID that a saved character can have in the server's 32 bits. No ID can follow it, so
// it is one more than can be recorded.
constexpr std::uint64_t SERVER_MAXIMUM = 2147483647;

// The places where a player's files name a player ID.
enum class IdHolder {
    CHARACTER, // The character's own ID.
    OWNER, // The player a character belongs to.
    GEAR, // Who loaded an object the character has.
    FOLLOWER_GEAR, // Who loaded an object a follower has.
    VAULT, // Who loaded an object in an account's vault.
    VICTIM // Whom an exploit names.
};

// Everything one account with one character can save.
struct PlayerRecords {
    CharacterRecord character; // Ada, with ID 65 unless the test needs another.
    InventoryBundleRecord inventory; // Ada's gear.
    BankVaultRecord vault; // Ada's account's vault.
    ExploitHistory history; // Ada's exploits.
};

// Returns records that name player_id in this one place. Where there is a list, it is in the last
// entry, so that reading only the first misses it.
PlayerRecords records_naming(IdHolder holder, std::uint64_t player_id)
{
    const rots::domain_ids::PersistentId named { player_id };
    PlayerRecords records;
    records.character.name = "Ada";
    records.character.persistent_id = rots::domain_ids::PersistentId { 65u };
    records.inventory.objects.resize(2);
    records.inventory.followers.resize(2);
    records.inventory.followers.back().objects.resize(2);
    records.vault.slots.resize(2);
    records.vault.slots.front().objects.resize(1);
    records.vault.slots.back().objects.resize(2);
    records.vault.slots.back().objects.back().wear_position = 1; // Inside the first object.
    records.history.entries.resize(2);
    switch (holder) {
    case IdHolder::CHARACTER:
        records.character.persistent_id = named;
        break;
    case IdHolder::OWNER:
        records.character.owner = named;
        break;
    case IdHolder::GEAR:
        records.inventory.objects.back().loaded_by = named;
        break;
    case IdHolder::FOLLOWER_GEAR:
        records.inventory.followers.back().objects.back().loaded_by = named;
        break;
    case IdHolder::VAULT:
        records.vault.slots.back().objects.back().loaded_by = named;
        break;
    case IdHolder::VICTIM:
        records.history.entries.back().victim = named;
        break;
    }
    return records;
}

// Runs each test once for every place that names a player ID.
class EveryPlayerId : public PlayerStorage, public testing::WithParamInterface<IdHolder> {
protected:
    // Stages only the record that holds the ID.
    static StoreStatus save(PlayerFiles& players, TransactionGuard& batch, const PlayerRecords& records)
    {
        switch (GetParam()) {
        case IdHolder::CHARACTER:
        case IdHolder::OWNER:
            return players.save_character(batch, HERO.owner_email, records.character);
        case IdHolder::GEAR:
        case IdHolder::FOLLOWER_GEAR:
            return players.save_inventory(batch, HERO, records.inventory);
        case IdHolder::VAULT:
            return players.save_vault(batch, HERO.owner_email, VaultStore::Side::DARK, records.vault);
        case IdHolder::VICTIM:
            return players.append(batch, HERO, records.history.entries);
        }
        return StoreStatus::failure(StoreError::INVALID_ARGUMENT);
    }

    // Reads back the ID that save() stored, or 0 when nothing is there.
    static std::uint64_t saved_id(const PlayerFiles& players)
    {
        const StoreResult<CharacterRecord> character = players.load_character(HERO);
        const StoreResult<InventoryBundleRecord> inventory = players.load_inventory(HERO);
        const StoreResult<BankVaultRecord> vault = players.load_vault(HERO.owner_email, VaultStore::Side::DARK);
        const StoreResult<ExploitHistory> history = players.load_history(HERO);
        switch (GetParam()) {
        case IdHolder::CHARACTER:
            return character ? character.value()->persistent_id.value() : 0;
        case IdHolder::OWNER:
            return character ? referenced_id(character.value()->owner) : 0;
        case IdHolder::GEAR:
            return inventory ? referenced_id(inventory.value()->objects.back().loaded_by) : 0;
        case IdHolder::FOLLOWER_GEAR:
            return inventory ? referenced_id(inventory.value()->followers.back().objects.back().loaded_by) : 0;
        case IdHolder::VAULT:
            return vault ? referenced_id(vault.value()->slots.back().objects.back().loaded_by) : 0;
        case IdHolder::VICTIM:
            return history ? referenced_id(history.value()->entries.back().victim) : 0;
        }
        return 0;
    }

    // Saves the character the other files need, unless it is what the test saves.
    static void save_character_first(AtomicFileStore& scratch, PlayerFiles& players)
    {
        if (GetParam() == IdHolder::CHARACTER) {
            return;
        }
        const GuardResult guard = scratch.begin_write();
        ASSERT_TRUE(guard);
        const PlayerRecords plain = records_naming(IdHolder::CHARACTER, 65);
        ASSERT_TRUE(players.save_character(**guard.value(), HERO.owner_email, plain.character));
        ASSERT_TRUE((*guard.value())->commit());
    }

    // Returns a snapshot in the game's current formats that names player_id in one place.
    static std::vector<SnapshotFile> snapshot_naming(std::uint64_t player_id)
    {
        using namespace rots::persistence_codec;
        const PlayerRecords records = records_naming(GetParam(), player_id);
        const Result<std::string> character = encode_character(records.character);
        const Result<std::string> inventory = encode_inventory(records.inventory);
        const Result<std::string> history = encode_exploits(records.history);
        const Result<std::string> vault = encode_vault(records.vault);
        EXPECT_TRUE(character && inventory && history && vault);
        if (!character || !inventory || !history || !vault) {
            return { };
        }
        return {
            fixture().front(),
            { std::string(PLAYER_PATH), *character.value() },
            { std::string(INVENTORY_PATH), *inventory.value() },
            { std::string(EXPLOITS_PATH), *history.value() },
            { "accounts/A-E/ann.smith@example.com/vault_third.json", *vault.value() }
        };
    }

    // Returns the one-based position in snapshot_naming()'s result of the file that holds the ID.
    static std::size_t position_of_id()
    {
        switch (GetParam()) {
        case IdHolder::CHARACTER:
        case IdHolder::OWNER:
            return 2;
        case IdHolder::GEAR:
        case IdHolder::FOLLOWER_GEAR:
            return 3;
        case IdHolder::VICTIM:
            return 4;
        case IdHolder::VAULT:
            return 5;
        }
        return 0;
    }

    // Expects that nothing logged so far names the player, the account or this ID.
    void expect_private_log(std::uint64_t player_id) const
    {
        for (const std::string& secret : { std::string("Ada"), std::string("ann.smith"), std::to_string(player_id) }) {
            EXPECT_EQ(diagnostic.find(secret), std::string::npos) << diagnostic;
        }
    }
};

TEST_P(EveryPlayerId, IsRefusedAboveTheServersRangeWhateverIsRecorded)
{
    AtomicFileStore scratch(root, *this);
    PlayerFiles players(scratch);
    ASSERT_NO_FATAL_FAILURE(save_character_first(scratch, players));
    const std::uint64_t before = saved_id(players);
    // No record, a record as high as it goes, a damaged one, and the storage's old counter, which
    // used to allow these IDs.
    const std::vector<std::pair<std::string_view, std::string>> recorded {
        { "", "" }, { RECORD_PATH, "2147483646\n" }, { RECORD_PATH, "damaged" },
        { OLD_COUNTER_PATH, "18446744073709551615 0\n" }
    };
    for (const std::pair<std::string_view, std::string>& file : recorded) {
        SCOPED_TRACE(file.second);
        if (!file.first.empty()) {
            ASSERT_TRUE(scratch.replace(file.first, file.second, testing_support::WITH_PARENTS));
        }

        for (const std::uint64_t player_id : { SERVER_MAXIMUM + 1, std::uint64_t { 4294967297 }, std::uint64_t { UINT64_MAX } }) {
            SCOPED_TRACE(player_id);
            const GuardResult guard = scratch.begin_write();
            ASSERT_TRUE(guard);
            TransactionGuard& batch = **guard.value();
            ASSERT_TRUE(scratch.stage(batch, "marker", "pending"));
            const StoreStatus refused = save(players, batch, records_naming(GetParam(), player_id));
            ASSERT_FALSE(refused);
            EXPECT_EQ(*refused.error(), StoreError::CONFLICT);
            const StoreStatus committed = batch.commit();
            ASSERT_FALSE(committed);
            EXPECT_EQ(*committed.error(), StoreError::ABORTED);
            EXPECT_FALSE(present("marker"));
            EXPECT_EQ(saved_id(players), before);
            expect_private_log(player_id);
        }
    }
}

TEST_P(EveryPlayerId, IsAcceptedUpToTheServersMaximumWithoutARecord)
{
    AtomicFileStore scratch(root, *this);
    PlayerFiles players(scratch);
    ASSERT_NO_FATAL_FAILURE(save_character_first(scratch, players));
    const GuardResult guard = scratch.begin_write();
    ASSERT_TRUE(guard);
    ASSERT_TRUE(save(players, **guard.value(), records_naming(GetParam(), SERVER_MAXIMUM)));
    ASSERT_TRUE((*guard.value())->commit());
    EXPECT_EQ(saved_id(players), SERVER_MAXIMUM);
    EXPECT_FALSE(present("misc")) << "Only the counter writes the record";
}

TEST_P(EveryPlayerId, IsCountedByAnImport)
{
    for (const std::uint64_t player_id : { std::uint64_t { 70000 }, HIGHEST_PLAYER_ID }) {
        SCOPED_TRACE(player_id);
        const std::string folder = std::to_string(player_id);
        std::error_code error;
        ASSERT_TRUE(disk::create_directory(root / folder, error)) << error.message();
        AtomicFileStore scratch(root / folder, *this);
        const std::vector<SnapshotFile> snapshot = snapshot_naming(player_id);
        MigrationIssue issue;
        ASSERT_TRUE(migrate_players(scratch, snapshot, &issue)) << "Refused the file at " << issue.position;
        const std::string recorded = std::to_string(player_id) + "\n";
        EXPECT_EQ(bytes(disk::path(folder) / RECORD_PATH), recorded);
        EXPECT_FALSE(present(disk::path(folder) / OLD_COUNTER_PATH));

        EXPECT_TRUE(migrate_players(scratch, snapshot)) << "An identical second import changes nothing";
        EXPECT_EQ(bytes(disk::path(folder) / RECORD_PATH), recorded);
        const StoreResult<rots::domain_ids::PersistentId> next = PlayerIdCounter(scratch).allocate();
        if (player_id == HIGHEST_PLAYER_ID) {
            ASSERT_FALSE(next);
            EXPECT_EQ(*next.error(), StoreError::CONFLICT);
            continue;
        }
        ASSERT_TRUE(next);
        EXPECT_EQ(next.value()->value(), player_id + 1);
        const StoreStatus late = migrate_players(scratch, snapshot);
        ASSERT_FALSE(late);
        EXPECT_EQ(*late.error(), StoreError::CONFLICT);
        EXPECT_EQ(bytes(disk::path(folder) / RECORD_PATH), std::to_string(player_id + 1) + "\n");
    }
}

TEST_P(EveryPlayerId, RefusesAnImportWhenNoIdCouldFollowIt)
{
    AtomicFileStore scratch(root, *this);
    for (const std::uint64_t player_id : { HIGHEST_PLAYER_ID + 1, HIGHEST_PLAYER_ID + 2, std::uint64_t { UINT64_MAX } }) {
        SCOPED_TRACE(player_id);
        MigrationIssue issue;
        const StoreStatus refused = migrate_players(scratch, snapshot_naming(player_id), &issue);
        ASSERT_FALSE(refused);
        EXPECT_EQ(*refused.error(), StoreError::CORRUPT_DATA);
        EXPECT_EQ(issue.reason, MigrationIssue::Reason::INVALID_RECORD);
        EXPECT_EQ(issue.position, position_of_id());
        std::error_code error;
        EXPECT_TRUE(disk::is_empty(root, error)) << error.message();
        expect_private_log(player_id);
    }
}

// Names each case in the test's name.
std::string holder_name(const testing::TestParamInfo<IdHolder>& holder)
{
    switch (holder.param) {
    case IdHolder::CHARACTER:
        return "Character";
    case IdHolder::OWNER:
        return "Owner";
    case IdHolder::GEAR:
        return "Gear";
    case IdHolder::FOLLOWER_GEAR:
        return "FollowerGear";
    case IdHolder::VAULT:
        return "Vault";
    case IdHolder::VICTIM:
        return "Victim";
    }
    return "Unknown";
}

INSTANTIATE_TEST_SUITE_P(PlayerStorage, EveryPlayerId,
    testing::Values(IdHolder::CHARACTER, IdHolder::OWNER, IdHolder::GEAR, IdHolder::FOLLOWER_GEAR,
        IdHolder::VAULT, IdHolder::VICTIM),
    holder_name);

// Old files hold negative codes in place of some IDs. Read as unsigned they would be far too high.
TEST_F(PlayerStorage, StillSavesTheNegativeCodesOfOldFilesWithoutARecord)
{
    AtomicFileStore scratch(root, *this);
    PlayerFiles players(scratch);
    CharacterRecord character = records_naming(IdHolder::CHARACTER, 65).character;
    character.owner = std::int64_t { -1 };
    ExploitEntry event;
    event.victim = std::int64_t { -1 };
    const GuardResult guard = scratch.begin_write();
    ASSERT_TRUE(guard);
    ASSERT_TRUE(players.save_character(**guard.value(), HERO.owner_email, character));
    ASSERT_TRUE(players.append(**guard.value(), HERO, { event }));
    EXPECT_TRUE((*guard.value())->commit());
}

TEST_F(PlayerStorage, AppendsToAHistoryOnlyWhileTheServerCanHoldItsVictims)
{
    AtomicFileStore scratch(root, *this);
    PlayerFiles players(scratch);
    ExploitEntry oldest;
    oldest.victim = rots::domain_ids::PersistentId { SERVER_MAXIMUM };
    const GuardResult creation = scratch.begin_write();
    ASSERT_TRUE(creation);
    ASSERT_TRUE(players.save_character(**creation.value(), HERO.owner_email,
        records_naming(IdHolder::CHARACTER, 65).character));
    ASSERT_TRUE(players.append(**creation.value(), HERO, { oldest }));
    ASSERT_TRUE((*creation.value())->commit());

    const GuardResult accepted = scratch.begin_write();
    ASSERT_TRUE(accepted);
    ASSERT_TRUE(players.append(**accepted.value(), HERO, { ExploitEntry { } }));
    ASSERT_TRUE((*accepted.value())->commit());

    std::string history = bytes(EXPLOITS_PATH);
    constexpr std::string_view HIGHEST_VICTIM = R"("victim_id":2147483647)";
    const std::size_t victim_start = history.find(HIGHEST_VICTIM);
    ASSERT_NE(victim_start, std::string::npos);
    history.replace(victim_start, HIGHEST_VICTIM.size(), R"("victim_id":2147483648)");
    ASSERT_TRUE(scratch.replace(EXPLOITS_PATH, history));
    const GuardResult refused = scratch.begin_write();
    ASSERT_TRUE(refused);
    const StoreStatus appended = players.append(**refused.value(), HERO, { ExploitEntry { } });
    ASSERT_FALSE(appended);
    EXPECT_EQ(*appended.error(), StoreError::CONFLICT);
    EXPECT_FALSE((*refused.value())->commit());
    EXPECT_EQ(bytes(EXPLOITS_PATH), history);
}

TEST_F(PlayerStorage, ImportsTheSnapshotsOwnRecordWhenItIsTheHighest)
{
    // Ada, the only character, has ID 65432.
    const std::vector<std::pair<std::string, std::string>> records {
        { "70000\n", "70000\n" }, { " \t70000\r\n", "70000\n" }, { "2147483646\n", "2147483646\n" },
        { "65433", "65433\n" }, { "65432", "65432\n" }, { "5\n", "65432\n" }, { "1\n", "65432\n" }
    };
    for (const std::pair<std::string, std::string>& record : records) {
        SCOPED_TRACE(testing::PrintToString(record.first));
        std::error_code error;
        ASSERT_TRUE(disk::create_directory(root / "import", error)) << error.message();
        AtomicFileStore scratch(root / "import", *this);
        std::vector<SnapshotFile> snapshot = fixture();
        snapshot.push_back({ std::string(RECORD_PATH), record.first });
        MigrationIssue issue;
        ASSERT_TRUE(migrate_players(scratch, snapshot, &issue)) << "Refused the file at " << issue.position;
        EXPECT_EQ(bytes(disk::path("import") / RECORD_PATH), record.second);
        EXPECT_FALSE(present(disk::path("import") / OLD_COUNTER_PATH));
        EXPECT_TRUE(migrate_players(scratch, snapshot)) << "An identical second import changes nothing";
        disk::remove_all(root / "import", error);
        ASSERT_FALSE(error) << error.message();
    }
}

TEST_F(PlayerStorage, RecordsTheHighestCharacterWhenTheSnapshotHasNoRecord)
{
    AtomicFileStore scratch(root, *this);
    ASSERT_TRUE(migrate_players(scratch, fixture()));
    EXPECT_EQ(bytes(RECORD_PATH), "65432\n");
    EXPECT_FALSE(present(OLD_COUNTER_PATH));
}

TEST_F(PlayerStorage, RefusesASnapshotWhoseRecordIsDamaged)
{
    const std::vector<std::string> damaged_records {
        "", "\n", "0\n", "abc", "-5\n", "12x", "12 13", "2147483647\n", "4294967297", "18446744073709551617",
        "Ada ann.smith@example.com"
    };
    AtomicFileStore scratch(root, *this);
    for (const std::string& damaged : damaged_records) {
        SCOPED_TRACE(testing::PrintToString(damaged));
        const SnapshotFile record { std::string(RECORD_PATH), damaged };
        for (const bool first : { true, false }) {
            std::vector<SnapshotFile> snapshot = fixture();
            std::size_t position = 1;
            if (first) {
                snapshot.insert(snapshot.begin(), record);
            } else {
                snapshot.push_back(record);
                position = snapshot.size();
            }
            MigrationIssue issue;
            const StoreStatus refused = migrate_players(scratch, snapshot, &issue);
            ASSERT_FALSE(refused);
            EXPECT_EQ(*refused.error(), StoreError::CORRUPT_DATA);
            EXPECT_EQ(issue.reason, MigrationIssue::Reason::INVALID_RECORD);
            EXPECT_EQ(issue.position, position);
            std::error_code error;
            EXPECT_TRUE(disk::is_empty(root, error)) << error.message();
        }
    }
    EXPECT_EQ(diagnostic.find("Ada"), std::string::npos) << diagnostic;
    EXPECT_EQ(diagnostic.find("ann.smith"), std::string::npos) << diagnostic;
}

// The server's old player files can hold this ID, but no ID could follow it.
TEST_F(PlayerStorage, RefusesAnOldPlayerFileWithTheServersMaximumId)
{
    AtomicFileStore scratch(root, *this);
    for (const std::string version : { "", ".47.1.2147483647.1700010000.0" }) {
        SCOPED_TRACE(version);
        std::vector<SnapshotFile> snapshot = fixture();
        snapshot[2].key += version;
        std::string& player = snapshot[2].bytes;
        constexpr std::string_view SAVED_ID = "65432";
        player.replace(player.find(SAVED_ID), SAVED_ID.size(), "2147483647");
        MigrationIssue issue;
        const StoreStatus refused = migrate_players(scratch, snapshot, &issue);
        ASSERT_FALSE(refused);
        EXPECT_EQ(*refused.error(), StoreError::CORRUPT_DATA);
        EXPECT_EQ(issue.reason, MigrationIssue::Reason::INVALID_RECORD);
        EXPECT_EQ(issue.position, 3u);
        EXPECT_FALSE(present("accounts"));
        EXPECT_FALSE(present("misc"));
    }
}

// A file can be wrong in two ways. The ID that cannot be recorded is the one to report.
TEST_F(PlayerStorage, ReportsABadIdBeforeAnyOtherProblemInTheSameFile)
{
    AccountRecord account;
    account.account_name = "login";
    account.normalized_email = HERO.owner_email;
    account.characters = { "ada", "bea" };
    const rots::persistence_codec::Result<std::string> encoded_account = rots::persistence_codec::encode_account(account);
    const rots::persistence_codec::Result<std::string> first = rots::persistence_codec::encode_character(records_naming(IdHolder::CHARACTER, 65).character);
    ASSERT_TRUE(encoded_account);
    ASSERT_TRUE(first);

    CharacterRecord wrong_name;
    wrong_name.name = "Rob";
    wrong_name.persistent_id = rots::domain_ids::PersistentId { SERVER_MAXIMUM };
    CharacterRecord wrong_name_and_owner = wrong_name;
    wrong_name_and_owner.persistent_id = rots::domain_ids::PersistentId { 66u };
    wrong_name_and_owner.owner = rots::domain_ids::PersistentId { SERVER_MAXIMUM };
    CharacterRecord duplicate_id = wrong_name_and_owner;
    duplicate_id.name = "Bea";
    duplicate_id.persistent_id = rots::domain_ids::PersistentId { 65u };
    CharacterRecord no_id = duplicate_id;
    no_id.persistent_id = rots::domain_ids::PersistentId { 0u };
    const std::vector<std::pair<std::string, CharacterRecord>> second_characters {
        { "wrong name, bad own ID", wrong_name },
        { "wrong name, bad owner ID", wrong_name_and_owner },
        { "Ada's ID again, bad owner ID", duplicate_id },
        { "ID 0, bad owner ID", no_id }
    };
    AtomicFileStore scratch(root, *this);
    for (const std::pair<std::string, CharacterRecord>& second : second_characters) {
        SCOPED_TRACE(second.first);
        const auto import_second = [&](const CharacterRecord& character, MigrationIssue& out_issue) -> StoreStatus {
            const rots::persistence_codec::Result<std::string> encoded = rots::persistence_codec::encode_character(character);
            EXPECT_TRUE(encoded);
            const std::vector<SnapshotFile> snapshot {
                { std::string(ACCOUNT_PATH), *encoded_account.value() },
                { std::string(PLAYER_PATH), *first.value() },
                { "accounts/A-E/ann.smith@example.com/bea.character.json", *encoded.value() }
            };
            return migrate_players(scratch, snapshot, &out_issue);
        };
        MigrationIssue issue;
        const StoreStatus refused = import_second(second.second, issue);
        ASSERT_FALSE(refused);
        EXPECT_EQ(*refused.error(), StoreError::CORRUPT_DATA);
        EXPECT_EQ(issue.reason, MigrationIssue::Reason::INVALID_RECORD);
        EXPECT_EQ(issue.position, 3u);

        // With good IDs, the other problem is still found.
        CharacterRecord good_ids = second.second;
        good_ids.owner = rots::domain_ids::PersistentId { 0u };
        if (good_ids.persistent_id.value() == SERVER_MAXIMUM) {
            good_ids.persistent_id = rots::domain_ids::PersistentId { 66u };
        }
        const StoreStatus still_refused = import_second(good_ids, issue);
        ASSERT_FALSE(still_refused);
        EXPECT_EQ(issue.reason, MigrationIssue::Reason::IDENTITY_CONFLICT);
        EXPECT_EQ(issue.position, 3u);
        std::error_code error;
        EXPECT_TRUE(disk::is_empty(root, error)) << error.message();
    }
}

TEST_F(PlayerStorage, RefusesARenameWithAnOwnerIdTheServerCannotHold)
{
    AtomicFileStore scratch(root, *this);
    PlayerFiles players(scratch);
    CharacterRecord character = records_naming(IdHolder::CHARACTER, 65).character;
    const GuardResult creation = scratch.begin_write();
    ASSERT_TRUE(creation);
    ASSERT_TRUE(players.save_character(**creation.value(), HERO.owner_email, character));
    ASSERT_TRUE((*creation.value())->commit());
    const std::string original = bytes(PLAYER_PATH);

    character.name = "Rob";
    character.owner = rots::domain_ids::PersistentId { SERVER_MAXIMUM + 1 };
    const GuardResult attempt = scratch.begin_write();
    ASSERT_TRUE(attempt);
    const StoreStatus refused = players.rename_character(**attempt.value(), HERO, character);
    ASSERT_FALSE(refused);
    EXPECT_EQ(*refused.error(), StoreError::CONFLICT);
    const StoreStatus committed = (*attempt.value())->commit();
    ASSERT_FALSE(committed);
    EXPECT_EQ(*committed.error(), StoreError::ABORTED);
    EXPECT_EQ(bytes(PLAYER_PATH), original);
    EXPECT_FALSE(present("accounts/A-E/ann.smith@example.com/rob.character.json"));

    character.owner = rots::domain_ids::PersistentId { SERVER_MAXIMUM };
    const GuardResult rename = scratch.begin_write();
    ASSERT_TRUE(rename);
    ASSERT_TRUE(players.rename_character(**rename.value(), HERO, character));
    EXPECT_TRUE((*rename.value())->commit());
}

TEST_F(PlayerStorage, ReportsAnAccountErrorBeforeADamagedRecordInTheSnapshot)
{
    // An account that cannot be read, and one that lists a character without a file.
    const std::vector<std::pair<std::string, MigrationIssue::Reason>> accounts {
        { "damaged", MigrationIssue::Reason::INVALID_RECORD },
        { R"({"version":1,"account_name":"login","normalized_email":"ann.smith@example.com","characters":["Ada","Bea"]})", MigrationIssue::Reason::MISSING_CHARACTER }
    };
    AtomicFileStore scratch(root, *this);
    for (const std::pair<std::string, MigrationIssue::Reason>& account : accounts) {
        SCOPED_TRACE(account.first);
        for (const bool record_first : { true, false }) {
            SCOPED_TRACE(record_first);
            std::vector<SnapshotFile> snapshot = fixture();
            snapshot.front().bytes = account.first;
            const SnapshotFile record { std::string(RECORD_PATH), "damaged" };
            std::size_t position = 1;
            if (record_first) {
                snapshot.insert(snapshot.begin(), record);
                position = 2;
            } else {
                snapshot.push_back(record);
            }
            MigrationIssue issue;
            const StoreStatus refused = migrate_players(scratch, snapshot, &issue);
            ASSERT_FALSE(refused);
            EXPECT_EQ(*refused.error(), StoreError::CORRUPT_DATA);
            EXPECT_EQ(issue.reason, account.second);
            EXPECT_EQ(issue.position, position);
            std::error_code error;
            EXPECT_TRUE(disk::is_empty(root, error)) << error.message();
        }
    }
}

TEST_F(PlayerStorage, RecordsOneForAnImportWithoutAnyId)
{
    const std::vector<SnapshotFile> snapshot {
        { std::string(ACCOUNT_PATH),
            R"({"version":1,"account_name":"login","normalized_email":"ann.smith@example.com","characters":[]})" }
    };
    AtomicFileStore scratch(root, *this);
    ASSERT_TRUE(migrate_players(scratch, snapshot));
    EXPECT_EQ(bytes(RECORD_PATH), "1\n");
    EXPECT_TRUE(migrate_players(scratch, snapshot)) << "An identical second import changes nothing";
    const StoreResult<rots::domain_ids::PersistentId> first = PlayerIdCounter(scratch).allocate();
    ASSERT_TRUE(first);
    EXPECT_EQ(first.value()->value(), 2u);
}

// Appends a little-endian number of this many bytes, as the server's old binary files hold it.
void append_number(std::string& in_out_bytes, std::int64_t number, unsigned width)
{
    const auto bits = static_cast<std::uint64_t>(number);
    for (unsigned index = 0; index < width; ++index) {
        in_out_bytes.push_back(static_cast<char>((bits >> (8 * index)) & 0xFF));
    }
}

// Returns one object of an old gear file. A number of -17 ends a list.
std::string old_object(std::int64_t object_number, std::int64_t loader)
{
    std::string object;
    append_number(object, object_number, 2);
    object.resize(48, '\0');
    append_number(object, loader, 4);
    object.resize(56, '\0');
    return object;
}

// Returns an old gear file: the character's own object and a follower's, with who loaded each.
std::string old_gear(std::int64_t loader, std::int64_t follower_loader)
{
    const std::string end_of_objects = old_object(-17, 0);
    std::string gear(48, '\0'); // The rent header.
    gear += old_object(1122, loader) + end_of_objects;
    gear.append(44 + 20, '\0'); // The board points, and the blank alias that ends that list.
    std::string follower;
    append_number(follower, 4001, 4);
    follower.resize(28, '\0');
    gear += follower + old_object(1122, follower_loader) + end_of_objects;
    std::string end_of_followers;
    append_number(end_of_followers, -17, 4);
    end_of_followers.resize(28, '\0');
    return gear + end_of_followers;
}

// Returns an old exploit file with one record. It holds a victim in only 16 bits.
std::string old_exploits(std::int64_t victim)
{
    std::string exploits(34, '\0');
    append_number(exploits, victim, 2);
    exploits.resize(80, '\0');
    return exploits;
}

// Returns an old text player file.
std::string old_player(const std::string& player_id, const std::string& owner)
{
    return "#player\nversion     1\nname        Ada\nidnum       " + player_id + "\nlevel       47\nowner       "
        + owner + "\nend\n";
}

// Returns a vault that holds one object loaded by this player.
std::string vault_loaded_by(std::uint64_t loader)
{
    BankVaultRecord vault;
    vault.slots.emplace_back().objects.emplace_back().loaded_by = rots::domain_ids::PersistentId { loader };
    const rots::persistence_codec::Result<std::string> encoded = rots::persistence_codec::encode_vault(vault);
    EXPECT_TRUE(encoded);
    return encoded ? *encoded.value() : std::string();
}

TEST_F(PlayerStorage, CountsAndChecksTheIdsOfOldFilesAndEveryVault)
{
    const std::string folder = "accounts/A-E/ann.smith@example.com/";
    // Each file goes to the end of the snapshot, except the player file, which must exist once. An
    // old exploit file cannot hold an ID above the limit.
    struct FileCase {
        std::string key; // Where the snapshot has it.
        std::string good; // Names 70000 or the given ID.
        std::string bad; // Names 2147483647, or empty when it cannot.
        std::string recorded = "70000\n"; // The record after importing the good one.
    };
    const std::vector<FileCase> cases {
        { "players/A-E/ada", old_player("70000", "0"), old_player("2147483647", "0") },
        { "players/A-E/ada", old_player("65", "70000"), old_player("65", "2147483647") },
        { "plrobjs/A-E/ada.obj", old_gear(70000, 9), old_gear(2147483647, 9) },
        { "plrobjs/A-E/ada.obj", old_gear(9, 70000), old_gear(9, 2147483647) },
        { "exploits/A-E/ada.exploits", old_exploits(32000), "", "32000\n" },
        { folder + "vault_light.json", vault_loaded_by(70000), vault_loaded_by(2147483647) },
        { folder + "vault_dark.json", vault_loaded_by(70000), vault_loaded_by(2147483647) },
        { folder + "vault_third.json", vault_loaded_by(70000), vault_loaded_by(2147483647) }
    };
    for (const FileCase& file_case : cases) {
        SCOPED_TRACE(file_case.key + ", recorded as " + file_case.recorded);
        std::vector<SnapshotFile> snapshot { fixture().front() };
        if (file_case.key != "players/A-E/ada") {
            snapshot.push_back({ "players/A-E/ada", old_player("65", "0") });
        }
        snapshot.push_back({ file_case.key, file_case.bad });
        const std::size_t position = snapshot.size();
        std::error_code error;
        ASSERT_TRUE(disk::create_directory(root / "import", error)) << error.message();
        AtomicFileStore scratch(root / "import", *this);
        MigrationIssue issue;
        if (!file_case.bad.empty()) {
            const StoreStatus refused = migrate_players(scratch, snapshot, &issue);
            ASSERT_FALSE(refused);
            EXPECT_EQ(*refused.error(), StoreError::CORRUPT_DATA);
            EXPECT_EQ(issue.reason, MigrationIssue::Reason::INVALID_RECORD);
            EXPECT_EQ(issue.position, position);
            EXPECT_TRUE(disk::is_empty(root / "import", error)) << error.message();
        }

        snapshot.back().bytes = file_case.good;
        ASSERT_TRUE(migrate_players(scratch, snapshot, &issue)) << "Refused the file at " << issue.position;
        EXPECT_EQ(bytes(disk::path("import") / RECORD_PATH), file_case.recorded);
        disk::remove_all(root / "import", error);
        ASSERT_FALSE(error) << error.message();
    }
}

TEST_F(PlayerStorage, ARenameOrArchiveKeepsEveryByteOfFilesWithIdsTheServerCannotHold)
{
    AtomicFileStore scratch(root, *this);
    PlayerFiles players(scratch);
    const std::uint64_t too_high = SERVER_MAXIMUM + 1;
    const rots::persistence_codec::Result<std::string> gear = rots::persistence_codec::encode_inventory(records_naming(IdHolder::GEAR, too_high).inventory);
    const rots::persistence_codec::Result<std::string> history = rots::persistence_codec::encode_exploits(records_naming(IdHolder::VICTIM, too_high).history);
    ASSERT_TRUE(gear);
    ASSERT_TRUE(history);
    CharacterRecord character = records_naming(IdHolder::CHARACTER, 65).character;
    const GuardResult creation = scratch.begin_write();
    ASSERT_TRUE(creation);
    ASSERT_TRUE(players.save_character(**creation.value(), HERO.owner_email, character));
    ASSERT_TRUE((*creation.value())->commit());
    ASSERT_TRUE(scratch.replace(INVENTORY_PATH, *gear.value()));
    ASSERT_TRUE(scratch.replace(EXPLOITS_PATH, *history.value()));

    character.name = "Rob";
    const GuardResult rename = scratch.begin_write();
    ASSERT_TRUE(rename);
    ASSERT_TRUE(players.rename_character(**rename.value(), HERO, character));
    ASSERT_TRUE((*rename.value())->commit());
    const std::string folder = "accounts/A-E/ann.smith@example.com/";
    EXPECT_EQ(bytes(folder + "rob.objects.json"), *gear.value());
    EXPECT_EQ(bytes(folder + "rob.exploits.json"), *history.value());
    EXPECT_FALSE(present(INVENTORY_PATH));
    EXPECT_FALSE(present(EXPLOITS_PATH));

    // The character's own file is copied as it is too, although it can no longer be loaded.
    character.owner = rots::domain_ids::PersistentId { too_high };
    const rots::persistence_codec::Result<std::string> renamed = rots::persistence_codec::encode_character(character);
    ASSERT_TRUE(renamed);
    ASSERT_TRUE(scratch.replace(folder + "rob.character.json", *renamed.value()));
    const StoreResult<CharacterRecord> unloadable = players.load_character({ HERO.owner_email, "Rob" });
    ASSERT_FALSE(unloadable);
    EXPECT_EQ(*unloadable.error(), StoreError::CORRUPT_DATA);
    const GuardResult archive = scratch.begin_write();
    ASSERT_TRUE(archive);
    ASSERT_TRUE(players.delete_character(
        **archive.value(), { HERO.owner_email, "Rob" }, CharacterStore::Removal::ARCHIVE));
    ASSERT_TRUE((*archive.value())->commit());
    EXPECT_EQ(bytes("archive/65/" + folder + "rob.character.json"), *renamed.value());
    EXPECT_EQ(bytes("archive/65/" + folder + "rob.objects.json"), *gear.value());
    EXPECT_EQ(bytes("archive/65/" + folder + "rob.exploits.json"), *history.value());
}
} // namespace
