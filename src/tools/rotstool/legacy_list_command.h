#ifndef ROTS_ROTSTOOL_LEGACY_LIST_COMMAND_H
#define ROTS_ROTSTOOL_LEGACY_LIST_COMMAND_H

#include <iosfwd>
#include <string>
#include <string_view>
#include <vector>

namespace rotstool {

// Usage text of rotstool legacy list, printed by help and after bad usage.
inline constexpr std::string_view LEGACY_LIST_USAGE
    = "usage: rotstool legacy list --lib <dir> [--] <character>\n"
      "\n"
      "Lists archived legacy bundles for <character> under <dir>/legacy_archive in chronological\n"
      "order without exposing private account or password data.";

// Runs rotstool legacy list; exit codes as in rotstool_command.h.
int run_legacy_list(const std::vector<std::string>& arguments, std::ostream& out, std::ostream& err);

} // namespace rotstool

#endif // ROTS_ROTSTOOL_LEGACY_LIST_COMMAND_H
