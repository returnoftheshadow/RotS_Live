#ifndef ROTSTOOL_CATALOG_OBJECTS_COMMAND_H
#define ROTSTOOL_CATALOG_OBJECTS_COMMAND_H

#include <filesystem>
#include <functional>
#include <ostream>
#include <string>
#include <system_error>
#include <vector>

namespace rotstool {

inline constexpr const char* CATALOG_OBJECTS_USAGE
    = "usage: rotstool catalog objects --lib <offline-lib> --output <new-file> <all|keywords...>";

// Optional hooks for fault-injection tests of the private staging/hard-link publication path.
// All empty callbacks fall back to standard non-throwing std::filesystem operations.
struct CatalogObjectsHooks {
    std::function<void(const std::filesystem::path& output)> before_link;
    std::function<void(const std::filesystem::path& staged,
        const std::filesystem::path& output, std::error_code& error)>
        create_link;
    std::function<void(const std::filesystem::path& output)> after_link_before_verify;
    std::function<bool(const std::filesystem::path& staged,
        const std::filesystem::path& output)>
        verify_content;
    std::function<bool(const std::filesystem::path& path, std::error_code& error)>
        remove_staging_entry;
};

// Runs the offline object catalog export with the normal command dispatch signature.
int run_catalog_objects(const std::vector<std::string>& arguments,
    std::ostream& out, std::ostream& err);

// Fault-injectable entry point used by automated publication tests.
int run_catalog_objects_with_hooks(const std::vector<std::string>& arguments,
    std::ostream& out, std::ostream& err, const CatalogObjectsHooks& hooks);

} // namespace rotstool

#endif
