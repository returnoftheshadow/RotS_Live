#pragma once

#include <string_view>

namespace rots::storage_ports {

// A borrowed key for a single synchronous character operation.
struct CharacterKey {
    std::string_view owner_email; // Normalized owning account.
    std::string_view name; // Character in that account's roster.
};

} // namespace rots::storage_ports
