#ifndef NEW_CHARACTER_NAMES_H
#define NEW_CHARACTER_NAMES_H

// The rule for a name somebody chooses: at character creation, and when staff rename a character.
// Names already in use are a separate question, which each caller asks.

#include <optional>
#include <string>
#include <string_view>

// Returns why name may not be chosen, in words for the player, or nothing if it may be. The words
// never name the forbidden word that matched, because staff keep that list.
[[nodiscard]] std::optional<std::string> new_character_name_refusal(std::string_view name);

#endif /* NEW_CHARACTER_NAMES_H */
