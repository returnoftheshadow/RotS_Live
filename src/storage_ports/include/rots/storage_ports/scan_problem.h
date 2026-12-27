#ifndef ROTS_STORAGE_PORTS_SCAN_PROBLEM_H
#define ROTS_STORAGE_PORTS_SCAN_PROBLEM_H

#include <string>

namespace rots::storage_ports {

// One saved record that needs the staff's attention. It holds addresses and names, so show it to
// staff and never log it. A field that is not known is empty.
struct ScanProblem {
    // What is wrong. A shared account name or player ID leaves a record usable. An unfinished write
    // leaves it readable. Every other kind keeps it out of use, so that everyone else can carry on.
    enum class Kind {
        UNUSABLE_ENTRY, // A file, folder or link the store cannot use where a record belongs.
        OLD_ACCOUNT_RECORD, // An account record outside a folder of its own.
        ACCOUNT_WITHOUT_RECORD, // An account's folder with files in it but no account record.
        DAMAGED_ACCOUNT, // An account record that cannot be read or decoded.
        MISPLACED_ACCOUNT, // An account record in another account's folder or letter folder.
        SHARED_ACCOUNT_NAME, // Another usable account has the same account name.
        UNLISTED_CHARACTER, // A character file that its account does not list.
        DAMAGED_CHARACTER, // A listed character whose file cannot be read or decoded.
        MISSING_CHARACTER, // A listed character without its file, though other files of it remain.
        // A write that never finished left a file that cannot be written. What it held stays readable.
        UNFINISHED_WRITE,
        SHARED_CHARACTER_NAME, // Another usable account lists the same character name.
        SHARED_PLAYER_ID // Another usable character has the same player ID.
    };
    Kind kind = Kind::UNUSABLE_ENTRY;
    // Path under the lib in UTF-8 with '/' separators. It can hold control characters from a file's
    // name, so clean it before showing it.
    std::string location;
    std::string folder_email; // Address the account's folder is named for, normalized.
    std::string record_email; // Address in the account record.
    std::string account_name; // Account name in the account record.
    std::string character; // Normalized character name.
};

} // namespace rots::storage_ports

#endif
