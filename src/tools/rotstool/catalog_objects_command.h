#ifndef ROTSTOOL_CATALOG_OBJECTS_COMMAND_H
#define ROTSTOOL_CATALOG_OBJECTS_COMMAND_H

#include "private_publication.h"

#include <ostream>
#include <string>
#include <vector>

namespace rotstool {

inline constexpr const char* CATALOG_OBJECTS_USAGE
    = "usage: rotstool catalog objects --lib <offline-lib> --output <new-file> <all|keywords...>";

// Runs the offline object catalog export with the normal command dispatch signature.
int run_catalog_objects(const std::vector<std::string>& arguments,
    std::ostream& out, std::ostream& err);

// The same command, publishing through ops so that tests can inject failures and races.
int run_catalog_objects_with_ops(const std::vector<std::string>& arguments,
    std::ostream& out, std::ostream& err, const publication::PublicationOps& ops);

} // namespace rotstool

#endif
