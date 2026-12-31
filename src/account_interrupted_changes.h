#ifndef ACCOUNT_INTERRUPTED_CHANGES_H
#define ACCOUNT_INTERRUPTED_CHANGES_H

#include "account_management_types.h"

#include <string>
#include <vector>

// Settles a character rename or delete that the server was stopped in the middle of.
//
// Both changes move the character's files before they save account.json, so the saved record
// decides: a change it does not hold is undone, and one it holds is finished.
namespace account {

// Added to the name of each file of a character that is being deleted.
inline constexpr const char* DELETE_PENDING_SUFFIX = ".delete-pending";

// What was done about one interrupted change, for staff to read.
struct SettledChange {
    // The character, by the name its account lists, or listed until it was deleted. Empty when the
    // record of a rename cannot be read.
    std::string character_name;
    // What happened, as whole sentences.
    std::string description;
    // False when the files could not be put right. They are left as they are for the next try.
    bool settled = false;
};

// Records in the account's folder that old_name's files are about to move to new_name. Refuses,
// setting *error_message, while the record of an earlier rename is still there.
bool record_rename_started(const std::string& root_directory, const AccountData& account,
    const std::string& old_name, const std::string& new_name, std::string* error_message);

// Removes what record_rename_started recorded. When it cannot, that is logged and settling removes
// the record later.
void record_rename_ended(const std::string& root_directory, const AccountData& account);

// Undoes or finishes every interrupted rename and delete in the account's folder. account is the
// record as saved on disk. Never replaces a file. Returns the changes that needed work.
std::vector<SettledChange> settle_interrupted_changes(const std::string& root_directory, const AccountData& account);

} // namespace account

#endif
