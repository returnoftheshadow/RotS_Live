#include "msdp_mode.h"

#include <array>

#include "rots/text_formatting/ascii.h"
#include "structs.h"
#include "utils.h"

namespace {

// Maps a player-typed keyword to its msdp_mode.
struct msdp_mode_word {
    std::string_view word; // Keyword matched case-insensitively.
    msdp_mode mode; // Mode returned by msdp_mode_named() when `word` matches.
};

// Recognized mode keywords for msdp_mode_named().
constexpr std::array<msdp_mode_word, 4> MSDP_MODE_WORDS = { {
    { "always", msdp_mode::always },
    { "on", msdp_mode::always },
    { "standard", msdp_mode::standard },
    { "off", msdp_mode::off },
} };

} // namespace

msdp_mode msdp_mode_of(const char_data& character)
{
    if (IS_NPC(&character) || !PRF_FLAGGED(&character, PRF_MSDP)) {
        return msdp_mode::off;
    }

    if (PRF_FLAGGED(&character, PRF_MSDP_STANDARD)) {
        return msdp_mode::standard;
    }
    return msdp_mode::always;
}

void set_msdp_mode(char_data& character, msdp_mode mode)
{
    REMOVE_BIT(PRF_FLAGS(&character), PRF_MSDP | PRF_MSDP_STANDARD);
    if (mode == msdp_mode::always) {
        SET_BIT(PRF_FLAGS(&character), PRF_MSDP);
    } else if (mode == msdp_mode::standard) {
        SET_BIT(PRF_FLAGS(&character), PRF_MSDP | PRF_MSDP_STANDARD);
    }
}

const char* msdp_mode_name(msdp_mode mode)
{
    switch (mode) {
    case msdp_mode::always:
        return "always";
    case msdp_mode::standard:
        return "standard";
    case msdp_mode::off:
        break;
    }
    return "off";
}

std::optional<msdp_mode> msdp_mode_named(std::string_view name)
{
    for (const msdp_mode_word& mode_word : MSDP_MODE_WORDS) {
        if (ascii::equals_ignoring_case(name, mode_word.word)) {
            return mode_word.mode;
        }
    }
    return std::nullopt;
}
