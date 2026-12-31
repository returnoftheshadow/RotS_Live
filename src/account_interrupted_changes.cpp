#include "account_interrupted_changes.h"

#include "account_management.h"
#include "account_management_error_message.h"
#include "account_management_stored_paths.h"
#include "rots/account_domain/email_redaction.h"
#include "rots/storage_keys/player_paths.h"
#include "utils.h"

#include <array>
#include <filesystem>
#include <fstream>
#include <optional>
#include <set>
#include <string_view>
#include <system_error>
#include <utility>

namespace account {

namespace {

    namespace fs = std::filesystem;

    // The file in an account's folder that names a rename in progress: the old name on its first
    // line and the new one on its second.
    constexpr const char* RENAME_RECORD_FILE = "character-rename.pending";

    // Ends the report about a change whose files cannot be found safely.
    constexpr const char* UNSAFE_PATHS = ", and the account's record names files outside its folder. Correct account.json, then start again.";

    // A rename in progress.
    struct PendingRename {
        // The name the character has until account.json is saved.
        std::string old_name;
        // The name it gets.
        std::string new_name;
    };

    // One file of a character to move back where it belongs.
    struct FileReturn {
        // Where the interrupted change left the file.
        std::string from;
        // Where the account expects it.
        std::string to;
    };

    // The character's own file comes last: without it a character cannot be played, so one whose
    // files are only partly back is never let into the game.
    using FileReturns = std::array<FileReturn, 3>;

    fs::path rename_record_path(const std::string& root_directory, const AccountData& account)
    {
        return fs::path(account_record_directory(root_directory, account)) / RENAME_RECORD_FILE;
    }

    bool is_file(const std::string& path)
    {
        std::error_code error;
        return fs::is_regular_file(path, error);
    }

    // Returns the last part of path, quoted. The rest holds the account's email address.
    std::string quoted_file_name(const fs::path& path)
    {
        return "'" + path.filename().string() + "'";
    }

    // Whether anything is at path. True when that cannot be told, so that nothing is replaced.
    bool may_exist(const std::string& path)
    {
        std::error_code error;
        const fs::file_type type = fs::symlink_status(path, error).type();
        return type != fs::file_type::not_found;
    }

    // Reads the rename recorded at path. Nothing when it cannot be read or holds a name that is
    // unsafe in a path.
    std::optional<PendingRename> read_rename_record(const fs::path& path)
    {
        std::ifstream record(path);
        PendingRename rename;
        if (!std::getline(record, rename.old_name) || !std::getline(record, rename.new_name)) {
            return std::nullopt;
        }

        if (!is_valid_character_name(rename.old_name)
            || !validate_identifier_for_path(rename.new_name, "New character name", nullptr)) {
            return std::nullopt;
        }
        return rename;
    }

    // Moves each file that is still at its from path back. Returns why it stopped, or nothing when
    // every file is where it belongs; *out_moved says whether any moved.
    std::optional<std::string> return_files(const FileReturns& returns, bool* out_moved)
    {
        *out_moved = false;
        for (const FileReturn& file : returns) {
            if (!is_file(file.from)) {
                continue;
            }

            if (may_exist(file.to)) {
                return "both " + quoted_file_name(file.from) + " and " + quoted_file_name(file.to) + " exist";
            }

            std::error_code error;
            fs::rename(file.from, file.to, error);
            if (error) {
                return quoted_file_name(file.from) + " could not be moved to " + quoted_file_name(file.to) + ": " + error.message();
            }
            *out_moved = true;
        }
        return std::nullopt;
    }

    // Whether the file paths the account stores for character_name stay in its folder.
    bool has_safe_paths(const AccountData& account, const std::string& character_name)
    {
        return validate_account_owned_character_path(account, character_name, nullptr)
            && validate_account_owned_object_path(account, character_name, nullptr)
            && validate_account_owned_exploits_path(account, character_name, nullptr);
    }

    // Undoes the recorded rename when the account still lists the old name.
    void settle_rename(const std::string& root_directory, const AccountData& account,
        std::vector<SettledChange>& changes)
    {
        const fs::path record_path = rename_record_path(root_directory, account);
        if (!may_exist(record_path.string())) {
            return;
        }

        const std::optional<PendingRename> rename = read_rename_record(record_path);
        if (!rename) {
            changes.push_back({ "", "The record of an interrupted rename, " + quoted_file_name(record_path) + ", cannot be read. Check the account's files, then remove it.", false });
            return;
        }

        const std::string what = "The server stopped while renaming " + rename->old_name + " to " + rename->new_name;
        const bool renamed = account_has_character(account, rename->new_name);
        if (!renamed && account_has_character(account, rename->old_name)) {
            if (!has_safe_paths(account, rename->old_name)) {
                changes.push_back({ rename->old_name, what + UNSAFE_PATHS, false });
                return;
            }

            const FileReturns returns { {
                { resolved_exploits_path(account, root_directory, rename->new_name),
                    resolved_exploits_path(account, root_directory, rename->old_name) },
                { resolved_object_path(account, root_directory, rename->new_name),
                    resolved_object_path(account, root_directory, rename->old_name) },
                { resolved_character_path(account, root_directory, rename->new_name),
                    resolved_character_path(account, root_directory, rename->old_name) },
            } };
            bool moved = false;
            if (const std::optional<std::string> problem = return_files(returns, &moved)) {
                changes.push_back({ rename->old_name, what + ", and the files could not be put back: " + *problem + ". Settle that, then remove " + quoted_file_name(record_path) + " or start again.", false });
                return;
            }

            if (moved) {
                changes.push_back({ rename->old_name, what + ". The old name is kept; rename again if it is still wanted.", true });
            }
        }
        record_rename_ended(root_directory, account);
    }

    // Brings back the files of a listed character whose deletion was not saved.
    void undo_delete(const std::string& root_directory, const AccountData& account,
        const std::string& character_name, std::vector<SettledChange>& changes)
    {
        if (!validate_account_owned_character_path(account, character_name, nullptr)) {
            return; // Reading the character reports it.
        }

        const std::string character_path = resolved_character_path(account, root_directory, character_name);
        const std::string pending_character_path = character_path + DELETE_PENDING_SUFFIX;
        // A character that has its own file is whole. Files set aside beside it are leftovers.
        if (!is_file(pending_character_path) || may_exist(character_path)) {
            return;
        }

        const std::string what = "The server stopped while deleting " + character_name;
        if (!has_safe_paths(account, character_name)) {
            changes.push_back({ character_name, what + UNSAFE_PATHS, false });
            return;
        }

        const std::string object_path = resolved_object_path(account, root_directory, character_name);
        const std::string exploits_path = resolved_exploits_path(account, root_directory, character_name);
        // Last entry per FileReturns; mirrors admin_delete_linked_character() staging character_path first.
        const FileReturns returns { {
            { exploits_path + DELETE_PENDING_SUFFIX, exploits_path },
            { object_path + DELETE_PENDING_SUFFIX, object_path },
            { pending_character_path, character_path },
        } };
        bool moved = false;
        if (const std::optional<std::string> problem = return_files(returns, &moved)) {
            changes.push_back({ character_name, what + ", and the files could not be put back: " + *problem + ".", false });
            return;
        }
        changes.push_back({ character_name, what + ". The character is back; delete it again if that is still wanted.", true });
    }

    // Returns whose file, set aside for a deletion, file_name is, or "" for any other file.
    std::string deleted_character_of(std::string_view file_name)
    {
        const std::array<std::string_view, 3> kinds { rots::storage_keys::CHARACTER_SUFFIX,
            rots::storage_keys::INVENTORY_SUFFIX, rots::storage_keys::EXPLOITS_SUFFIX };
        for (const std::string_view kind : kinds) {
            const std::string ending = std::string(kind) + DELETE_PENDING_SUFFIX;
            if (file_name.size() > ending.size()
                && file_name.substr(file_name.size() - ending.size()) == ending) {
                return std::string(file_name.substr(0, file_name.size() - ending.size()));
            }
        }
        return "";
    }

    // Removes the files set aside for characters the account no longer lists. Left there, they could
    // later be taken for those of a new character of the same name.
    void finish_deletes(const std::string& root_directory, const AccountData& account,
        std::vector<SettledChange>& changes)
    {
        std::vector<std::pair<std::string, fs::path>> leftovers;
        std::error_code list_error;
        // Object files of old accounts can be in a folder inside the account's.
        fs::recursive_directory_iterator entry(account_record_directory(root_directory, account), list_error);
        const fs::recursive_directory_iterator end;
        for (; !list_error && entry != end; entry.increment(list_error)) {
            const std::string name = deleted_character_of(entry->path().filename().string());
            if (!name.empty() && !account_has_character(account, name) && is_file(entry->path().string())) {
                leftovers.emplace_back(name, entry->path());
            }
        }

        std::set<std::string> finished;
        for (const auto& [name, path] : leftovers) {
            std::error_code error;
            fs::remove(path, error);
            if (error) {
                changes.push_back({ name, "The server stopped while deleting " + name + ", and " + quoted_file_name(path) + " could not be removed: " + error.message() + ".", false });
            } else if (finished.insert(name).second) {
                changes.push_back({ name, "The server stopped while deleting " + name + ". The deletion is now finished.", true });
            }
        }
    }

} // namespace

bool record_rename_started(const std::string& root_directory, const AccountData& account,
    const std::string& old_name, const std::string& new_name, std::string* error_message)
{
    const std::string account_directory = account_record_directory(root_directory, account);
    if (refuse_invalid_account_storage_directory(account_directory, account.account_name, error_message)) {
        return false;
    }

    const std::string path = rename_record_path(root_directory, account).string();
    if (may_exist(path)) {
        set_error(error_message, "An earlier rename on this account was interrupted. Starting the server settles it, or says in `account errors` what stands in the way.");
        return false;
    }

    std::string write_error;
    if (!write_text_file_atomically(path, old_name + "\n" + new_name + "\n", &write_error)) {
        const std::string redacted_write_error = rots::account_domain::obfuscate_emails_in_text(write_error);
        set_error(error_message, redacted_write_error);
        return false;
    }
    return true;
}

void record_rename_ended(const std::string& root_directory, const AccountData& account)
{
    const fs::path path = rename_record_path(root_directory, account);
    std::error_code error;
    fs::remove(path, error);
    if (error) {
        const std::string message = "SYSERR: Failed to remove the record of a finished rename, "
            + quoted_file_name(path) + ", of account '" + account.account_name + "': "
            + error.message();
        log(message.c_str());
    }
}

std::vector<SettledChange> settle_interrupted_changes(const std::string& root_directory, const AccountData& account)
{
    std::vector<SettledChange> changes;
    settle_rename(root_directory, account, changes);
    for (const std::string& character_name : account.characters) {
        undo_delete(root_directory, account, character_name, changes);
    }
    finish_deletes(root_directory, account, changes);
    return changes;
}

} // namespace account
