#ifndef ROTS_OPERATIONAL_IMPORT_COMMAND_H
#define ROTS_OPERATIONAL_IMPORT_COMMAND_H

#include <iosfwd>
#include <string>
#include <vector>

namespace rotstool {

// An explicit producer attestation is required independently of the file sizes.
inline constexpr char OPERATIONAL_IMPORT_USAGE[] = "usage: rotstool operational import --source <snapshot> --destination <scratch> --producer jammy-i386\n"
                                                   "Use absolute, disjoint physical directories. Confirm the offline 32-bit little-endian "
                                                   "producer from snapshot records and prepare an empty private destination.";

// Convert a frozen snapshot into a private candidate. See the operator guide for exits 0–7.
[[nodiscard]] int run_operational_import(const std::vector<std::string>& arguments,
    std::ostream& out, std::ostream& err);

} // namespace rotstool
#endif
