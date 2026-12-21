#ifndef ROTS_ROTSTOOL_PLAYERS_IMPORT_COMMAND_H
#define ROTS_ROTSTOOL_PLAYERS_IMPORT_COMMAND_H

#include <iosfwd>
#include <string>
#include <string_view>
#include <vector>

namespace rotstool {

// Usage text of rotstool players import, printed by help and after bad usage.
inline constexpr std::string_view PLAYERS_IMPORT_USAGE
    = "usage: rotstool players import --source <snapshot> --destination <scratch>\n"
      "                               --producer jammy-i386 [--accept-held <count>]\n"
      "                               [--without accounts|plrobjs|exploits]...\n"
      "\n"
      "Converts a frozen, offline copy of the game's lib directory. Use absolute, separate\n"
      "directories, and prepare an empty private destination. Confirm the 32-bit little-endian\n"
      "producer from the snapshot's records.\n"
      "Characters no account owns go to unclaimed/ with a hash of their old password.\n"
      "Damaged characters are held out and listed. Publishing without them needs --accept-held\n"
      "with their exact number.\n"
      "A copy that leaves out a folder needs --without for it. Without accounts, characters that\n"
      "belong to an account can be exported as unowned, so use that only for a rehearsal.";

// Converts one snapshot into a verified private copy. Returns a publication_exit code, or
// EXIT_CODE_USAGE after printing the usage to err.
[[nodiscard]] int run_players_import(
    const std::vector<std::string>& arguments, std::ostream& out, std::ostream& err);

} // namespace rotstool

#endif
