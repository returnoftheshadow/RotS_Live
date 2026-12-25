#ifndef ROTS_ROTSTOOL_LEGACY_RESTORE_COMMAND_H
#define ROTS_ROTSTOOL_LEGACY_RESTORE_COMMAND_H

#include <iosfwd>
#include <string>
#include <string_view>
#include <vector>

namespace rotstool {

// Usage text of rotstool legacy restore, printed by help and after bad usage.
inline constexpr std::string_view LEGACY_RESTORE_USAGE
    = "usage: rotstool legacy restore --lib <dir> [--bundle <id>] [--unlink] [--] <character>\n"
      "\n"
      "Offline command: stop the game server before running against its lib directory.\n"
      "Copies an archived legacy bundle from <dir>/legacy_archive back into players/, plrobjs/,\n"
      "and exploits/ while keeping the archive intact. Refuses to restore while the character is\n"
      "linked to an account unless --unlink is given (which backs up the account-native JSON files,\n"
      "and any plrobjs/ and exploits/ files its saves left, under <dir>/legacy_archive/ and then\n"
      "deletes the account copy). Refuses to restore while the character has other live legacy\n"
      "files, when its idnum collides with another live character, or when an interrupted run left\n"
      "files to recover first.";

// Runs rotstool legacy restore; exit codes as in rotstool_command.h.
int run_legacy_restore(const std::vector<std::string>& arguments, std::ostream& out, std::ostream& err);

} // namespace rotstool

#endif // ROTS_ROTSTOOL_LEGACY_RESTORE_COMMAND_H
