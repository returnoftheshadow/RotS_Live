#include "rots/legacy_player_codec/legacy_password.h"
#include <algorithm>

namespace rots::legacy_player_codec {
namespace {
    constexpr std::size_t VALUE_COLUMN = 12; // Where a player file's values start.
    constexpr int SCRAMBLE_OFFSET = 32; // Added to every scrambled byte.

    // Saved for characters created inside an account. It is public, so it proves nothing.
    constexpr std::string_view ACCOUNT_PLACEHOLDER = "*ACCOUNT*";

    // Returns the scrambled value of the last password line outside the description, which is the
    // one the server keeps, or nullopt when there is none.
    std::optional<std::string_view> password_value(std::string_view text)
    {
        std::optional<std::string_view> found;
        while (!text.empty()) {
            const std::size_t line_end = text.find_first_of("\r\n");
            const std::string_view line = text.substr(0, line_end);
            const std::size_t consumed = std::min(line.size() + 1, text.size());
            text.remove_prefix(consumed);
            const std::size_t key_end = line.find_first_of(" \t\v\f");
            const std::string_view key = line.substr(0, key_end);
            if (key == "description") {
                const std::size_t length = text.find('~');
                if (length == text.npos) {
                    return std::nullopt;
                }
                text.remove_prefix(length + 1);
            } else if (key == "password" && line.size() >= VALUE_COLUMN) {
                found = line.substr(VALUE_COLUMN);
            }
        }
        return found;
    }

    // Each saved byte is SCRAMBLE_OFFSET plus the low three bits of one character and the high
    // four bits of the next, wrapping around. Returns nullopt for a byte below the offset.
    std::optional<std::string> unscramble(std::string_view saved)
    {
        std::string password;
        for (std::size_t index = 0; index < saved.size(); ++index) {
            const std::size_t previous_index = (index + saved.size() - 1) % saved.size();
            const int previous = static_cast<unsigned char>(saved[previous_index]) - SCRAMBLE_OFFSET;
            const int current = static_cast<unsigned char>(saved[index]) - SCRAMBLE_OFFSET;
            if (previous < 0 || current < 0) {
                return std::nullopt;
            }
            password.push_back(static_cast<char>((previous * 8 + current / 16) & 127));
        }

        const std::size_t terminator = password.find('\0');
        const std::size_t length = std::min(terminator, password.size());
        password.resize(length);
        return password;
    }

    // The server skips leading spaces in what a player types, so a password that starts with one
    // can never match.
    bool typeable(std::string_view password)
    {
        const auto printable = [](char character) -> bool {
            return character >= ' ' && character <= '~';
        };
        return !password.empty() && password.front() != ' '
            && std::all_of(password.begin(), password.end(), printable);
    }
} // namespace

std::optional<std::string> recover_legacy_password(std::string_view player_text)
{
    const std::optional<std::string_view> saved = password_value(player_text);
    if (!saved || saved->size() < LEGACY_PASSWORD_LENGTH) {
        return std::nullopt;
    }

    const std::string_view stored = saved->substr(0, LEGACY_PASSWORD_LENGTH);
    std::optional<std::string> password = unscramble(stored);
    if (!password) {
        return std::nullopt;
    }

    if (!typeable(*password) || *password == ACCOUNT_PLACEHOLDER) {
        return std::nullopt;
    }

    return password;
}

std::string_view significant_legacy_password(std::string_view typed)
{
    return typed.substr(0, LEGACY_PASSWORD_LENGTH);
}
} // namespace rots::legacy_player_codec
