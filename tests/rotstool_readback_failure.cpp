// Test double for the fixture writer's final object-file verification.
// Compile only fixture_lib_writer.cpp with -Dread_account_object_file=read_fixture_objects
// and link this file into a separate copy of rotstool for the smoke test's --readback-tool.
// The ordinary account readers and writers, including all earlier opens, remain unchanged.
#include "account_management.h"

#include <string>

namespace account {

// Refuse the second character only after its saved inventory has actually been read.
bool read_fixture_objects(const std::string& root, const std::string& account_name,
    const std::string& character_name, std::string* out_bytes, std::string* out_error, int* out_version)
{
    const bool loaded = read_account_object_file(root, account_name, character_name,
        out_bytes, out_error, out_version);
    if (!loaded || character_name != "Borin") {
        return loaded;
    }

    if (out_error) {
        *out_error = "test refusal after inventory read";
    }
    return false;
}

} // namespace account
