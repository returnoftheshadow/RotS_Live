#include "player_scan.h"
#include "player_paths.h"
#include "rots/persistence_codec/player_codec.h"
#include "rots/storage_keys/identity.h"
#include "rots/storage_keys/player_paths.h"
#include "rots/text_formatting/ascii.h"
#include <algorithm>
#include <map>
#include <utility>

namespace rots::storage_fs::detail {
namespace disk = std::filesystem;
using persistence_dto::AccountRecord;
using storage_keys::CHARACTER_SUFFIX;
using storage_ports::AccountStore;
using storage_ports::CharacterKey;
using storage_ports::CharacterStore;
using storage_ports::ScanProblem;
using storage_ports::StoreError;
using storage_ports::StoreResult;
using storage_ports::StoreStatus;
using Kind = ScanProblem::Kind;
namespace {
    using Entries = std::vector<SurveyedEntry>;

    // Folder that holds the letter folders.
    constexpr std::string_view ACCOUNTS_FOLDER = "accounts";
    // Ending of an account record outside a folder of its own.
    constexpr std::string_view OLD_RECORD_SUFFIX = ".json";
    // Where the game writes a new account record before it takes its place.
    constexpr std::string_view NEW_ACCOUNT_FILE = "account.json.tmp";

    // Return the entry's own name as UTF-8.
    std::string name_of(const SurveyedEntry& entry)
    {
        return entry.key.filename().u8string();
    }

    // Return the address an entry is named for in any letter case, or nothing for another name.
    std::string address_of(const SurveyedEntry& entry)
    {
        std::string email = ascii::to_lower_copy(name_of(entry));
        if (!storage_keys::valid_email(email)) {
            return { };
        }
        return email;
    }

    bool ends_with(std::string_view text, std::string_view ending)
    {
        return text.size() >= ending.size()
            && text.compare(text.size() - ending.size(), ending.size(), ending) == 0;
    }

    // Return the normalized character name before suffix, or nothing for any other file name.
    std::optional<std::string> character_name(std::string_view file_name, std::string_view suffix)
    {
        if (!ends_with(file_name, suffix)) {
            return std::nullopt;
        }

        const std::string_view name = file_name.substr(0, file_name.size() - suffix.size());
        if (!storage_keys::valid_name(name)) {
            return std::nullopt;
        }
        return std::string(name);
    }

    // Return the normalized name of the character that owns the file called file_name, or nothing for
    // a file no character owns.
    std::optional<std::string> asset_owner(std::string_view file_name)
    {
        for (const std::string_view suffix : CHARACTER_ASSETS) {
            std::optional<std::string> name = character_name(file_name, suffix);
            if (name) {
                return name;
            }
        }
        return std::nullopt;
    }

    bool is_vault(std::string_view file_name)
    {
        return file_name == LIGHT_VAULT_FILE || file_name == DARK_VAULT_FILE
            || file_name == THIRD_VAULT_FILE;
    }

    // True for an entry the server passes over because its name starts with a dot. An unfinished
    // write is one.
    bool hidden(const SurveyedEntry& entry)
    {
        return entry.kind == EntryKind::RESERVATION || name_of(entry).front() == '.';
    }

    bool is_letter_folder(std::string_view name)
    {
        const auto& folders = storage_keys::PLAYER_FOLDERS;
        return std::find(folders.begin(), folders.end(), name) != folders.end();
    }

    bool lists(const AccountRecord& account, std::string_view name)
    {
        const std::vector<std::string>& names = account.characters;
        return std::find(names.begin(), names.end(), name) != names.end();
    }

    ScanProblem problem_at(Kind kind, const disk::path& key)
    {
        ScanProblem problem;
        problem.kind = kind;
        problem.location = key.generic_u8string();
        return problem;
    }

    // Copy what the account's record says into out_problem.
    void describe(const AccountRecord& account, ScanProblem& out_problem)
    {
        out_problem.record_email = account.normalized_email;
        out_problem.account_name = account.account_name;
    }

    // Return a problem with something in the folder of a usable account.
    ScanProblem problem_of(Kind kind, const disk::path& key, const AccountRecord& account)
    {
        ScanProblem problem = problem_at(kind, key);
        problem.folder_email = account.normalized_email;
        describe(account, problem);
        return problem;
    }

    // What stands where one file of a character belongs.
    struct AssetState {
        bool present = false; // Something has its name, or its folder cannot be listed.
        bool unfinished = false; // An unfinished write blocks it.
    };

    // Looks up the files of one account's characters. Lists a subfolder once, and only when the
    // account keeps gear there.
    class AssetFinder {
    public:
        // All three must outlive the finder. entries is what the account's folder holds, sorted by
        // key.
        AssetFinder(const AtomicFileStore& store, const AccountRecord& owner, const Entries& entries)
            : files(store)
            , account(owner)
            , own_entries(entries)
        {
        }

        // Return every place where a character of the account can have a file.
        std::vector<disk::path> places(const std::string& name) const
        {
            std::vector<disk::path> paths;
            for (const std::string_view suffix : CHARACTER_ASSETS) {
                paths.push_back(asset({ account.normalized_email, name }, suffix));
            }

            const std::optional<disk::path> gear = linked_gear_path(account, name);
            if (gear && std::find(paths.begin(), paths.end(), *gear) == paths.end()) {
                paths.push_back(*gear);
            }
            return paths;
        }

        AssetState state(const disk::path& key)
        {
            const disk::path folder = key.parent_path();
            if (folder == account_directory(account.normalized_email)) {
                return find(own_entries, key);
            }

            auto found = subfolders.find(folder);
            if (found == subfolders.end()) {
                found = subfolders.emplace(folder, files.survey(folder)).first;
            }

            const StoreResult<Entries>& listed = found->second;
            if (!listed) {
                return { *listed.error() != StoreError::NOT_FOUND, false };
            }
            return find(*listed.value(), key);
        }

    private:
        static AssetState find(const Entries& entries, const disk::path& key)
        {
            AssetState state;
            auto entry = std::lower_bound(entries.begin(), entries.end(), key,
                [](const SurveyedEntry& candidate, const disk::path& wanted) -> bool {
                    return candidate.key < wanted;
                });
            for (; entry != entries.end() && entry->key == key; ++entry) {
                if (entry->kind == EntryKind::RESERVATION) {
                    state.unfinished = true;
                } else {
                    state.present = true;
                }
            }
            return state;
        }

        const AtomicFileStore& files; // Borrowed store that lists the subfolders.
        const AccountRecord& account; // Owner of the characters.
        const Entries& own_entries; // What the account's folder holds.
        std::map<disk::path, StoreResult<Entries>> subfolders; // Each subfolder listed so far.
    };
} // namespace

bool holds_no_account(const Entries& entries)
{
    return std::all_of(entries.begin(), entries.end(), [](const SurveyedEntry& entry) -> bool {
        return entry.kind != EntryKind::RESERVATION && name_of(entry) == NEW_ACCOUNT_FILE;
    });
}

StoreResult<AccountStore::AccountScan> PlayerScan::accounts()
{
    using Response = StoreResult<AccountStore::AccountScan>;
    std::vector<AccountRecord> accounts;
    const StoreStatus read
        = read_accounts([&accounts](AccountRecord account, const Entries&) -> void {
              accounts.push_back(std::move(account));
          });
    if (!read) {
        return Response::failure(*read.error());
    }

    if (empty_folders > 0) {
        files.logger().log(diagnostic_log::Severity::WARNING,
            "storage accounts skipped " + std::to_string(empty_folders)
                + " empty account folder(s), as an unfinished registration leaves");
    }

    std::map<std::string_view, std::size_t> holders; // How many accounts have each name.
    for (const AccountRecord& account : accounts) {
        ++holders[account.account_name];
    }

    for (const AccountRecord& account : accounts) {
        if (holders[account.account_name] > 1) {
            const disk::path folder = account_directory(account.normalized_email);
            account_problems.push_back(problem_of(Kind::SHARED_ACCOUNT_NAME, folder, account));
        }
    }
    return Response::success({ std::move(accounts), std::move(account_problems) });
}

StoreResult<CharacterStore::CharacterScan> PlayerScan::characters(const CharacterStore& characters)
{
    using Response = StoreResult<CharacterStore::CharacterScan>;
    CharacterStore::CharacterScan result;
    const StoreStatus read
        = read_accounts([&](const AccountRecord& account, const Entries& entries) -> void {
              read_characters(account, entries, characters, result);
          });
    if (!read) {
        return Response::failure(*read.error());
    }
    result.taken_names.assign(reserved_names.begin(), reserved_names.end());
    return Response::success(std::move(result));
}

void PlayerScan::read_characters(const AccountRecord& account, const Entries& entries,
    const CharacterStore& characters, CharacterStore::CharacterScan& in_out_scan)
{
    const auto report = [&account, &in_out_scan](Kind kind, const disk::path& key,
                            const std::string& name) -> void {
        ScanProblem problem = problem_of(kind, key, account);
        problem.character = name;
        in_out_scan.problems.push_back(std::move(problem));
    };
    reserve_names(entries, &account);
    AssetFinder assets(files, account, entries);
    std::set<std::string> filed_names; // Listed names that have a character file.
    for (const SurveyedEntry& entry : entries) {
        const std::string file_name = name_of(entry);
        if (entry.kind == EntryKind::RESERVATION) {
            const std::optional<std::string> owner = asset_owner(file_name);
            if (owner && !lists(account, *owner)) {
                report(Kind::UNFINISHED_WRITE, entry.key, *owner);
            } else if (is_vault(file_name)) {
                report(Kind::UNFINISHED_WRITE, entry.key, { });
            }
            // A listed character's are reported below, with the character.
            continue;
        }

        const std::string folded_name = ascii::to_lower_copy(file_name);
        if (hidden(entry) || !ends_with(folded_name, CHARACTER_SUFFIX)) {
            continue;
        }

        const std::optional<std::string> name = character_name(file_name, CHARACTER_SUFFIX);
        if (!name) {
            report(Kind::UNUSABLE_ENTRY, entry.key, { });
            continue;
        }

        if (!lists(account, *name)) {
            report(Kind::UNLISTED_CHARACTER, entry.key, *name);
            continue;
        }

        filed_names.insert(*name);
        const StoreResult<persistence_dto::CharacterRecord> character
            = characters.load_character({ account.normalized_email, *name });
        if (!character) {
            report(Kind::DAMAGED_CHARACTER, entry.key, *name);
            continue;
        }

        const persistence_dto::CharacterRecord& record = *character.value();
        in_out_scan.characters.push_back(
            { record.persistent_id, record.name, record.level, account.normalized_email });
        for (const disk::path& place : assets.places(*name)) {
            if (assets.state(place).unfinished) {
                report(Kind::UNFINISHED_WRITE, place, *name);
            }
        }
    }

    for (const std::string& name : account.characters) {
        if (filed_names.count(name) > 0) {
            continue;
        }

        const std::vector<disk::path> places = assets.places(name);
        const bool anything_left
            = std::any_of(places.begin(), places.end(), [&assets](const disk::path& place) -> bool {
                  const AssetState state = assets.state(place);
                  return state.present || state.unfinished;
              });
        if (anything_left) {
            report(Kind::MISSING_CHARACTER, account_directory(account.normalized_email), name);
        }
    }
}

StoreStatus PlayerScan::read_accounts(const TakeAccount& take_account)
{
    const StoreResult<Entries> groups = files.survey(ACCOUNTS_FOLDER);
    if (!groups) {
        // A lib without accounts/ is a new one. A missing lib is a failure.
        if (*groups.error() == StoreError::NOT_FOUND && files.survey()) {
            return StoreStatus::success({ });
        }
        return StoreStatus::failure(*groups.error());
    }

    for (const SurveyedEntry& group : *groups.value()) {
        const bool letter_folder = is_letter_folder(name_of(group));
        const bool plain = group.kind == EntryKind::FILE || group.kind == EntryKind::OTHER;
        if (hidden(group) || (plain && !letter_folder)) {
            continue;
        }

        if (group.kind != EntryKind::FOLDER && !letter_folder) {
            report_unusable(group);
            continue;
        }

        const StoreResult<Entries> entries = files.survey(group.key);
        if (!entries && letter_folder) {
            return StoreStatus::failure(*entries.error());
        }

        if (!entries) {
            report_unusable(group);
            continue;
        }

        if (!letter_folder) {
            // This can be an account's own folder, filed one level too high.
            reserve_names(*entries.value(), nullptr);
        }

        const std::string group_email = address_of(group);
        for (const SurveyedEntry& entry : *entries.value()) {
            read_entry(entry, group_email, take_account);
        }
    }
    return StoreStatus::success({ });
}

void PlayerScan::read_entry(
    const SurveyedEntry& entry, const std::string& group_email, const TakeAccount& take_account)
{
    if (hidden(entry)) {
        return;
    }

    const bool named_as_record = ends_with(name_of(entry), OLD_RECORD_SUFFIX);
    switch (entry.kind) {
    case EntryKind::LINK: {
        if (named_as_record || !address_of(entry).empty()) {
            report_unusable(entry);
        }
        break;
    }
    case EntryKind::FILE: {
        if (named_as_record) {
            read_old_record(entry, group_email);
        }
        break;
    }
    case EntryKind::FOLDER: {
        read_account_folder(entry, take_account);
        break;
    }
    case EntryKind::UNKNOWN: {
        report_unusable(entry);
        break;
    }
    case EntryKind::OTHER:
    case EntryKind::RESERVATION: {
        break;
    }
    }
}

void PlayerScan::read_old_record(const SurveyedEntry& entry, const std::string& group_email)
{
    ScanProblem problem = problem_at(Kind::OLD_ACCOUNT_RECORD, entry.key);
    problem.folder_email = group_email;
    const std::optional<AccountRecord> account = read_record(entry.key);
    if (account) {
        describe(*account, problem);
        reserved_names.insert(account->characters.begin(), account->characters.end());
    }
    account_problems.push_back(std::move(problem));
}

void PlayerScan::read_account_folder(
    const SurveyedEntry& entry, const TakeAccount& take_account)
{
    const StoreResult<Entries> listed = files.survey(entry.key);
    if (!listed) {
        report_unusable(entry);
        return;
    }

    const Entries& entries = *listed.value();
    if (holds_no_account(entries)) {
        ++empty_folders;
        return;
    }

    const disk::path record_key = entry.key / ACCOUNT_FILE;
    bool has_record = false;
    bool unfinished_record = false;
    for (const SurveyedEntry& child : entries) {
        if (child.key == record_key) {
            has_record = has_record || child.kind != EntryKind::RESERVATION;
            unfinished_record = unfinished_record || child.kind == EntryKind::RESERVATION;
        }
    }

    ScanProblem problem = problem_at(Kind::ACCOUNT_WITHOUT_RECORD, entry.key);
    problem.folder_email = address_of(entry);
    if (!has_record) {
        reserve_names(entries, nullptr);
        account_problems.push_back(std::move(problem));
        return;
    }

    std::optional<AccountRecord> account = read_record(record_key);
    if (!account) {
        reserve_names(entries, nullptr);
        problem.kind = Kind::DAMAGED_ACCOUNT;
        account_problems.push_back(std::move(problem));
        return;
    }

    describe(*account, problem);
    if (entry.key != account_directory(account->normalized_email)) {
        reserve_names(entries, nullptr);
        reserved_names.insert(account->characters.begin(), account->characters.end());
        problem.kind = Kind::MISPLACED_ACCOUNT;
        account_problems.push_back(std::move(problem));
        return;
    }

    if (unfinished_record) {
        account_problems.push_back(problem_of(Kind::UNFINISHED_WRITE, record_key, *account));
    }
    take_account(std::move(*account), entries);
}

std::optional<AccountRecord> PlayerScan::read_record(const disk::path& key) const
{
    const StoreResult<std::string> bytes = files.read(key);
    if (!bytes) {
        return std::nullopt;
    }

    const persistence_codec::Result<AccountRecord> decoded
        = persistence_codec::decode_account(*bytes.value());
    if (!decoded) {
        return std::nullopt;
    }
    return *decoded.value();
}

void PlayerScan::reserve_names(const Entries& entries, const AccountRecord* listed_by)
{
    const auto reserve = [this, listed_by](const std::optional<std::string>& name) -> void {
        const bool listed = name && listed_by != nullptr && lists(*listed_by, *name);
        if (name && !listed) {
            reserved_names.insert(*name);
        }
    };
    for (const SurveyedEntry& entry : entries) {
        const std::string file_name = name_of(entry);
        if (entry.kind == EntryKind::RESERVATION) {
            reserve(asset_owner(file_name));
        } else {
            reserve(character_name(file_name, CHARACTER_SUFFIX));
        }
    }
}

void PlayerScan::report_unusable(const SurveyedEntry& entry)
{
    ScanProblem problem = problem_at(Kind::UNUSABLE_ENTRY, entry.key);
    problem.folder_email = address_of(entry);
    account_problems.push_back(std::move(problem));
}

} // namespace rots::storage_fs::detail
