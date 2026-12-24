#ifndef ROTS_STORAGE_KEYS_IDENTITY_H
#define ROTS_STORAGE_KEYS_IDENTITY_H

#include <string>
#include <string_view>

// Normalizes and validates storage keys for account names, character names, and email addresses.
// See also account_domain/identity_rules.h for refusal reasons.
namespace rots::storage_keys {

// Returns input without surrounding ASCII whitespace and with A-Z folded to lower case.
[[nodiscard]] std::string normalize(std::string_view input);

// Returns true when name is a normalized account or character key: 1 to 20 of a-z, 0-9, '_' and '-'.
[[nodiscard]] bool valid_name(std::string_view name);

// Returns true when name has no whitespace and normalizes to a valid_name key; mixed case is accepted.
[[nodiscard]] bool valid_character_name(std::string_view name);

// Returns true when normalized email is a storable address of at most 100 bytes with one '@' and a
// dotted domain.
[[nodiscard]] bool valid_email(std::string_view email);

} // namespace rots::storage_keys

#endif
