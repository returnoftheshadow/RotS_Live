#ifndef ROTS_STORAGE_KEYS_PORTABLE_NAME_H
#define ROTS_STORAGE_KEYS_PORTABLE_NAME_H

#include <optional>
#include <string_view>

// Validates file and folder names for portability across all supported operating systems.
namespace rots::storage_keys {

// Returns the lower-case device, such as "con" or "com1", that Windows opens instead of a file
// called file_name. Its letter case, and anything from its first dot on, do not matter. Returns
// nothing for an ordinary name.
[[nodiscard]] std::optional<std::string_view> reserved_device_name(std::string_view file_name);

// Returns whether every supported system can store one file or folder called file_name: printable
// ASCII without separators, wildcards or '~', not ending in a dot or space, and not a device.
[[nodiscard]] bool is_portable_name(std::string_view file_name);

// Like is_portable_name, but also returns true for the name of a device.
[[nodiscard]] bool is_portable_spelling(std::string_view file_name);

} // namespace rots::storage_keys

#endif
