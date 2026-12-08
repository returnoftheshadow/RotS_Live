#ifndef ACCOUNT_MANAGEMENT_H
#define ACCOUNT_MANAGEMENT_H

#include "account_management_assets.h"
#include "account_management_identity.h"
#include "account_management_migration.h"
#include "account_management_presentation.h"
#include "account_management_storage.h"
#include "account_management_types.h"

#include <string>
#include <vector>

namespace account {

// RosterSort / RosterFilter live in account_management_types.h (see comment there).

// Returns indices into account.characters after filtering, sorting, and applying the display cap.
// Roster rendering and character selection both consume this list so row numbers always match.
std::vector<size_t> ordered_roster_indices(const std::string& root_directory,
    const AccountData& account, RosterSort sort, RosterFilter filter);

// Returns the serialized name for sort ("name", "level", "race", "side"), or "" for Account.
const char* roster_sort_to_string(RosterSort sort);

// Parses a serialized sort name into *sort ("" maps to RosterSort::Account). Returns false if
// sort is null or value is unrecognized.
bool roster_sort_from_string(const std::string& value, RosterSort* sort);

} // namespace account

#endif
