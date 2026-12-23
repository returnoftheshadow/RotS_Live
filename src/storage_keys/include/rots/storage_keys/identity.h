#ifndef ROTS_STORAGE_KEYS_IDENTITY_H
#define ROTS_STORAGE_KEYS_IDENTITY_H

#include <string>
#include <string_view>

// How an account name, character name or email address becomes the key it is stored under.
// account_domain/identity_rules.h words the reasons for refusing one.
namespace rots::storage_keys {

// Returns input without surrounding ASCII whitespace and with A-Z folded to lower case.
[[nodiscard]] std::string normalize(std::string_view input);

// True when name is a normalized account or character key: 1 to 20 of a-z, 0-9, '_' and '-'.
[[nodiscard]] bool valid_name(std::string_view name);

// True when name has no whitespace and normalizes to a valid_name key. Mixed case is accepted.
[[nodiscard]] bool valid_character_name(std::string_view name);

// True when email, already normalized, is a storable address of at most 100 bytes: one '@' and a
// dotted domain.
[[nodiscard]] bool valid_email(std::string_view email);

} // namespace rots::storage_keys

#endif
