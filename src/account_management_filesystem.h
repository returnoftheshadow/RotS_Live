#ifndef ACCOUNT_MANAGEMENT_FILESYSTEM_H
#define ACCOUNT_MANAGEMENT_FILESYSTEM_H

#include <string>

namespace account {

// Whether something exists at path, following symlinks. Also false when path cannot be inspected.
bool path_exists(const std::string& path);

// Creates the directory path, open to its owner only. Succeeds when something already exists there;
// its parent must exist. *error_message is written only on failure.
bool create_directory_if_missing(const std::string& path, std::string* error_message);

} // namespace account

#endif
