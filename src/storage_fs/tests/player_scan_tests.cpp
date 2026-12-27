// Damaged, misplaced and leftover player files beside healthy ones: what PlayerFiles sets aside,
// what it reports, and that everyone else can still be saved.

#include "rots/persistence_codec/player_codec.h"
#include "rots/storage_fs/player_files.h"
#include "storage_fixture.h"

#include <algorithm>
#include <array>
#include <functional>
#include <map>
#include <optional>
#include <ostream>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
using namespace rots::storage_fs;
using namespace rots::storage_ports;
using namespace rots::persistence_dto;
namespace codec = rots::persistence_codec;
namespace disk = std::filesystem;
using Kind = ScanProblem::Kind;
using Removal = CharacterStore::Removal;
using rots::diagnostic_log::Severity;
using rots::domain_ids::PersistentId;
using GuardResult = StoreResult<std::unique_ptr<TransactionGuard>>;

// Ann lists Ada, who has gear in a subfolder, Cid, and Sam, who was never saved. Kim lists Kay. No
// test damages Cid, Kim or Kay.
constexpr std::string_view ANN = "ann@example.com";
constexpr std::string_view KIM = "kim@example.com";
constexpr CharacterKey ADA { ANN, "Ada" };
constexpr CharacterKey CID { ANN, "Cid" };
constexpr CharacterKey SAM { ANN, "Sam" };
constexpr CharacterKey KAY { KIM, "Kay" };
const std::string ANN_FOLDER = "accounts/A-E/ann@example.com";
const std::string KIM_FOLDER = "accounts/K-O/kim@example.com";
const std::string ADA_FILE = ANN_FOLDER + "/ada.character.json";
// Where Ann's record says Ada's gear is.
const std::string ADA_LINKED_GEAR = ANN_FOLDER + "/old/ada.objects.json";
const std::string BOB_FILE = ANN_FOLDER + "/bob.character.json";
constexpr std::uint64_t ADA_ID = 6501;
constexpr std::uint64_t BOB_ID = 6509;
// The highest player ID the server can hold.
constexpr std::uint64_t HIGHEST_ID = 2147483647;

// Every file a character can have.
constexpr std::array<std::string_view, 4> CHARACTER_FILES {
    ".character.json", ".objects.json", ".exploits.json", ".migration.json"
};

// Windows stores no file under a device's name. Its separator tells it apart without a macro.
constexpr bool ON_WINDOWS = disk::path::preferred_separator == disk::path::value_type('\\');

CharacterRecord make_character(std::string_view name, std::uint64_t number, int level = 10)
{
    CharacterRecord character;
    character.name = name;
    character.persistent_id = PersistentId { number };
    character.level = level;
    return character;
}

std::string character_json(std::string_view name, std::uint64_t number, std::uint64_t owner = 0)
{
    CharacterRecord character = make_character(name, number);
    character.owner = PersistentId { owner };
    const codec::Result<std::string> encoded = codec::encode_character(character);
    EXPECT_TRUE(encoded) << name;
    if (!encoded) {
        return { };
    }
    return *encoded.value();
}

// Returns Ada's file with another name in it, which the encoder may refuse to write.
std::string character_json_named(const std::string& name)
{
    std::string json = character_json("Ada", ADA_ID);
    constexpr std::string_view OLD_NAME = "\"Ada\"";
    const std::size_t position = json.find(OLD_NAME);
    EXPECT_NE(position, json.npos);
    json.replace(position, OLD_NAME.size(), "\"" + name + "\"");
    return json;
}

// Returns a character's file whose ID is zero, which the encoder refuses to write.
std::string character_json_without_id()
{
    std::string json = character_json("Ada", ADA_ID);
    const std::string number = std::to_string(ADA_ID);
    const std::size_t position = json.find(number);
    EXPECT_NE(position, json.npos);
    json.replace(position, number.size(), "0");
    return json;
}

std::string gear_json(int gold)
{
    InventoryBundleRecord inventory;
    inventory.gold = gold;
    const codec::Result<std::string> encoded = codec::encode_inventory(inventory);
    EXPECT_TRUE(encoded);
    return *encoded.value();
}

// Returns an account's record. more_fields holds further members, each with a leading comma.
std::string account_json(const std::string& account_name, std::string_view email,
    const std::vector<std::string>& characters, const std::string& more_fields = "")
{
    std::string roster;
    for (const std::string& name : characters) {
        if (!roster.empty()) {
            roster += ",";
        }
        roster += "\"" + name + "\"";
    }
    return R"({"version":1,"account_name":")" + account_name + R"(","normalized_email":")"
        + std::string(email) + R"(","characters":[)" + roster + "]" + more_fields + "}";
}

const std::string ANN_LINKS
    = R"(,"character_links":[{"character_name":"ada","object_path":"old/ada.objects.json"}])";

// Returns one line with everything a problem says.
std::string line_of(const ScanProblem& problem)
{
    constexpr std::array<std::string_view, 12> KINDS { "UNUSABLE_ENTRY", "OLD_ACCOUNT_RECORD",
        "ACCOUNT_WITHOUT_RECORD", "DAMAGED_ACCOUNT", "MISPLACED_ACCOUNT", "SHARED_ACCOUNT_NAME",
        "UNLISTED_CHARACTER", "DAMAGED_CHARACTER", "MISSING_CHARACTER", "UNFINISHED_WRITE",
        "SHARED_CHARACTER_NAME", "SHARED_PLAYER_ID" };
    const std::string_view kind = KINDS.at(static_cast<std::size_t>(problem.kind));
    return std::string(kind) + " at '" + problem.location + "' folder '" + problem.folder_email
        + "' record '" + problem.record_email + "' name '" + problem.account_name + "' character '"
        + problem.character + "'";
}

// Returns the problems as text, sorted because no order is promised.
std::vector<std::string> to_text(const std::vector<ScanProblem>& problems)
{
    std::vector<std::string> lines;
    lines.reserve(problems.size());
    for (const ScanProblem& problem : problems) {
        lines.push_back(line_of(problem));
    }
    std::sort(lines.begin(), lines.end());
    return lines;
}

// Returns a problem with an account or its folder.
ScanProblem with_account(Kind kind, const std::string& location, const std::string& folder_email = "",
    const std::string& record_email = "", const std::string& account_name = "")
{
    return { kind, location, folder_email, record_email, account_name, "" };
}

// Returns a problem in Ann's own folder.
ScanProblem in_ann(Kind kind, const std::string& location, const std::string& character = "")
{
    return { kind, location, std::string(ANN), std::string(ANN), "annie", character };
}

// Returns why an operation failed, or nothing when it succeeded.
template <class Value>
std::optional<StoreError> error_of(const StoreResult<Value>& result)
{
    if (result) {
        return std::nullopt;
    }
    return *result.error();
}

// Arranges a lib's files without the store under test. Paths are relative and in UTF-8. When the
// host cannot make something, unsupported says what.
class PlayerLib {
public:
    void write(const std::string& path, const std::string& bytes)
    {
        const disk::path file = full(path);
        std::error_code error;
        disk::create_directories(file.parent_path(), error);
        std::ofstream output(file, std::ios::binary | std::ios::trunc);
        output << bytes;
        output.close();
        note(!output, "This host cannot write " + path);
    }

    void folder(const std::string& path)
    {
        std::error_code error;
        disk::create_directories(full(path), error);
        note(static_cast<bool>(error), "This host cannot make the folder " + path);
    }

    // Leaves what a save of file leaves when it is cut short.
    void leftover(const std::string& file)
    {
        const std::size_t slash = file.rfind('/') + 1;
        write(file.substr(0, slash) + ".rots-txn-" + file.substr(slash) + "/old", "earlier bytes");
    }

    void link(const std::string& path, const std::string& target)
    {
        const disk::path entry = full(path);
        std::error_code error;
        disk::create_directories(entry.parent_path(), error);
        if (disk::is_directory(full(target), error)) {
            disk::create_directory_symlink(full(target), entry, error);
        } else {
            disk::create_symlink(full(target), entry, error);
        }
        note(static_cast<bool>(error), "This host does not allow links");
    }

    // Takes every permission to a file or folder away until open_all().
    void close(const std::string& path)
    {
        const disk::path entry = full(path);
        std::error_code error;
        const bool is_folder = disk::is_directory(entry, error);
        disk::permissions(entry, disk::perms::none, error);
        closed.push_back(entry);
        bool readable = false;
        if (is_folder) {
            const disk::directory_iterator contents(entry, error);
            readable = !error;
        } else {
            readable = static_cast<bool>(std::ifstream(entry));
        }
        note(readable, "This user or system ignores permissions");
    }

    // Keeps a folder from being listed until open_all(), while files in it can still be opened by name
    // and written.
    void hide_contents(const std::string& path)
    {
        const disk::path entry = full(path);
        std::error_code error;
        disk::permissions(entry, disk::perms::owner_write | disk::perms::owner_exec, error);
        closed.push_back(entry);
        const disk::directory_iterator contents(entry, error);
        note(!error, "This user or system ignores permissions");
    }

    void open_all()
    {
        for (const disk::path& entry : closed) {
            std::error_code error;
            disk::permissions(entry, disk::perms::owner_all, error);
        }
        closed.clear();
    }

    void remove(const std::string& path)
    {
        std::error_code error;
        disk::remove_all(full(path), error);
        EXPECT_FALSE(error) << error.message();
    }

    // Returns every entry with its type, and a readable file's bytes. Follows no link.
    std::map<std::string, std::string> tree() const
    {
        std::map<std::string, std::string> entries;
        std::error_code error;
        constexpr disk::directory_options SKIP = disk::directory_options::skip_permission_denied;
        disk::recursive_directory_iterator cursor(root, SKIP, error);
        for (const disk::recursive_directory_iterator end; !error && cursor != end;
            cursor.increment(error)) {
            const disk::file_status status = cursor->symlink_status(error);
            std::string contents = std::to_string(static_cast<int>(status.type())) + " ";
            if (disk::is_regular_file(status)) {
                std::ifstream input(cursor->path(), std::ios::binary);
                contents.append(std::istreambuf_iterator<char>(input), { });
            }
            entries[cursor->path().lexically_relative(root).generic_u8string()] = contents;
        }
        EXPECT_FALSE(error) << error.message();
        return entries;
    }

    disk::path root; // The lib, set before use.
    std::string unsupported; // The first thing the host could not do, or empty.

private:
    disk::path full(const std::string& path) const { return root / disk::u8path(path); }

    void note(bool failed, const std::string& reason)
    {
        if (failed && unsupported.empty()) {
            unsupported = reason;
        }
    }

    std::vector<disk::path> closed; // Entries without permissions.
};

// Starts each test with Ann's and Kim's healthy accounts.
class PlayerScan : public testing_support::ScratchTree {
protected:
    void SetUp() override
    {
        ScratchTree::SetUp();
        ASSERT_FALSE(HasFatalFailure());
        lib.root = root;
        store.emplace(root, *this, nullptr, KeyRules::GAME_FOLDERS);
        players.emplace(*store);
        lib.write(ANN_FOLDER + "/account.json",
            account_json("annie", ANN, { "ada", "cid", "sam" }, ANN_LINKS));
        lib.write(ADA_FILE, character_json("Ada", ADA_ID));
        lib.write(ADA_LINKED_GEAR, gear_json(15));
        lib.write(ANN_FOLDER + "/cid.character.json", character_json("Cid", 6502));
        lib.write(KIM_FOLDER + "/account.json", account_json("kimberly", KIM, { "kay" }));
        lib.write(KIM_FOLDER + "/kay.character.json", character_json("Kay", 6503));
        ASSERT_EQ(lib.unsupported, "");
    }

    void TearDown() override
    {
        lib.open_all();
        ScratchTree::TearDown();
    }

    void log(Severity severity, std::string_view message) noexcept override
    {
        if (severity == Severity::WARNING) {
            ++warnings;
        }
        ScratchTree::log(severity, message);
    }

    // Scans the accounts and checks that this changes no file. Every scan here goes through this or
    // scan_characters().
    AccountStore::AccountScan scan_accounts()
    {
        const std::map<std::string, std::string> before = lib.tree();
        const StoreResult<AccountStore::AccountScan> scan = players->scan_accounts();
        EXPECT_EQ(lib.tree(), before) << "A scan writes nothing";
        if (!scan) {
            ADD_FAILURE() << "The accounts could not be scanned: "
                          << static_cast<int>(*scan.error());
            return { };
        }
        return *scan.value();
    }

    CharacterStore::CharacterScan scan_characters()
    {
        const std::map<std::string, std::string> before = lib.tree();
        const StoreResult<CharacterStore::CharacterScan> scan = players->scan_characters();
        EXPECT_EQ(lib.tree(), before) << "A scan writes nothing";
        if (!scan) {
            ADD_FAILURE() << "The characters could not be scanned: "
                          << static_cast<int>(*scan.error());
            return { };
        }
        return *scan.value();
    }

    // Returns the names of the usable accounts.
    std::set<std::string> usable_accounts()
    {
        std::set<std::string> names;
        for (const AccountRecord& account : scan_accounts().accounts) {
            names.insert(account.account_name);
        }
        return names;
    }

    // Returns "owner/Name id level" for each usable character.
    std::set<std::string> usable_characters()
    {
        std::set<std::string> characters;
        for (const CharacterStore::Summary& summary : scan_characters().characters) {
            const bool added = characters
                                   .insert(summary.owner_email + "/" + summary.name + " "
                                       + std::to_string(summary.persistent_id.value()) + " "
                                       + std::to_string(summary.level))
                                   .second;
            EXPECT_TRUE(added) << summary.name << " is there twice";
        }
        return characters;
    }

    // Returns the reserved names that no usable account lists. Whether a listed one may be reserved
    // as well makes no difference to anyone.
    std::vector<std::string> reserved_names()
    {
        const std::vector<std::string> taken = scan_characters().taken_names;
        std::set<std::string> names(taken.begin(), taken.end());
        for (const AccountRecord& account : scan_accounts().accounts) {
            for (const std::string& name : account.characters) {
                names.erase(name);
            }
        }
        return { names.begin(), names.end() };
    }

    // Opens a batch, applies change to it and returns the first failure, or the commit's result.
    template <class Change>
    StoreStatus apply(const Change& change)
    {
        const GuardResult guard = store->begin_write();
        EXPECT_TRUE(guard);
        TransactionGuard& batch = **guard.value();
        const StoreStatus staged = change(batch);
        if (!staged) {
            EXPECT_EQ(error_of(batch.commit()), StoreError::ABORTED);
            return staged;
        }
        return batch.commit();
    }

    // Expects change to fail with error and to leave every file alone.
    template <class Change>
    void expect_refused(StoreError error, const Change& change)
    {
        const std::map<std::string, std::string> before = lib.tree();
        EXPECT_EQ(error_of(apply(change)), error);
        EXPECT_EQ(lib.tree(), before);
    }

    // Saves a character with a new level, gear and an event, then reads the level back.
    void expect_saved(CharacterKey key)
    {
        SCOPED_TRACE(key.name);
        const StoreResult<CharacterRecord> loaded = players->load_character(key);
        ASSERT_TRUE(loaded);
        CharacterRecord character = *loaded.value();
        ++character.level;
        const StoreStatus saved = apply([&](TransactionGuard& batch) -> StoreStatus {
            const StoreStatus staged = players->save_character(batch, key.owner_email, character);
            if (!staged) {
                return staged;
            }
            const StoreStatus geared = players->save_inventory(batch, key, { });
            if (!geared) {
                return geared;
            }
            return players->append(batch, key, { ExploitEntry { } });
        });
        EXPECT_EQ(error_of(saved), std::nullopt);
        const StoreResult<CharacterRecord> again = players->load_character(key);
        ASSERT_TRUE(again);
        EXPECT_EQ(again.value()->level, character.level);
    }

    StoreStatus save_account(const AccountRecord& account)
    {
        return apply([&](TransactionGuard& batch) -> StoreStatus {
            return players->save(batch, account);
        });
    }

    // Expects Cid and Kay to be saved, Kim's account to be written and a new account to be opened,
    // none of which touches any file that was there but their own.
    void expect_everyone_else_carries_on()
    {
        std::map<std::string, std::string> before = lib.tree();
        ASSERT_NO_FATAL_FAILURE(expect_saved(CID));
        ASSERT_NO_FATAL_FAILURE(expect_saved(KAY));
        const StoreResult<AccountRecord> kim = players->load_by_email(KIM);
        ASSERT_TRUE(kim);
        AccountRecord updated = *kim.value();
        updated.updated_at = 77;
        EXPECT_EQ(error_of(save_account(updated)), std::nullopt);
        AccountRecord newcomer;
        newcomer.account_name = "zoe";
        newcomer.normalized_email = "zoe@example.com";
        EXPECT_EQ(error_of(save_account(newcomer)), std::nullopt);

        for (const std::string& own : { ANN_FOLDER + "/cid.character.json",
                 KIM_FOLDER + "/kay.character.json", KIM_FOLDER + "/account.json" }) {
            before.erase(own);
        }
        const std::map<std::string, std::string> after = lib.tree();
        for (const std::pair<const std::string, std::string>& entry : before) {
            const auto kept = after.find(entry.first);
            ASSERT_NE(kept, after.end()) << entry.first << " is gone";
            EXPECT_EQ(kept->second, entry.second) << entry.first << " changed";
        }
    }

    // Expects nothing logged so far to hold a name, an address, a path or an ID.
    void expect_discreet_log() const
    {
        for (const std::string_view secret : { "annie", "kimberly", "beatrix", "example", "@", ".json",
                 "A-E", "K-O", "accounts/", "6501", "6502", "6503", "6509" }) {
            EXPECT_EQ(diagnostic.find(secret), diagnostic.npos) << secret << " in " << diagnostic;
        }

        // Short names can be a part of an ordinary word.
        std::string words = " ";
        for (const char character : diagnostic) {
            const bool letter = (character >= 'a' && character <= 'z')
                || (character >= 'A' && character <= 'Z');
            words.push_back(letter ? character : ' ');
        }
        for (const std::string name : { " ada ", " Ada ", " bob ", " cid ", " kay ", " sam " }) {
            EXPECT_EQ(words.find(name), words.npos) << name << " in " << diagnostic;
        }
    }

    PlayerLib lib; // Arranges the files.
    std::optional<AtomicFileStore> store; // Over the lib, set by SetUp.
    std::optional<PlayerFiles> players; // Under test, set by SetUp.
    int warnings = 0; // Warnings logged since the test began.
};

const std::set<std::string> HEALTHY_ACCOUNTS { "annie", "kimberly" };
const std::set<std::string> HEALTHY_CHARACTERS { "ann@example.com/Ada 6501 10",
    "ann@example.com/Cid 6502 10", "kim@example.com/Kay 6503 10" };

TEST_F(PlayerScan, FindsNoProblemWithHealthyAccountsAndCharactersNeverSaved)
{
    EXPECT_EQ(usable_accounts(), HEALTHY_ACCOUNTS);
    EXPECT_EQ(usable_characters(), HEALTHY_CHARACTERS);
    EXPECT_TRUE(scan_accounts().problems.empty());
    EXPECT_TRUE(scan_characters().problems.empty());
    EXPECT_TRUE(reserved_names().empty());
    EXPECT_EQ(diagnostic, "");
    expect_everyone_else_carries_on();
}

TEST_F(PlayerScan, FindsNothingInALibWithoutAccounts)
{
    lib.remove("accounts");
    EXPECT_TRUE(usable_accounts().empty());
    EXPECT_TRUE(usable_characters().empty());
    EXPECT_TRUE(scan_accounts().problems.empty());
    EXPECT_TRUE(scan_characters().problems.empty());
    EXPECT_TRUE(scan_characters().taken_names.empty());
}

// One entry of the lib beside the healthy accounts, or inside Ann's.
struct EntryCase {
    std::string name; // Names the test.
    void (*make)(PlayerLib& lib); // Puts the entry there.
    std::vector<ScanProblem> problems; // Exactly what the scan must report.
    std::vector<std::string> taken { }; // Exactly the names it must reserve, sorted.
    bool warns = false; // True when passing over the entry must be logged as a warning.
};

void PrintTo(const EntryCase& entry, std::ostream* out_stream) { *out_stream << entry.name; }

std::string name_of(const testing::TestParamInfo<EntryCase>& info) { return info.param.name; }

const std::string BEA = "bea@example.com";
const std::string BEA_FOLDER = "accounts/A-E/bea@example.com";
const std::string BEA_RECORD = account_json("beatrix", BEA, { "bob" });

// Entries of a letter folder and of accounts/, by the rule that decides about each.
class AccountEntry : public PlayerScan, public testing::WithParamInterface<EntryCase> { };

TEST_P(AccountEntry, IsJudgedByTheFirstRuleThatFits)
{
    const EntryCase& entry = GetParam();
    entry.make(lib);
    if (!lib.unsupported.empty()) {
        GTEST_SKIP() << lib.unsupported;
    }
    EXPECT_EQ(to_text(scan_accounts().problems), to_text(entry.problems));
    EXPECT_EQ(warnings > 0, entry.warns) << diagnostic;
    EXPECT_EQ(usable_accounts(), HEALTHY_ACCOUNTS);
    EXPECT_EQ(usable_characters(), HEALTHY_CHARACTERS);
    EXPECT_TRUE(scan_characters().problems.empty()) << "Problems with accounts are not repeated";
    EXPECT_EQ(reserved_names(), entry.taken);
    expect_discreet_log();
    expect_everyone_else_carries_on();
    expect_discreet_log();
}

std::vector<EntryCase> hidden_and_linked_entries()
{
    return {
        { "HiddenFolder",
            [](PlayerLib& lib) -> void { lib.write("accounts/A-E/.bea/account.json", "damaged"); }, { } },
        { "HiddenRecord", [](PlayerLib& lib) -> void { lib.write("accounts/A-E/.login.json", "x"); }, { } },
        { "HiddenLink",
            [](PlayerLib& lib) -> void { lib.link("accounts/A-E/.login.json", KIM_FOLDER); }, { } },
        { "LinkedAccount",
            [](PlayerLib& lib) -> void {
                lib.write("elsewhere/account.json", BEA_RECORD);
                lib.link(BEA_FOLDER, "elsewhere");
            },
            { with_account(Kind::UNUSABLE_ENTRY, BEA_FOLDER, BEA) } },
        { "LinkToNothingWithAnAddressInCapitals",
            [](PlayerLib& lib) -> void { lib.link("accounts/A-E/Bea@Example.com", "missing"); },
            { with_account(Kind::UNUSABLE_ENTRY, "accounts/A-E/Bea@Example.com", BEA) } },
        { "LinkedOldRecord",
            [](PlayerLib& lib) -> void {
                lib.write("elsewhere/login.json", BEA_RECORD);
                lib.link("accounts/A-E/login.json", "elsewhere/login.json");
            },
            { with_account(Kind::UNUSABLE_ENTRY, "accounts/A-E/login.json") } },
        { "OtherLink", [](PlayerLib& lib) -> void { lib.link("accounts/A-E/notes", KIM_FOLDER); }, { } },
        { "LinkWithAnEndingInCapitals",
            [](PlayerLib& lib) -> void { lib.link("accounts/A-E/login.JSON", KIM_FOLDER); }, { } },
    };
}
INSTANTIATE_TEST_SUITE_P(HiddenOrLinked, AccountEntry,
    testing::ValuesIn(hidden_and_linked_entries()), name_of);

std::vector<EntryCase> plain_files()
{
    const std::string old_record = "accounts/A-E/login.json";
    return {
        // The record's names are kept, though its characters are elsewhere.
        { "OldRecord",
            [](PlayerLib& lib) -> void { lib.write("accounts/A-E/login.json", BEA_RECORD); },
            { with_account(Kind::OLD_ACCOUNT_RECORD, old_record, "", BEA, "beatrix") }, { "bob" } },
        { "DamagedOldRecord",
            [](PlayerLib& lib) -> void { lib.write("accounts/A-E/login.json", "damaged"); },
            { with_account(Kind::OLD_ACCOUNT_RECORD, old_record) } },
        { "UnreadableOldRecord",
            [](PlayerLib& lib) -> void {
                lib.write("accounts/A-E/login.json", BEA_RECORD);
                lib.close("accounts/A-E/login.json");
            },
            { with_account(Kind::OLD_ACCOUNT_RECORD, old_record) } },
        { "EndingInCapitals",
            [](PlayerLib& lib) -> void { lib.write("accounts/A-E/login.JSON", BEA_RECORD); }, { } },
        { "OtherFile", [](PlayerLib& lib) -> void { lib.write("accounts/A-E/notes.txt", "x"); }, { } },
        { "FileTheStoreCannotName",
            [](PlayerLib& lib) -> void { lib.write("accounts/A-E/notes~", "x"); }, { } },
        { "FileNamedLikeAnAccount", [](PlayerLib& lib) -> void { lib.write(BEA_FOLDER, "x"); }, { } },
    };
}
INSTANTIATE_TEST_SUITE_P(PlainFile, AccountEntry, testing::ValuesIn(plain_files()), name_of);

std::vector<EntryCase> unusable_folders()
{
    return {
        { "Unlistable",
            [](PlayerLib& lib) -> void {
                lib.write(BEA_FOLDER + "/account.json", BEA_RECORD);
                lib.close(BEA_FOLDER);
            },
            { with_account(Kind::UNUSABLE_ENTRY, BEA_FOLDER, BEA) } },
        // Its record can be read, but is not.
        { "NameTheStoreCannotHold",
            [](PlayerLib& lib) -> void { lib.write("accounts/A-E/bea~1/account.json", BEA_RECORD); },
            { with_account(Kind::UNUSABLE_ENTRY, "accounts/A-E/bea~1") } },
        { "NameTheStoreCannotHoldOnAnEmptyFolder",
            [](PlayerLib& lib) -> void { lib.folder("accounts/A-E/bea~1"); },
            { with_account(Kind::UNUSABLE_ENTRY, "accounts/A-E/bea~1") } },
        { "NameOutsideAscii",
            [](PlayerLib& lib) -> void {
                lib.write("accounts/A-E/b\xC3\xA9@example.com/account.json", BEA_RECORD);
            },
            { with_account(Kind::UNUSABLE_ENTRY, "accounts/A-E/b\xC3\xA9@example.com") } },
    };
}
INSTANTIATE_TEST_SUITE_P(
    UnusableFolder, AccountEntry, testing::ValuesIn(unusable_folders()), name_of);

std::vector<EntryCase> folders_without_a_record()
{
    const ScanProblem without_record = with_account(Kind::ACCOUNT_WITHOUT_RECORD, BEA_FOLDER, BEA);
    return {
        { "Empty", [](PlayerLib& lib) -> void { lib.folder(BEA_FOLDER); }, { }, { }, true },
        { "OnlyTheTemporaryRecord",
            [](PlayerLib& lib) -> void { lib.write(BEA_FOLDER + "/account.json.tmp", BEA_RECORD); }, { },
            { }, true },
        { "TemporaryRecordIsAFolder",
            [](PlayerLib& lib) -> void { lib.folder(BEA_FOLDER + "/account.json.tmp"); }, { }, { },
            true },
        { "TemporaryRecordInCapitals",
            [](PlayerLib& lib) -> void { lib.write(BEA_FOLDER + "/account.json.TMP", "x"); },
            { without_record } },
        // As when a crash left nothing of a character but its leftover.
        { "UnfinishedCharacters",
            [](PlayerLib& lib) -> void {
                lib.leftover(BEA_FOLDER + "/bob.character.json");
                lib.leftover(BEA_FOLDER + "/dee.objects.json");
                lib.leftover(BEA_FOLDER + "/eve.exploits.json");
                lib.leftover(BEA_FOLDER + "/flo.migration.json");
                lib.leftover(BEA_FOLDER + "/vault_light.json");
            },
            { without_record }, { "bob", "dee", "eve", "flo" } },
        { "HiddenFile", [](PlayerLib& lib) -> void { lib.write(BEA_FOLDER + "/.keep", ""); },
            { without_record } },
        { "UnfinishedTemporaryRecord",
            [](PlayerLib& lib) -> void { lib.leftover(BEA_FOLDER + "/account.json.tmp"); },
            { without_record } },
        { "UnfinishedRecord",
            [](PlayerLib& lib) -> void { lib.leftover(BEA_FOLDER + "/account.json"); }, { without_record } },
        { "TemporaryRecordAndMore",
            [](PlayerLib& lib) -> void {
                lib.write(BEA_FOLDER + "/account.json.tmp", BEA_RECORD);
                lib.write(BEA_FOLDER + "/vault_light.json", "x");
            },
            { without_record } },
        { "EmptySubfolder", [](PlayerLib& lib) -> void { lib.folder(BEA_FOLDER + "/old"); },
            { without_record } },
        { "NameTheStoreCannotHoldInside",
            [](PlayerLib& lib) -> void { lib.write(BEA_FOLDER + "/notes~", "x"); }, { without_record } },
        // A character file reserves its name whatever its type, but only under a normalized name.
        { "Characters",
            [](PlayerLib& lib) -> void {
                lib.write(BEA_FOLDER + "/bob.character.json", character_json("Bob", BOB_ID));
                lib.write(BEA_FOLDER + "/dee.character.json", "damaged");
                lib.folder(BEA_FOLDER + "/eve.character.json");
                lib.write(BEA_FOLDER + "/Flo.character.json", "x");
                lib.write(BEA_FOLDER + "/gus.objects.json", "x");
            },
            { without_record }, { "bob", "dee", "eve" } },
        { "NameThatIsNoAddress",
            [](PlayerLib& lib) -> void { lib.write("accounts/A-E/backup/notes.txt", "x"); },
            { with_account(Kind::ACCOUNT_WITHOUT_RECORD, "accounts/A-E/backup") } },
    };
}
INSTANTIATE_TEST_SUITE_P(
    WithoutARecord, AccountEntry, testing::ValuesIn(folders_without_a_record()), name_of);

std::vector<EntryCase> damaged_accounts()
{
    const ScanProblem damaged = with_account(Kind::DAMAGED_ACCOUNT, BEA_FOLDER, BEA);
    return {
        { "Undecodable",
            [](PlayerLib& lib) -> void {
                lib.write(BEA_FOLDER + "/account.json", "damaged");
                lib.write(BEA_FOLDER + "/bob.character.json", character_json("Bob", BOB_ID));
            },
            { damaged }, { "bob" } },
        { "EmptyRecord", [](PlayerLib& lib) -> void { lib.write(BEA_FOLDER + "/account.json", ""); },
            { damaged } },
        { "RecordIsAFolder", [](PlayerLib& lib) -> void { lib.folder(BEA_FOLDER + "/account.json"); },
            { damaged } },
        { "RecordIsALink",
            [](PlayerLib& lib) -> void {
                lib.write("elsewhere/account.json", BEA_RECORD);
                lib.link(BEA_FOLDER + "/account.json", "elsewhere/account.json");
            },
            { damaged } },
        { "UnreadableRecord",
            [](PlayerLib& lib) -> void {
                lib.write(BEA_FOLDER + "/account.json", BEA_RECORD);
                lib.close(BEA_FOLDER + "/account.json");
            },
            { damaged } },
        // Damage is noticed before the wrong place, and hides the unfinished write.
        { "UndecodableInAnotherLettersFolder",
            [](PlayerLib& lib) -> void {
                lib.write("accounts/K-O/bea@example.com/account.json", "damaged");
                lib.leftover("accounts/K-O/bea@example.com/account.json");
            },
            { with_account(Kind::DAMAGED_ACCOUNT, "accounts/K-O/bea@example.com", BEA) } },
        // Problems with its characters are not reported: the whole account is out of use.
        { "WithADamagedCharacter",
            [](PlayerLib& lib) -> void {
                lib.write(BEA_FOLDER + "/account.json", "damaged");
                lib.write(BEA_FOLDER + "/bob.character.json", "damaged");
                lib.leftover(BEA_FOLDER + "/dee.objects.json");
                lib.leftover(BEA_FOLDER + "/vault_light.json");
            },
            { damaged }, { "bob", "dee" } },
    };
}
INSTANTIATE_TEST_SUITE_P(Damaged, AccountEntry, testing::ValuesIn(damaged_accounts()), name_of);

std::vector<EntryCase> misplaced_accounts()
{
    return {
        // Reserves the name its record lists and the one only a file shows.
        { "InAnotherLettersFolder",
            [](PlayerLib& lib) -> void {
                lib.write("accounts/K-O/bea@example.com/account.json", BEA_RECORD);
                lib.write("accounts/K-O/bea@example.com/dee.character.json", "damaged");
                lib.leftover("accounts/K-O/bea@example.com/eve.exploits.json");
            },
            { with_account(Kind::MISPLACED_ACCOUNT, "accounts/K-O/bea@example.com", BEA, BEA, "beatrix") },
            { "bob", "dee", "eve" } },
        // Both addresses are told, and Ann's own account keeps working.
        { "CopyOfAHealthyAccountUnderAnotherAddress",
            [](PlayerLib& lib) -> void {
                lib.write(BEA_FOLDER + "/account.json", account_json("annie", ANN, { "ada", "sam" }));
                lib.write(BEA_FOLDER + "/ada.character.json", character_json("Ada", ADA_ID));
            },
            { with_account(Kind::MISPLACED_ACCOUNT, BEA_FOLDER, BEA, std::string(ANN), "annie") } },
        { "InCapitals",
            [](PlayerLib& lib) -> void {
                lib.write("accounts/A-E/Bea@example.com/account.json", BEA_RECORD);
            },
            { with_account(Kind::MISPLACED_ACCOUNT, "accounts/A-E/Bea@example.com", BEA, BEA, "beatrix") },
            { "bob" } },
        { "UnderANameThatIsNoAddress",
            [](PlayerLib& lib) -> void { lib.write("accounts/A-E/backup/account.json", BEA_RECORD); },
            { with_account(Kind::MISPLACED_ACCOUNT, "accounts/A-E/backup", "", BEA, "beatrix") }, { "bob" } },
        { "WithoutAnAddressInItsRecord",
            [](PlayerLib& lib) -> void {
                lib.write(BEA_FOLDER + "/account.json",
                    R"({"version":1,"account_name":"beatrix","characters":["bob"]})");
            },
            { with_account(Kind::MISPLACED_ACCOUNT, BEA_FOLDER, BEA, "", "beatrix") }, { "bob" } },
        { "WithAnUnfinishedRecord",
            [](PlayerLib& lib) -> void {
                lib.write("accounts/K-O/bea@example.com/account.json", BEA_RECORD);
                lib.leftover("accounts/K-O/bea@example.com/account.json");
            },
            { with_account(Kind::MISPLACED_ACCOUNT, "accounts/K-O/bea@example.com", BEA, BEA, "beatrix") },
            { "bob" } },
    };
}
INSTANTIATE_TEST_SUITE_P(Misplaced, AccountEntry, testing::ValuesIn(misplaced_accounts()), name_of);

// Entries of accounts/ itself.
std::vector<EntryCase> entries_beside_the_letter_folders()
{
    return {
        { "OtherFolder",
            [](PlayerLib& lib) -> void { lib.write("accounts/old/bea@example.com/account.json", BEA_RECORD); },
            { with_account(Kind::MISPLACED_ACCOUNT, "accounts/old/bea@example.com", BEA, BEA, "beatrix") },
            { "bob" } },
        // Pam's own letter folder is missing. Some hosts would open this one in its place.
        { "LetterFolderInLowerCase",
            [](PlayerLib& lib) -> void {
                lib.write("accounts/p-t/pam@example.com/account.json",
                    account_json("pamela", "pam@example.com", { }));
            },
            { with_account(Kind::MISPLACED_ACCOUNT, "accounts/p-t/pam@example.com", "pam@example.com",
                "pam@example.com", "pamela") } },
        { "OtherFolderReadByTheSameRules",
            [](PlayerLib& lib) -> void {
                lib.write("accounts/old/login.json", BEA_RECORD);
                lib.write("accounts/old/bea@example.com/account.json", "damaged");
                lib.write("accounts/old/notes.txt", "x");
                lib.write("accounts/old/.keep", "x");
            },
            { with_account(Kind::OLD_ACCOUNT_RECORD, "accounts/old/login.json", "", BEA, "beatrix"),
                with_account(Kind::DAMAGED_ACCOUNT, "accounts/old/bea@example.com", BEA) },
            { "bob" } },
        { "EmptyFolder", [](PlayerLib& lib) -> void { lib.folder("accounts/old"); }, { } },
        { "UnlistableFolder",
            [](PlayerLib& lib) -> void {
                lib.folder("accounts/old");
                lib.close("accounts/old");
            },
            { with_account(Kind::UNUSABLE_ENTRY, "accounts/old") } },
        { "NameTheStoreCannotHold",
            [](PlayerLib& lib) -> void { lib.write("accounts/old~/bea@example.com/account.json", "x"); },
            { with_account(Kind::UNUSABLE_ENTRY, "accounts/old~") } },
        { "UnlistableFolderNamedLikeAnAccount",
            [](PlayerLib& lib) -> void {
                lib.folder("accounts/bea@example.com");
                lib.close("accounts/bea@example.com");
            },
            { with_account(Kind::UNUSABLE_ENTRY, "accounts/bea@example.com", BEA) } },
        { "LinkNamedLikeAnAccount",
            [](PlayerLib& lib) -> void { lib.link("accounts/Bea@example.com", KIM_FOLDER); },
            { with_account(Kind::UNUSABLE_ENTRY, "accounts/Bea@example.com", BEA) } },
        { "Link", [](PlayerLib& lib) -> void { lib.link("accounts/old", KIM_FOLDER); },
            { with_account(Kind::UNUSABLE_ENTRY, "accounts/old") } },
        { "HiddenFolder",
            [](PlayerLib& lib) -> void { lib.write("accounts/.old/login.json", BEA_RECORD); }, { } },
        { "HiddenLink", [](PlayerLib& lib) -> void { lib.link("accounts/.old", KIM_FOLDER); }, { } },
        { "PlainFiles",
            [](PlayerLib& lib) -> void {
                lib.write("accounts/login.json", BEA_RECORD);
                lib.write("accounts/notes~", "x");
                lib.write("accounts/p-t", "x");
            },
            { } },
    };
}
INSTANTIATE_TEST_SUITE_P(
    BesideLetters, AccountEntry, testing::ValuesIn(entries_beside_the_letter_folders()), name_of);

// An account's own folder, one level too high. How many problems it gives, and of which kinds, is left
// open. What matters is that nobody else gets its address or its characters' names.
TEST_F(PlayerScan, KeepsTheAddressAndTheNamesOfAnAccountFolderDirectlyInAccounts)
{
    const std::string folder = "accounts/Bea@example.com";
    const std::vector<std::pair<std::string, std::vector<std::string>>> records {
        { "damaged", { "dee", "eve", "flo" } }, { BEA_RECORD, { "bob", "dee", "eve", "flo" } }, { "", { "dee", "eve", "flo" } }
    };
    for (const auto& [record, names] : records) {
        SCOPED_TRACE(record);
        lib.remove(folder);
        if (!record.empty()) {
            lib.write(folder + "/account.json", record);
        }
        lib.write(folder + "/dee.character.json", character_json("Dee", BOB_ID));
        lib.write(folder + "/eve.character.json", "damaged");
        lib.leftover(folder + "/flo.objects.json");
        const std::vector<ScanProblem> problems = scan_accounts().problems;
        const bool address_told = std::any_of(problems.begin(), problems.end(),
            [](const ScanProblem& problem) -> bool { return problem.folder_email == BEA; });
        EXPECT_TRUE(address_told);
        EXPECT_EQ(reserved_names(), names);
        EXPECT_EQ(usable_accounts(), HEALTHY_ACCOUNTS);
        EXPECT_EQ(usable_characters(), HEALTHY_CHARACTERS);
    }
    expect_discreet_log();
    expect_everyone_else_carries_on();
}

// What makes the accounts behind it unknown, so that both scans must fail.
class FailedStorage : public PlayerScan, public testing::WithParamInterface<EntryCase> { };

TEST_P(FailedStorage, FailsBothScans)
{
    const EntryCase& entry = GetParam();
    entry.make(lib);
    if (!lib.unsupported.empty()) {
        GTEST_SKIP() << lib.unsupported;
    }
    EXPECT_FALSE(players->scan_accounts());
    EXPECT_FALSE(players->scan_characters());
}

std::vector<EntryCase> storage_failures()
{
    return {
        { "AccountsIsAFile",
            [](PlayerLib& lib) -> void {
                lib.remove("accounts");
                lib.write("accounts", "x");
            },
            { } },
        { "AccountsIsALink",
            [](PlayerLib& lib) -> void {
                lib.remove("accounts");
                lib.folder("elsewhere");
                lib.link("accounts", "elsewhere");
            },
            { } },
        { "AccountsCannotBeListed", [](PlayerLib& lib) -> void { lib.close("accounts"); }, { } },
        { "LetterFolderIsAFile", [](PlayerLib& lib) -> void { lib.write("accounts/F-J", "x"); }, { } },
        { "LetterFolderIsALink",
            [](PlayerLib& lib) -> void {
                lib.folder("elsewhere");
                lib.link("accounts/ZZZ", "elsewhere");
            },
            { } },
        { "LetterFolderIsALinkToNothing",
            [](PlayerLib& lib) -> void { lib.link("accounts/U-Z", "missing"); }, { } },
        { "LetterFolderCannotBeListed", [](PlayerLib& lib) -> void { lib.close("accounts/K-O"); }, { } },
        { "LibIsMissing", [](PlayerLib& lib) -> void { lib.remove(""); }, { } },
    };
}
INSTANTIATE_TEST_SUITE_P(Scan, FailedStorage, testing::ValuesIn(storage_failures()), name_of);

TEST_F(PlayerScan, RefusesAFolderWhoseNameThisStoreReservesAndStillTellsItsAddress)
{
    if (ON_WINDOWS) {
        GTEST_SKIP() << "Windows cannot store this name";
    }
    const std::string folder = "accounts/A-E/con.smith@example.com";
    lib.write(folder + "/account.json", account_json("login", "con.smith@example.com", { }));
    AtomicFileStore portable(root, *this);
    const PlayerFiles strict(portable);
    const StoreResult<AccountStore::AccountScan> scan = strict.scan_accounts();
    ASSERT_TRUE(scan);
    EXPECT_EQ(scan.value()->accounts.size(), 2u);
    const std::vector<ScanProblem> expected { with_account(Kind::UNUSABLE_ENTRY, folder,
        "con.smith@example.com") };
    EXPECT_EQ(to_text(scan.value()->problems), to_text(expected));
}

TEST_F(PlayerScan, KeepsAnAccountWithAnUnfinishedRecordInUse)
{
    lib.leftover(ANN_FOLDER + "/account.json");
    EXPECT_EQ(to_text(scan_accounts().problems),
        to_text({ in_ann(Kind::UNFINISHED_WRITE, ANN_FOLDER + "/account.json") }));
    EXPECT_EQ(usable_accounts(), HEALTHY_ACCOUNTS);
    EXPECT_EQ(usable_characters(), HEALTHY_CHARACTERS);
    EXPECT_TRUE(scan_characters().problems.empty());
    expect_everyone_else_carries_on();

    const StoreResult<AccountRecord> ann = players->load_by_email(ANN);
    ASSERT_TRUE(ann);
    const std::map<std::string, std::string> before = lib.tree();
    EXPECT_EQ(error_of(save_account(*ann.value())), StoreError::CONFLICT);
    EXPECT_EQ(lib.tree(), before) << "The leftover keeps the account from being written";
}

TEST_F(PlayerScan, ReportsEveryUsableAccountOfASharedNameAndKeepsThemInUse)
{
    const std::string pam_folder = "accounts/P-T/pam@example.com";
    lib.write(pam_folder + "/account.json", account_json("annie", "pam@example.com", { "pip" }));
    // An account that is set aside shares its name with nobody.
    lib.write("accounts/F-J/bea@example.com/account.json", account_json("kimberly", BEA, { }));
    const AccountStore::AccountScan scan = scan_accounts();
    EXPECT_EQ(scan.accounts.size(), 3u);
    EXPECT_EQ(to_text(scan.problems),
        to_text({ in_ann(Kind::SHARED_ACCOUNT_NAME, ANN_FOLDER),
            with_account(Kind::SHARED_ACCOUNT_NAME, pam_folder, "pam@example.com", "pam@example.com", "annie"),
            with_account(Kind::MISPLACED_ACCOUNT, "accounts/F-J/bea@example.com", BEA, BEA, "kimberly") }));
    EXPECT_EQ(usable_characters(), HEALTHY_CHARACTERS);
    EXPECT_TRUE(scan_characters().problems.empty());
    EXPECT_TRUE(players->load_by_email("pam@example.com"));
    expect_everyone_else_carries_on();
}

// Entries of Ann's folder, which leave her other characters alone.
class CharacterEntry : public PlayerScan, public testing::WithParamInterface<EntryCase> { };

TEST_P(CharacterEntry, IsReportedWithoutHarmToItsAccount)
{
    const EntryCase& entry = GetParam();
    entry.make(lib);
    if (!lib.unsupported.empty()) {
        GTEST_SKIP() << lib.unsupported;
    }
    EXPECT_EQ(to_text(scan_characters().problems), to_text(entry.problems));
    EXPECT_EQ(reserved_names(), entry.taken);
    EXPECT_EQ(usable_characters(), HEALTHY_CHARACTERS);
    EXPECT_EQ(usable_accounts(), HEALTHY_ACCOUNTS);
    EXPECT_TRUE(scan_accounts().problems.empty()) << "Problems with characters are not repeated";
    expect_discreet_log();
    expect_everyone_else_carries_on();
    expect_discreet_log();
}

std::vector<EntryCase> foreign_entries()
{
    const ScanProblem unlisted = in_ann(Kind::UNLISTED_CHARACTER, BOB_FILE, "bob");
    const std::string capitals = ANN_FOLDER + "/Bob.character.json";
    return {
        { "UnlistedCharacter",
            [](PlayerLib& lib) -> void { lib.write(BOB_FILE, character_json("Bob", BOB_ID)); }, { unlisted },
            { "bob" } },
        { "UnlistedAndDamaged", [](PlayerLib& lib) -> void { lib.write(BOB_FILE, "damaged"); },
            { unlisted }, { "bob" } },
        { "UnlistedAndUnreadable",
            [](PlayerLib& lib) -> void {
                lib.write(BOB_FILE, "x");
                lib.close(BOB_FILE);
            },
            { unlisted }, { "bob" } },
        { "UnlistedFolder", [](PlayerLib& lib) -> void { lib.folder(BOB_FILE); }, { unlisted }, { "bob" } },
        { "UnlistedLink", [](PlayerLib& lib) -> void { lib.link(BOB_FILE, ADA_FILE); }, { unlisted },
            { "bob" } },
        // A link in the account's record is not a listing.
        { "OnlyLinked",
            [](PlayerLib& lib) -> void {
                lib.write(ANN_FOLDER + "/account.json",
                    account_json("annie", ANN, { "ada", "cid", "sam" },
                        R"(,"character_links":[{"character_name":"bob"},{"character_name":"ada","object_path":"old/ada.objects.json"}])"));
                lib.write(BOB_FILE, character_json("Bob", BOB_ID));
            },
            { unlisted }, { "bob" } },
        { "UnlistedWithAnUnfinishedWrite",
            [](PlayerLib& lib) -> void {
                lib.write(BOB_FILE, character_json("Bob", BOB_ID));
                lib.leftover(BOB_FILE);
            },
            { unlisted, in_ann(Kind::UNFINISHED_WRITE, BOB_FILE, "bob") }, { "bob" } },
        // There is no character file to report, but staff can see why the names are taken.
        { "UnfinishedWritesOfUnlistedCharacters",
            [](PlayerLib& lib) -> void {
                lib.leftover(BOB_FILE);
                lib.leftover(ANN_FOLDER + "/dee.objects.json");
                lib.leftover(ANN_FOLDER + "/eve.exploits.json");
                lib.leftover(ANN_FOLDER + "/flo.migration.json");
            },
            { in_ann(Kind::UNFINISHED_WRITE, BOB_FILE, "bob"),
                in_ann(Kind::UNFINISHED_WRITE, ANN_FOLDER + "/dee.objects.json", "dee"),
                in_ann(Kind::UNFINISHED_WRITE, ANN_FOLDER + "/eve.exploits.json", "eve"),
                in_ann(Kind::UNFINISHED_WRITE, ANN_FOLDER + "/flo.migration.json", "flo") },
            { "bob", "dee", "eve", "flo" } },
        { "UnfinishedVaults",
            [](PlayerLib& lib) -> void {
                lib.leftover(ANN_FOLDER + "/vault_light.json");
                lib.leftover(ANN_FOLDER + "/vault_dark.json");
                lib.leftover(ANN_FOLDER + "/vault_third.json");
            },
            { in_ann(Kind::UNFINISHED_WRITE, ANN_FOLDER + "/vault_light.json"),
                in_ann(Kind::UNFINISHED_WRITE, ANN_FOLDER + "/vault_dark.json"),
                in_ann(Kind::UNFINISHED_WRITE, ANN_FOLDER + "/vault_third.json") } },
        { "NameInCapitals",
            [](PlayerLib& lib) -> void { lib.write(ANN_FOLDER + "/Bob.character.json", "x"); },
            { in_ann(Kind::UNUSABLE_ENTRY, capitals) } },
        { "EndingInCapitals",
            [](PlayerLib& lib) -> void { lib.write(ANN_FOLDER + "/bob.Character.JSON", "x"); },
            { in_ann(Kind::UNUSABLE_ENTRY, ANN_FOLDER + "/bob.Character.JSON") } },
        { "NameWithASpace",
            [](PlayerLib& lib) -> void { lib.write(ANN_FOLDER + "/two words.character.json", "x"); },
            { in_ann(Kind::UNUSABLE_ENTRY, ANN_FOLDER + "/two words.character.json") } },
        { "NameTheStoreCannotHold",
            [](PlayerLib& lib) -> void { lib.folder(ANN_FOLDER + "/bob~.character.json"); },
            { in_ann(Kind::UNUSABLE_ENTRY, ANN_FOLDER + "/bob~.character.json") } },
        { "NameOutsideAscii",
            [](PlayerLib& lib) -> void { lib.write(ANN_FOLDER + "/b\xC3\xB6.character.json", "x"); },
            { in_ann(Kind::UNUSABLE_ENTRY, ANN_FOLDER + "/b\xC3\xB6.character.json") } },
        { "EverythingElse",
            [](PlayerLib& lib) -> void {
                lib.write(ANN_FOLDER + "/.character.json", "x");
                lib.write(ANN_FOLDER + "/.bob.character.json", "x");
                lib.write(ANN_FOLDER + "/bob.objects.json", "x");
                lib.write(ANN_FOLDER + "/notes~", "x");
                lib.write(ANN_FOLDER + "/b\xC3\xB6.txt", "x");
                lib.write(ANN_FOLDER + "/bob.character.json.bak", "x");
                lib.folder(ANN_FOLDER + "/backup");
                // Neither is beside a file of a character.
                lib.leftover(ANN_FOLDER + "/notes.txt");
                lib.leftover(ANN_FOLDER + "/Bob.character.json");
            },
            { } },
        { "OtherLink", [](PlayerLib& lib) -> void { lib.link(ANN_FOLDER + "/portrait", ADA_FILE); }, { } },
        { "UnlistableSubfolder",
            [](PlayerLib& lib) -> void {
                lib.folder(ANN_FOLDER + "/backup");
                lib.close(ANN_FOLDER + "/backup");
            },
            { } },
    };
}
INSTANTIATE_TEST_SUITE_P(Foreign, CharacterEntry, testing::ValuesIn(foreign_entries()), name_of);

// Ada stays in use, but some file of hers cannot be written.
std::vector<EntryCase> unfinished_writes()
{
    return {
        { "Character", [](PlayerLib& lib) -> void { lib.leftover(ADA_FILE); },
            { in_ann(Kind::UNFINISHED_WRITE, ADA_FILE, "ada") } },
        { "Gear",
            [](PlayerLib& lib) -> void {
                lib.write(ANN_FOLDER + "/account.json",
                    account_json("annie", ANN, { "ada", "cid", "sam" }));
                lib.leftover(ANN_FOLDER + "/ada.objects.json");
            },
            { in_ann(Kind::UNFINISHED_WRITE, ANN_FOLDER + "/ada.objects.json", "ada") } },
        { "GearAtTheUsualPathOfLinkedGear",
            [](PlayerLib& lib) -> void { lib.leftover(ANN_FOLDER + "/ada.objects.json"); },
            { in_ann(Kind::UNFINISHED_WRITE, ANN_FOLDER + "/ada.objects.json", "ada") } },
        // Her next save removes this file, so its leftover blocks that save as well.
        { "GearInASubfolder", [](PlayerLib& lib) -> void { lib.leftover(ADA_LINKED_GEAR); },
            { in_ann(Kind::UNFINISHED_WRITE, ADA_LINKED_GEAR, "ada") } },
        { "History", [](PlayerLib& lib) -> void { lib.leftover(ANN_FOLDER + "/ada.exploits.json"); },
            { in_ann(Kind::UNFINISHED_WRITE, ANN_FOLDER + "/ada.exploits.json", "ada") } },
        { "Backup", [](PlayerLib& lib) -> void { lib.leftover(ANN_FOLDER + "/ada.migration.json"); },
            { in_ann(Kind::UNFINISHED_WRITE, ANN_FOLDER + "/ada.migration.json", "ada") } },
        { "EmptyLeftover",
            [](PlayerLib& lib) -> void { lib.folder(ANN_FOLDER + "/.rots-txn-ada.character.json"); },
            { in_ann(Kind::UNFINISHED_WRITE, ADA_FILE, "ada") } },
        { "Several",
            [](PlayerLib& lib) -> void {
                lib.leftover(ADA_FILE);
                lib.leftover(ANN_FOLDER + "/ada.exploits.json");
            },
            { in_ann(Kind::UNFINISHED_WRITE, ADA_FILE, "ada"),
                in_ann(Kind::UNFINISHED_WRITE, ANN_FOLDER + "/ada.exploits.json", "ada") } },
    };
}
INSTANTIATE_TEST_SUITE_P(Unfinished, CharacterEntry, testing::ValuesIn(unfinished_writes()), name_of);

// Sam is listed, and only something other than his character file is there.
std::vector<EntryCase> missing_characters()
{
    const ScanProblem missing = in_ann(Kind::MISSING_CHARACTER, ANN_FOLDER, "sam");
    return {
        { "Gear", [](PlayerLib& lib) -> void { lib.write(ANN_FOLDER + "/sam.objects.json", "x"); },
            { missing } },
        { "History", [](PlayerLib& lib) -> void { lib.write(ANN_FOLDER + "/sam.exploits.json", "x"); },
            { missing } },
        { "Backup", [](PlayerLib& lib) -> void { lib.write(ANN_FOLDER + "/sam.migration.json", "x"); },
            { missing } },
        { "GearInASubfolder",
            [](PlayerLib& lib) -> void {
                lib.write(ANN_FOLDER + "/account.json",
                    account_json("annie", ANN, { "ada", "cid", "sam" },
                        R"(,"character_links":[{"character_name":"sam","object_path":"old/sam.objects.json"}])"));
                lib.write(ANN_FOLDER + "/old/sam.objects.json", "x");
            },
            { missing } },
        { "UnfinishedCharacter",
            [](PlayerLib& lib) -> void { lib.leftover(ANN_FOLDER + "/sam.character.json"); }, { missing } },
        { "UnfinishedGear",
            [](PlayerLib& lib) -> void { lib.leftover(ANN_FOLDER + "/sam.objects.json"); }, { missing } },
        { "UnfinishedHistory",
            [](PlayerLib& lib) -> void { lib.leftover(ANN_FOLDER + "/sam.exploits.json"); }, { missing } },
        { "UnfinishedBackup",
            [](PlayerLib& lib) -> void { lib.leftover(ANN_FOLDER + "/sam.migration.json"); }, { missing } },
        { "Everything",
            [](PlayerLib& lib) -> void {
                lib.write(ANN_FOLDER + "/sam.objects.json", "x");
                lib.write(ANN_FOLDER + "/sam.exploits.json", "x");
                lib.leftover(ANN_FOLDER + "/sam.character.json");
            },
            { missing } },
    };
}
INSTANTIATE_TEST_SUITE_P(Missing, CharacterEntry, testing::ValuesIn(missing_characters()), name_of);

// Which kind of problem this is, is left open.
TEST_F(PlayerScan, ReportsACharacterWithoutAFileWhoseGearFolderCannotBeListed)
{
    lib.write(ANN_FOLDER + "/account.json",
        account_json("annie", ANN, { "ada", "cid", "sam" },
            R"(,"character_links":[{"character_name":"sam","object_path":"attic/sam.objects.json"}])"));
    lib.folder(ANN_FOLDER + "/attic");
    EXPECT_TRUE(scan_characters().problems.empty());
    for (const bool closed : { false, true }) {
        SCOPED_TRACE(closed);
        if (closed) {
            lib.close(ANN_FOLDER + "/attic");
        } else {
            lib.hide_contents(ANN_FOLDER + "/attic");
        }
        if (!lib.unsupported.empty()) {
            GTEST_SKIP() << lib.unsupported;
        }
        const std::vector<ScanProblem> problems = scan_characters().problems;
        ASSERT_EQ(problems.size(), 1u);
        EXPECT_EQ(problems.front().character, "sam");
        EXPECT_EQ(problems.front().folder_email, ANN);
        EXPECT_EQ(usable_characters(), HEALTHY_CHARACTERS);
    }
}

// A way for Ada's own file to be damaged.
struct DamageCase {
    std::string name; // Names the test.
    void (*make)(PlayerLib& lib); // Damages the file.
    StoreError error; // What loading or saving her must report.
    bool erasable = false; // True when she can still be erased.
    // The ID she can still be archived under, or 0 when no archive is possible.
    std::uint64_t archive_id = 0;
};

void PrintTo(const DamageCase& damage, std::ostream* out_stream) { *out_stream << damage.name; }

class DamagedCharacter : public PlayerScan, public testing::WithParamInterface<DamageCase> { };

INSTANTIATE_TEST_SUITE_P(File, DamagedCharacter,
    testing::Values(
        DamageCase { "Undecodable", [](PlayerLib& lib) -> void { lib.write(ADA_FILE, "damaged"); },
            StoreError::CORRUPT_DATA, true },
        DamageCase { "Empty", [](PlayerLib& lib) -> void { lib.write(ADA_FILE, ""); },
            StoreError::CORRUPT_DATA, true },
        DamageCase { "WithoutAnId",
            [](PlayerLib& lib) -> void { lib.write(ADA_FILE, character_json_without_id()); },
            StoreError::CORRUPT_DATA, true },
        DamageCase { "WithoutAName",
            [](PlayerLib& lib) -> void { lib.write(ADA_FILE, character_json_named("")); },
            StoreError::CORRUPT_DATA, true },
        DamageCase { "WithANameNobodyCouldHave",
            [](PlayerLib& lib) -> void {
                lib.write(ADA_FILE, character_json_named("Not A Name"));
            },
            StoreError::CORRUPT_DATA, true },
        DamageCase { "IdAboveTheServersLimit",
            [](PlayerLib& lib) -> void {
                lib.write(ADA_FILE, character_json("Ada", HIGHEST_ID + 1));
            },
            StoreError::CORRUPT_DATA, true, HIGHEST_ID + 1 },
        DamageCase { "OwnersIdAboveTheServersLimit",
            [](PlayerLib& lib) -> void {
                lib.write(ADA_FILE, character_json("Ada", ADA_ID, HIGHEST_ID + 1));
            },
            StoreError::CORRUPT_DATA, true, ADA_ID },
        DamageCase { "Unreadable", [](PlayerLib& lib) -> void { lib.close(ADA_FILE); },
            StoreError::IO_FAILURE },
        DamageCase { "AFolder",
            [](PlayerLib& lib) -> void {
                lib.remove(ADA_FILE);
                lib.folder(ADA_FILE);
            },
            StoreError::CORRUPT_DATA },
        DamageCase { "ALink",
            [](PlayerLib& lib) -> void {
                lib.write("elsewhere/ada.character.json", character_json("Ada", ADA_ID));
                lib.remove(ADA_FILE);
                lib.link(ADA_FILE, "elsewhere/ada.character.json");
            },
            StoreError::CORRUPT_DATA }),
    [](const testing::TestParamInfo<DamageCase>& info) -> std::string { return info.param.name; });

TEST_P(DamagedCharacter, IsSetAsideWithoutHarmToAnyoneElse)
{
    GetParam().make(lib);
    if (!lib.unsupported.empty()) {
        GTEST_SKIP() << lib.unsupported;
    }
    EXPECT_EQ(to_text(scan_characters().problems),
        to_text({ in_ann(Kind::DAMAGED_CHARACTER, ADA_FILE, "ada") }));
    std::set<std::string> others = HEALTHY_CHARACTERS;
    others.erase("ann@example.com/Ada 6501 10");
    EXPECT_EQ(usable_characters(), others);
    EXPECT_EQ(usable_accounts(), HEALTHY_ACCOUNTS);
    EXPECT_TRUE(scan_accounts().problems.empty());
    EXPECT_TRUE(reserved_names().empty()) << "Ann still lists the name";
    expect_everyone_else_carries_on();

    // Her account can still get a new character, and lose or rename another.
    EXPECT_EQ(error_of(apply([&](TransactionGuard& batch) -> StoreStatus {
        return players->save_character(batch, ANN, make_character("Sam", 6504));
    })),
        std::nullopt);
    EXPECT_EQ(error_of(apply([&](TransactionGuard& batch) -> StoreStatus {
        return players->rename_character(batch, SAM, make_character("Samwise", 6504));
    })),
        std::nullopt);
    EXPECT_EQ(error_of(apply([&](TransactionGuard& batch) -> StoreStatus {
        return players->delete_character(batch, { ANN, "Samwise" }, Removal::ARCHIVE);
    })),
        std::nullopt);
    expect_discreet_log();
}

TEST_P(DamagedCharacter, IsNeitherLoadedNorOverwritten)
{
    const DamageCase& damage = GetParam();
    damage.make(lib);
    if (!lib.unsupported.empty()) {
        GTEST_SKIP() << lib.unsupported;
    }
    EXPECT_EQ(error_of(players->load_character(ADA)), damage.error);
    const CharacterRecord ada = make_character("Ada", ADA_ID, 11);
    expect_refused(damage.error, [&](TransactionGuard& batch) -> StoreStatus {
        return players->save_character(batch, ANN, ada);
    });
    expect_refused(damage.error, [&](TransactionGuard& batch) -> StoreStatus {
        return players->save_inventory(batch, ADA, { });
    });
    expect_refused(damage.error, [&](TransactionGuard& batch) -> StoreStatus {
        return players->append(batch, ADA, { ExploitEntry { } });
    });
    expect_refused(damage.error, [&](TransactionGuard& batch) -> StoreStatus {
        return players->rename_character(batch, ADA, make_character("Rob", ADA_ID));
    });
    expect_refused(damage.error, [&](TransactionGuard& batch) -> StoreStatus {
        return players->rename_character(batch, CID, make_character("Ada", 6502));
    });
}

TEST_P(DamagedCharacter, CanBeArchivedOnlyWhileItsOwnIdCanBeRead)
{
    const DamageCase& damage = GetParam();
    damage.make(lib);
    if (!lib.unsupported.empty()) {
        GTEST_SKIP() << lib.unsupported;
    }
    const auto archive = [&](TransactionGuard& batch) -> StoreStatus {
        return players->delete_character(batch, ADA, Removal::ARCHIVE);
    };
    if (damage.archive_id == 0) {
        expect_refused(damage.error, archive);
        return;
    }

    const std::string character = bytes(ADA_FILE);
    const std::string gear = bytes(ADA_LINKED_GEAR);
    EXPECT_EQ(error_of(apply(archive)), std::nullopt);
    const std::string folder = "archive/" + std::to_string(damage.archive_id) + "/";
    EXPECT_EQ(bytes(folder + ADA_FILE), character);
    EXPECT_EQ(bytes(folder + ADA_LINKED_GEAR), gear);
    EXPECT_FALSE(present(ADA_FILE));
    EXPECT_FALSE(present(ADA_LINKED_GEAR));
}

TEST_P(DamagedCharacter, CanBeErasedWhenItsFileIsOnlyUndecodable)
{
    const DamageCase& damage = GetParam();
    damage.make(lib);
    if (!lib.unsupported.empty()) {
        GTEST_SKIP() << lib.unsupported;
    }
    const std::map<std::string, std::string> before = lib.tree();
    const StoreStatus erased = apply([&](TransactionGuard& batch) -> StoreStatus {
        return players->delete_character(batch, ADA, Removal::ERASE);
    });
    if (damage.erasable) {
        EXPECT_EQ(error_of(erased), std::nullopt);
        EXPECT_FALSE(present(ADA_FILE));
        EXPECT_FALSE(present(ADA_LINKED_GEAR));
    } else {
        EXPECT_FALSE(erased);
        EXPECT_EQ(lib.tree(), before);
    }
}

TEST_F(PlayerScan, ReportsADamagedCharacterOnceWhenItsLastSaveWasCutShort)
{
    lib.write(ADA_FILE, "damaged");
    lib.leftover(ADA_FILE);
    lib.leftover(ANN_FOLDER + "/ada.exploits.json");
    EXPECT_EQ(to_text(scan_characters().problems),
        to_text({ in_ann(Kind::DAMAGED_CHARACTER, ADA_FILE, "ada") }));
    EXPECT_EQ(usable_characters().size(), 2u);
    expect_everyone_else_carries_on();
}

TEST_F(PlayerScan, LeavesAMissingCharacterToStaffWhateverRemainsOfIt)
{
    for (const std::string_view suffix : CHARACTER_FILES) {
        const std::string file = ANN_FOLDER + "/sam" + std::string(suffix);
        for (const bool unfinished : { false, true }) {
            if (!unfinished && suffix == CHARACTER_FILES.front()) {
                continue; // With this file the character is not missing.
            }
            SCOPED_TRACE(file + (unfinished ? " unfinished" : ""));
            if (unfinished) {
                lib.leftover(file);
            } else {
                lib.write(file, "x");
            }
            EXPECT_EQ(error_of(players->load_character(SAM)), StoreError::NOT_FOUND);
            expect_refused(StoreError::CONFLICT, [&](TransactionGuard& batch) -> StoreStatus {
                return players->reserve_unsaved(batch, SAM);
            });
            lib.remove(file);
            lib.remove(ANN_FOLDER + "/.rots-txn-sam" + std::string(suffix));
        }
    }
    EXPECT_EQ(error_of(apply([&](TransactionGuard& batch) -> StoreStatus {
        return players->reserve_unsaved(batch, SAM);
    })),
        std::nullopt)
        << "Nothing remains, so Sam was never saved";
}

TEST_F(PlayerScan, LeavesAMissingCharacterWithUnfinishedGearInASubfolderToStaff)
{
    lib.write(ANN_FOLDER + "/account.json",
        account_json("annie", ANN, { "ada", "cid", "sam" },
            R"(,"character_links":[{"character_name":"sam","object_path":"old/sam.objects.json"}])"));
    lib.leftover(ANN_FOLDER + "/old/sam.objects.json");
    EXPECT_EQ(to_text(scan_characters().problems),
        to_text({ in_ann(Kind::MISSING_CHARACTER, ANN_FOLDER, "sam") }));
    expect_refused(StoreError::CONFLICT, [&](TransactionGuard& batch) -> StoreStatus {
        return players->reserve_unsaved(batch, SAM);
    });
}

TEST_F(PlayerScan, ReportsEveryProblemAtOnceAndKeepsTheRestInUse)
{
    lib.write("accounts/A-E/login.json", "damaged");
    lib.write("accounts/F-J/finn@example.com/account.json", "damaged");
    lib.write("accounts/F-J/finn@example.com/bob.character.json", "x");
    lib.write("accounts/K-O/bea@example.com/account.json", account_json("beatrix", BEA, { "dee" }));
    lib.write("accounts/ZZZ/7up@example.com/vault_dark.json", "x");
    lib.write("accounts/old/pam@example.com/account.json", "x");
    lib.leftover(KIM_FOLDER + "/account.json");
    lib.write(ADA_FILE, "damaged");
    lib.write(ANN_FOLDER + "/eve.character.json", "x");
    lib.write(ANN_FOLDER + "/sam.objects.json", "x");
    lib.leftover(ANN_FOLDER + "/cid.exploits.json");
    lib.leftover(ANN_FOLDER + "/flo.character.json");
    ASSERT_EQ(lib.unsupported, "");

    EXPECT_EQ(to_text(scan_accounts().problems),
        to_text({ with_account(Kind::OLD_ACCOUNT_RECORD, "accounts/A-E/login.json"),
            with_account(Kind::DAMAGED_ACCOUNT, "accounts/F-J/finn@example.com", "finn@example.com"),
            with_account(Kind::MISPLACED_ACCOUNT, "accounts/K-O/bea@example.com", BEA, BEA, "beatrix"),
            with_account(Kind::ACCOUNT_WITHOUT_RECORD, "accounts/ZZZ/7up@example.com", "7up@example.com"),
            with_account(Kind::DAMAGED_ACCOUNT, "accounts/old/pam@example.com", "pam@example.com"),
            with_account(Kind::UNFINISHED_WRITE, KIM_FOLDER + "/account.json", std::string(KIM),
                std::string(KIM), "kimberly") }));
    EXPECT_EQ(to_text(scan_characters().problems),
        to_text({ in_ann(Kind::DAMAGED_CHARACTER, ADA_FILE, "ada"),
            in_ann(Kind::UNLISTED_CHARACTER, ANN_FOLDER + "/eve.character.json", "eve"),
            in_ann(Kind::MISSING_CHARACTER, ANN_FOLDER, "sam"),
            in_ann(Kind::UNFINISHED_WRITE, ANN_FOLDER + "/cid.exploits.json", "cid"),
            in_ann(Kind::UNFINISHED_WRITE, ANN_FOLDER + "/flo.character.json", "flo") }));
    EXPECT_EQ(reserved_names(), (std::vector<std::string> { "bob", "dee", "eve", "flo" }));
    EXPECT_EQ(usable_accounts(), HEALTHY_ACCOUNTS);
    EXPECT_EQ(usable_characters(),
        (std::set<std::string> { "ann@example.com/Cid 6502 10", "kim@example.com/Kay 6503 10" }));
    expect_discreet_log();
    expect_saved(KAY);
}

TEST_F(PlayerScan, LeavesDuplicatedCharactersToTheRepository)
{
    // The files alone are in order. The repository compares accounts with one another.
    const std::string pam_folder = "accounts/P-T/pam@example.com";
    lib.write(pam_folder + "/account.json", account_json("pamela", "pam@example.com", { "ada" }));
    lib.write(pam_folder + "/ada.character.json", character_json("Ada", ADA_ID));
    std::set<std::string> expected = HEALTHY_CHARACTERS;
    expected.insert("pam@example.com/Ada 6501 10");
    EXPECT_EQ(usable_characters(), expected);
    EXPECT_TRUE(scan_accounts().problems.empty());
    EXPECT_TRUE(scan_characters().problems.empty());
}

// Ann also lists Bob, whose file still holds the name Ada, as after the server's own rename.
class FileOfAnotherName : public PlayerScan {
protected:
    void SetUp() override
    {
        PlayerScan::SetUp();
        ASSERT_FALSE(HasFatalFailure());
        lib.write(ANN_FOLDER + "/account.json",
            account_json("annie", ANN, { "ada", "cid", "sam", "bob" }, ANN_LINKS));
        lib.write(BOB_FILE, bob_bytes);
        lib.write(ANN_FOLDER + "/bob.exploits.json", R"({"version":1,"records":[]})");
    }

    // Returns the name inside one of Ann's character files.
    std::string stored_name(const std::string& file) const
    {
        const codec::Result<CharacterRecord> stored = codec::decode_character(bytes(file));
        EXPECT_TRUE(stored) << file;
        if (!stored) {
            return { };
        }
        return stored.value()->name;
    }

    const CharacterKey bob { ANN, "bob" }; // The character.
    const std::string bob_bytes = character_json("Ada", BOB_ID); // His file at first.
};

TEST_F(FileOfAnotherName, IsLoadedUnderTheNameAskedFor)
{
    for (const std::string_view asked : { "bob", "Bob", "BOB", "bOB" }) {
        const StoreResult<CharacterRecord> loaded = players->load_character({ ANN, asked });
        ASSERT_TRUE(loaded) << asked;
        EXPECT_EQ(loaded.value()->name, "Bob") << asked;
        EXPECT_EQ(loaded.value()->persistent_id, PersistentId { BOB_ID });
    }
    std::set<std::string> expected = HEALTHY_CHARACTERS;
    expected.insert("ann@example.com/Bob 6509 10");
    EXPECT_EQ(usable_characters(), expected);
    EXPECT_TRUE(scan_characters().problems.empty());
    EXPECT_EQ(bytes(BOB_FILE), bob_bytes);
    expect_everyone_else_carries_on();
}

TEST_F(FileOfAnotherName, KeepsASpellingThatDiffersOnlyInLetterCase)
{
    lib.write(BOB_FILE, character_json("bOb", BOB_ID));
    for (const std::string_view asked : { "bob", "BOB" }) {
        const StoreResult<CharacterRecord> loaded = players->load_character({ ANN, asked });
        ASSERT_TRUE(loaded);
        EXPECT_EQ(loaded.value()->name, "bOb");
    }
    EXPECT_EQ(usable_characters().count("ann@example.com/bOb 6509 10"), 1u);
}

TEST_F(FileOfAnotherName, KeepsAnInitialThatIsNoLetter)
{
    lib.write(ANN_FOLDER + "/7up.character.json", bob_bytes);
    const StoreResult<CharacterRecord> loaded = players->load_character({ ANN, "7UP" });
    ASSERT_TRUE(loaded);
    EXPECT_EQ(loaded.value()->name, "7up");
}

TEST_F(FileOfAnotherName, IsCorrectedByTheNextSave)
{
    // Gear and history alone leave the character's own file as it is.
    ASSERT_EQ(error_of(apply([&](TransactionGuard& batch) -> StoreStatus {
        return players->save_inventory(batch, bob, { });
    })),
        std::nullopt);
    ASSERT_EQ(error_of(apply([&](TransactionGuard& batch) -> StoreStatus {
        return players->append(batch, bob, { ExploitEntry { } });
    })),
        std::nullopt);
    EXPECT_EQ(bytes(BOB_FILE), bob_bytes);

    expect_saved(bob);
    EXPECT_EQ(stored_name(BOB_FILE), "Bob");
    EXPECT_EQ(stored_name(ADA_FILE), "Ada");
}

TEST_F(FileOfAnotherName, KeepsItsIdInASave)
{
    expect_refused(StoreError::CONFLICT, [&](TransactionGuard& batch) -> StoreStatus {
        return players->save_character(batch, ANN, make_character("Bob", ADA_ID));
    });
}

TEST_F(FileOfAnotherName, CanBeRenamed)
{
    const StoreResult<CharacterRecord> loaded = players->load_character(bob);
    ASSERT_TRUE(loaded);
    CharacterRecord renamed = *loaded.value();
    renamed.name = "Rob";
    ASSERT_EQ(error_of(apply([&](TransactionGuard& batch) -> StoreStatus {
        return players->rename_character(batch, bob, renamed);
    })),
        std::nullopt);
    EXPECT_EQ(stored_name(ANN_FOLDER + "/rob.character.json"), "Rob");
    EXPECT_TRUE(present(ANN_FOLDER + "/rob.exploits.json"));
    EXPECT_FALSE(present(BOB_FILE));
}

TEST_F(FileOfAnotherName, KeepsItsPlaceWhenAnotherCharacterIsRenamed)
{
    expect_refused(StoreError::CONFLICT, [&](TransactionGuard& batch) -> StoreStatus {
        return players->rename_character(batch, CID, make_character("Bob", 6502));
    });
}

TEST_F(FileOfAnotherName, IsArchivedByteForByte)
{
    ASSERT_EQ(error_of(apply([&](TransactionGuard& batch) -> StoreStatus {
        return players->delete_character(batch, bob, Removal::ARCHIVE);
    })),
        std::nullopt);
    EXPECT_EQ(bytes("archive/6509/" + BOB_FILE), bob_bytes);
    EXPECT_FALSE(present(BOB_FILE));
}

TEST_F(PlayerScan, SavesANewAccountOnlyWhereNothingButATemporaryRecordIsKept)
{
    AccountRecord bea;
    bea.account_name = "beatrix";
    bea.normalized_email = BEA;
    const std::vector<std::pair<std::string, void (*)(PlayerLib&)>> occupied {
        { "a character",
            [](PlayerLib& lib) -> void { lib.write(BEA_FOLDER + "/bob.character.json", "x"); } },
        { "a vault", [](PlayerLib& lib) -> void { lib.write(BEA_FOLDER + "/vault_light.json", "x"); } },
        { "a hidden file", [](PlayerLib& lib) -> void { lib.write(BEA_FOLDER + "/.keep", "x"); } },
        { "an unfinished temporary record",
            [](PlayerLib& lib) -> void { lib.leftover(BEA_FOLDER + "/account.json.tmp"); } },
        { "a temporary record in capitals",
            [](PlayerLib& lib) -> void { lib.write(BEA_FOLDER + "/account.json.TMP", "x"); } },
        { "an empty subfolder", [](PlayerLib& lib) -> void { lib.folder(BEA_FOLDER + "/old"); } },
        { "an unfinished record",
            [](PlayerLib& lib) -> void { lib.leftover(BEA_FOLDER + "/account.json"); } },
        { "a name the store cannot hold",
            [](PlayerLib& lib) -> void { lib.write(BEA_FOLDER + "/notes~", "x"); } },
        { "a temporary record and more",
            [](PlayerLib& lib) -> void {
                lib.write(BEA_FOLDER + "/account.json.tmp", "x");
                lib.write(BEA_FOLDER + "/bob.objects.json", "x");
            } },
    };
    for (const auto& [name, make] : occupied) {
        SCOPED_TRACE(name);
        make(lib);
        expect_refused(StoreError::CONFLICT, [&](TransactionGuard& batch) -> StoreStatus {
            return players->save(batch, bea);
        });
        lib.remove(BEA_FOLDER);
    }

    lib.folder(BEA_FOLDER);
    EXPECT_EQ(error_of(save_account(bea)), std::nullopt) << "An empty folder is free";
    lib.remove(BEA_FOLDER);
    lib.write(BEA_FOLDER + "/account.json.tmp", "x");
    EXPECT_EQ(error_of(save_account(bea)), std::nullopt);
    EXPECT_TRUE(players->load_by_email(BEA));
    expect_discreet_log();
}

TEST_F(PlayerScan, SavesNoNewAccountWhereItsFolderCannotBeListed)
{
    lib.write(BEA_FOLDER + "/bob.character.json", "x");
    lib.hide_contents(BEA_FOLDER);
    if (!lib.unsupported.empty()) {
        GTEST_SKIP() << lib.unsupported;
    }
    AccountRecord bea;
    bea.account_name = "beatrix";
    bea.normalized_email = BEA;
    EXPECT_NE(error_of(save_account(bea)), std::nullopt);
    lib.open_all();
    EXPECT_FALSE(present(BEA_FOLDER + "/account.json"));
    EXPECT_EQ(bytes(BEA_FOLDER + "/bob.character.json"), "x");
}

TEST_F(PlayerScan, SavesANewAccountTogetherWithItsFirstCharacter)
{
    AccountRecord bea;
    bea.account_name = "beatrix";
    bea.normalized_email = BEA;
    bea.characters = { "bob" };
    ASSERT_EQ(error_of(apply([&](TransactionGuard& batch) -> StoreStatus {
        const StoreStatus staged
            = players->save_character(batch, BEA, make_character("Bob", BOB_ID));
        if (!staged) {
            return staged;
        }
        return players->save(batch, bea);
    })),
        std::nullopt);
    EXPECT_TRUE(scan_accounts().problems.empty());
    EXPECT_EQ(usable_characters().count("bea@example.com/Bob 6509 10"), 1u);
}

TEST_F(PlayerScan, UsesACharacterWithTheHighestIdsTheServerCanHold)
{
    lib.write(ADA_FILE, character_json("Ada", HIGHEST_ID, HIGHEST_ID));
    EXPECT_TRUE(scan_characters().problems.empty());
    EXPECT_EQ(usable_characters().count("ann@example.com/Ada 2147483647 10"), 1u);
    expect_saved(ADA);
}

TEST_F(PlayerScan, RefusesGearWithALoaderTheServerCannotHold)
{
    const std::string usual_gear = KIM_FOLDER + "/kay.objects.json";
    for (const bool followers_gear : { false, true }) {
        SCOPED_TRACE(followers_gear);
        for (const std::uint64_t loader : { HIGHEST_ID, HIGHEST_ID + 1 }) {
            ObjectRecord object;
            object.loaded_by = PersistentId { loader };
            InventoryBundleRecord inventory;
            if (followers_gear) {
                inventory.followers.emplace_back().objects.push_back(object);
            } else {
                inventory.objects.push_back(object);
            }
            const codec::Result<std::string> encoded = codec::encode_inventory(inventory);
            ASSERT_TRUE(encoded);
            for (const auto& [key, path] : { std::pair<CharacterKey, std::string> { KAY, usual_gear },
                     std::pair<CharacterKey, std::string> { ADA, ADA_LINKED_GEAR } }) {
                lib.write(path, *encoded.value());
                std::optional<StoreError> expected;
                if (loader > HIGHEST_ID) {
                    expected = StoreError::CORRUPT_DATA;
                }
                EXPECT_EQ(error_of(players->load_inventory(key)), expected) << path << loader;
                EXPECT_EQ(bytes(path), *encoded.value());
            }
        }
    }
    EXPECT_TRUE(scan_characters().problems.empty()) << "Scans do not read gear";
}

// A leftover beside one file, and whether Ada can be saved, renamed and deleted over it.
struct LeftoverCase {
    std::string name; // Names the test.
    std::string file; // What the unfinished write lies beside.
    bool linked_gear = true; // Whether Ann's record says that Ada's gear is in a subfolder.
    bool writable = false; // Whether a save of Ada with her gear and history goes ahead.
    bool removable = false; // Whether Ada can be renamed and deleted.
};

void PrintTo(const LeftoverCase& leftover, std::ostream* out_stream)
{
    *out_stream << leftover.name;
}

class LeftoverBesideAda : public PlayerScan, public testing::WithParamInterface<LeftoverCase> {
protected:
    void SetUp() override
    {
        PlayerScan::SetUp();
        ASSERT_FALSE(HasFatalFailure());
        if (!GetParam().linked_gear) {
            lib.write(ANN_FOLDER + "/account.json",
                account_json("annie", ANN, { "ada", "cid", "sam" }));
            lib.remove(ANN_FOLDER + "/old");
            lib.write(ANN_FOLDER + "/ada.objects.json", gear_json(15));
        }
    }

    // Asks the store and checks that this changes no file.
    std::optional<StoreError> writable_error(CharacterKey key)
    {
        const std::map<std::string, std::string> before = lib.tree();
        const std::optional<StoreError> error = error_of(players->check_writable(key));
        EXPECT_EQ(lib.tree(), before);
        return error;
    }
};

INSTANTIATE_TEST_SUITE_P(File, LeftoverBesideAda,
    testing::Values(LeftoverCase { "Character", ADA_FILE },
        LeftoverCase { "CharacterWithUsualGear", ADA_FILE, false },
        LeftoverCase { "History", ANN_FOLDER + "/ada.exploits.json" },
        LeftoverCase { "HistoryWithUsualGear", ANN_FOLDER + "/ada.exploits.json", false },
        LeftoverCase { "UsualGear", ANN_FOLDER + "/ada.objects.json", false },
        LeftoverCase { "LinkedGear", ADA_LINKED_GEAR },
        LeftoverCase { "UsualPathOfLinkedGear", ANN_FOLDER + "/ada.objects.json" },
        // No save touches the backup, but a rename or a deletion would.
        LeftoverCase { "Backup", ANN_FOLDER + "/ada.migration.json", true, true },
        LeftoverCase { "BackupWithUsualGear", ANN_FOLDER + "/ada.migration.json", false, true },
        // Saving linked gear also writes the account.
        LeftoverCase { "AccountWithLinkedGear", ANN_FOLDER + "/account.json", true, false, true },
        LeftoverCase { "AccountWithUsualGear", ANN_FOLDER + "/account.json", false, true, true },
        LeftoverCase { "SubfolderNoLinkNames", ADA_LINKED_GEAR, false, true, true },
        LeftoverCase { "Vault", ANN_FOLDER + "/vault_light.json", true, true, true },
        LeftoverCase { "VaultWithUsualGear", ANN_FOLDER + "/vault_dark.json", false, true, true },
        LeftoverCase { "AnotherCharacter", ANN_FOLDER + "/cid.character.json", true, true, true },
        LeftoverCase { "NothingOfHers", ANN_FOLDER + "/ada.txt", true, true, true }),
    [](const testing::TestParamInfo<LeftoverCase>& info) -> std::string { return info.param.name; });

TEST_P(LeftoverBesideAda, KeepsHerOutOfTheGameExactlyWhenItBlocksASave)
{
    const LeftoverCase& leftover = GetParam();
    EXPECT_EQ(writable_error(ADA), std::nullopt) << "Before anything went wrong";
    EXPECT_TRUE(scan_characters().problems.empty());

    // Made after the scan, so only a look at the files can tell.
    lib.leftover(leftover.file);
    const std::map<std::string, std::string> before = lib.tree();
    if (leftover.writable) {
        EXPECT_EQ(writable_error(ADA), std::nullopt);
        expect_saved(ADA);
        return;
    }
    EXPECT_EQ(writable_error(ADA), StoreError::RECOVERY_REQUIRED);
    EXPECT_EQ(writable_error({ ANN, "ADA" }), StoreError::RECOVERY_REQUIRED);
    EXPECT_EQ(writable_error(KAY), std::nullopt);
    EXPECT_EQ(lib.tree(), before);
}

TEST_P(LeftoverBesideAda, IsNeverStrandedByARenameOrADeletion)
{
    const LeftoverCase& leftover = GetParam();
    lib.leftover(leftover.file);
    const auto rename = [&](TransactionGuard& batch) -> StoreStatus {
        return players->rename_character(batch, ADA, make_character("Rob", ADA_ID));
    };
    if (leftover.removable) {
        EXPECT_EQ(error_of(apply(rename)), std::nullopt);
        EXPECT_EQ(error_of(apply([&](TransactionGuard& batch) -> StoreStatus {
            return players->delete_character(batch, { ANN, "Rob" }, Removal::ARCHIVE);
        })),
            std::nullopt);
        return;
    }

    expect_refused(StoreError::CONFLICT, rename);
    for (const Removal removal : { Removal::ARCHIVE, Removal::ERASE }) {
        expect_refused(StoreError::CONFLICT, [&](TransactionGuard& batch) -> StoreStatus {
            return players->delete_character(batch, ADA, removal);
        });
    }
}

TEST_F(PlayerScan, StoresNoFirstSaveOverALeftover)
{
    const CharacterRecord sam = make_character("Sam", 6504);
    const auto save_first = [&](TransactionGuard& batch) -> StoreStatus {
        return players->save_character(batch, ANN, sam);
    };
    const auto rename_onto = [&](TransactionGuard& batch) -> StoreStatus {
        return players->rename_character(batch, CID, make_character("Sam", 6502));
    };
    for (const std::string_view suffix : CHARACTER_FILES) {
        SCOPED_TRACE(suffix);
        const std::string file = ANN_FOLDER + "/sam" + std::string(suffix);
        lib.leftover(file);
        expect_refused(StoreError::CONFLICT, save_first);
        expect_refused(StoreError::CONFLICT, rename_onto);
        lib.remove(ANN_FOLDER + "/.rots-txn-sam" + std::string(suffix));
    }

    // Nor over one where his account says that his gear would be.
    lib.write(ANN_FOLDER + "/account.json",
        account_json("annie", ANN, { "ada", "cid", "sam" },
            R"(,"character_links":[{"character_name":"sam","object_path":"old/sam.objects.json"}])"));
    lib.leftover(ANN_FOLDER + "/old/sam.objects.json");
    expect_refused(StoreError::CONFLICT, save_first);
    lib.remove(ANN_FOLDER + "/old/.rots-txn-sam.objects.json");
    EXPECT_EQ(error_of(apply(save_first)), std::nullopt);
}

TEST_F(PlayerScan, TellsWhetherACharacterCanBeSavedWhateverIsSavedOfIt)
{
    const auto writable_error = [this](CharacterKey key) -> std::optional<StoreError> {
        return error_of(players->check_writable(key));
    };
    EXPECT_EQ(writable_error(SAM), std::nullopt) << "Never saved";
    lib.leftover(ANN_FOLDER + "/sam.objects.json");
    EXPECT_EQ(writable_error(SAM), StoreError::RECOVERY_REQUIRED);
    lib.write(ADA_FILE, "damaged");
    EXPECT_EQ(writable_error(ADA), std::nullopt) << "Only leftovers matter";

    EXPECT_EQ(writable_error({ ANN, "two words" }), StoreError::INVALID_ARGUMENT);
    EXPECT_EQ(writable_error({ ANN, "" }), StoreError::INVALID_ARGUMENT);
    EXPECT_EQ(writable_error({ ANN, "../ada" }), StoreError::INVALID_ARGUMENT);
    EXPECT_EQ(writable_error({ "ANN@example.com", "ada" }), StoreError::INVALID_ARGUMENT);
    EXPECT_EQ(writable_error({ "nobody", "ada" }), StoreError::INVALID_ARGUMENT);

    for (const std::string gear : { "../ada.objects.json", "old/cid.objects.json" }) {
        lib.write(ANN_FOLDER + "/account.json",
            account_json("annie", ANN, { "ada", "cid", "sam" },
                R"(,"character_links":[{"character_name":"ada","object_path":")" + gear + R"("}])"));
        EXPECT_EQ(writable_error(ADA), StoreError::CORRUPT_DATA) << gear << " is not Ada's";
        EXPECT_EQ(writable_error(CID), std::nullopt) << "Only her link is wrong";
    }

    lib.write(ANN_FOLDER + "/account.json", "damaged");
    EXPECT_EQ(writable_error(CID), StoreError::CORRUPT_DATA);
    expect_discreet_log();
}

TEST_F(PlayerScan, CannotTellWhetherACharacterOfAnUnreadableAccountCanBeSaved)
{
    lib.close(ANN_FOLDER + "/account.json");
    if (!lib.unsupported.empty()) {
        GTEST_SKIP() << lib.unsupported;
    }
    EXPECT_EQ(error_of(players->check_writable(CID)), StoreError::IO_FAILURE);
    EXPECT_EQ(error_of(players->check_writable(KAY)), std::nullopt);
}

TEST_F(PlayerScan, CannotTellWhetherACharacterInAnUnlistableFolderCanBeSaved)
{
    // Its files can still be opened by name, so only a listing notices.
    lib.hide_contents(ANN_FOLDER);
    if (!lib.unsupported.empty()) {
        GTEST_SKIP() << lib.unsupported;
    }
    EXPECT_EQ(error_of(players->check_writable(ADA)), StoreError::IO_FAILURE);
    EXPECT_EQ(error_of(players->check_writable(CID)), StoreError::IO_FAILURE);
    EXPECT_EQ(error_of(players->check_writable(KAY)), std::nullopt);
    lib.open_all();
    EXPECT_EQ(error_of(players->check_writable(ADA)), std::nullopt);

    for (const bool closed : { false, true }) {
        SCOPED_TRACE(closed);
        if (closed) {
            lib.close(ANN_FOLDER + "/old");
        } else {
            lib.hide_contents(ANN_FOLDER + "/old");
        }
        EXPECT_EQ(error_of(players->check_writable(ADA)), StoreError::IO_FAILURE);
        EXPECT_EQ(error_of(players->check_writable(CID)), std::nullopt) << "Her gear is elsewhere";
        lib.open_all();
    }
}

TEST_F(PlayerScan, CannotSaveACharacterWhereSomethingElseStandsInAFilesPlace)
{
    const std::string usual_gear = ANN_FOLDER + "/ada.objects.json";
    lib.write("elsewhere/file", "x");
    for (const std::string& file : { ADA_FILE, ADA_LINKED_GEAR, usual_gear }) {
        for (const bool link : { false, true }) {
            SCOPED_TRACE(file + (link ? " link" : " folder"));
            const std::map<std::string, std::string> healthy = lib.tree();
            lib.remove(file);
            if (link) {
                lib.link(file, "elsewhere/file");
                if (!lib.unsupported.empty()) {
                    GTEST_SKIP() << lib.unsupported;
                }
            } else {
                lib.folder(file);
            }
            const std::map<std::string, std::string> before = lib.tree();
            EXPECT_EQ(error_of(players->check_writable(ADA)), StoreError::CORRUPT_DATA);
            EXPECT_EQ(error_of(players->check_writable(CID)), std::nullopt);
            EXPECT_EQ(lib.tree(), before);
            lib.remove(file);
            if (file == ADA_FILE) {
                lib.write(file, character_json("Ada", ADA_ID));
            } else if (file == ADA_LINKED_GEAR) {
                lib.write(file, gear_json(15));
            }
            ASSERT_EQ(lib.tree(), healthy);
        }
    }
    EXPECT_EQ(error_of(players->check_writable(ADA)), std::nullopt);

    // The same for a character whose gear is at the usual path.
    lib.folder(ANN_FOLDER + "/cid.objects.json");
    EXPECT_EQ(error_of(players->check_writable(CID)), StoreError::CORRUPT_DATA);
}

TEST_F(PlayerScan, TellsAnotherStoresBatchFromDamage)
{
    AtomicFileStore other(root, *this, nullptr, KeyRules::GAME_FOLDERS);
    const std::map<std::string, std::string> before = lib.tree();
    const std::vector<std::pair<std::string, std::function<StoreStatus(TransactionGuard&)>>> calls {
        { "save_inventory",
            [this](TransactionGuard& batch) -> StoreStatus {
                return players->save_inventory(batch, ADA, { });
            } },
        { "append",
            [this](TransactionGuard& batch) -> StoreStatus {
                return players->append(batch, ADA, { ExploitEntry { } });
            } },
        { "save_character",
            [this](TransactionGuard& batch) -> StoreStatus {
                return players->save_character(batch, ANN, make_character("Ada", ADA_ID));
            } },
    };
    for (const auto& [name, call] : calls) {
        const GuardResult foreign = other.begin_write();
        ASSERT_TRUE(foreign);
        EXPECT_EQ(error_of(call(**foreign.value())), StoreError::INVALID_ARGUMENT) << name;
        EXPECT_FALSE((*foreign.value())->commit()) << name;
    }
    EXPECT_EQ(lib.tree(), before);
}

} // namespace
