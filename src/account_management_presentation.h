#ifndef ACCOUNT_MANAGEMENT_PRESENTATION_H
#define ACCOUNT_MANAGEMENT_PRESENTATION_H

#include "account_management_types.h"

namespace account {

// Returns character_name with its first ASCII letter uppercased (or "" if empty).
std::string format_character_name_for_display(const std::string& character_name);

// Formats the interactive character-selection roster, sort/filter legend, and input prompt.
std::string format_account_character_prompt(const std::string& root_directory,
    const AccountData& account, RosterSort sort, RosterFilter filter);

// Formats an unfiltered character roster for account, or a "no linked characters" notice if empty.
std::string format_account_character_list(const std::string& root_directory,
    const AccountData& account, RosterSort sort);

// Formats an administrative multi-line summary of account metadata, status flags, and characters.
std::string format_account_summary(const AccountData& account);

// The account-menu equivalent of the character login's "N LOGIN FAILURES" banner. Empty when the
// account has no failures recorded since its last successful login.
std::string format_account_login_failure_notice(const AccountData& account);

} // namespace account

#endif
