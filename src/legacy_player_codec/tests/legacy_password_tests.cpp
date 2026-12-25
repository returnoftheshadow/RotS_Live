#include "rots/legacy_player_codec/legacy_password.h"
#include <cstddef>
#include <gtest/gtest.h>
#include <optional>
#include <string>
#include <string_view>

namespace rots::legacy_player_codec {
namespace {
    // Scrambles a password of at most 10 characters as the server saves it.
    std::string scrambled(std::string password)
    {
        password.resize(LEGACY_PASSWORD_LENGTH, '\0');
        std::string saved;
        for (std::size_t index = 0; index < password.size(); ++index) {
            const int current = password[index];
            const int next = password[(index + 1) % password.size()];
            saved.push_back(static_cast<char>(((current * 16 + next / 8) & 127) + 32));
        }
        return saved;
    }

    // Returns a player file whose lines after the level are lines.
    std::string player(std::string_view lines)
    {
        std::string text = "#player\nversion     1\nname        Aux\nlevel       5\n";
        text.append(lines);
        text.append("end\n");
        return text;
    }

    // Returns a password line holding value.
    std::string password_line(std::string_view value)
    {
        std::string line = "password    ";
        line.append(value);
        line.push_back('\n');
        return line;
    }

    // Returns a player file containing password scrambled as the legacy server saves it.
    std::string player_with_scrambled_password(std::string_view password)
    {
        const std::string saved_password = scrambled(std::string(password));
        const std::string line = password_line(saved_password);
        return player(line);
    }

    TEST(LegacyPasswordCodec, RecoversPasswordsOfEveryLength)
    {
        for (const std::string_view password : { "a", "abc", "abcdefghi", "abcdefghij", "p w ~!" }) {
            const std::string text = player_with_scrambled_password(password);
            const std::optional<std::string> recovered = recover_legacy_password(text);
            EXPECT_EQ(recovered, password);
        }
    }

    TEST(LegacyPasswordCodec, ReadsTheLastLineOutsideTheDescriptionAndIgnoresExtraBytes)
    {
        const std::string first_saved = scrambled("first");
        const std::string first = password_line(first_saved);
        const std::string second_saved = scrambled("second") + "extra";
        const std::string second = password_line(second_saved);
        const std::string hidden_saved = scrambled("hidden");
        const std::string hidden_line = password_line(hidden_saved);
        const std::string hidden = "description \n" + hidden_line + "~\n";
        const std::string text = player(first + second + hidden);
        const std::optional<std::string> recovered = recover_legacy_password(text);
        EXPECT_EQ(recovered, "second");
    }

    TEST(LegacyPasswordCodec, RefusesPasswordsNoPlayerCouldType)
    {
        const std::string no_password_file = player("");
        EXPECT_FALSE(recover_legacy_password(no_password_file));

        const std::string empty_line = password_line("");
        const std::string empty_line_file = player(empty_line);
        EXPECT_FALSE(recover_legacy_password(empty_line_file));

        for (const std::string_view rejected : { "", " leading", "bell\a" }) {
            const std::string file_text = player_with_scrambled_password(rejected);
            EXPECT_FALSE(recover_legacy_password(file_text));
        }

        const std::string full_saved = scrambled("abc");
        const std::string truncated_saved = full_saved.substr(0, 9);
        const std::string truncated_line = password_line(truncated_saved);
        const std::string truncated_file = player(truncated_line);
        EXPECT_FALSE(recover_legacy_password(truncated_file));

        const std::string control_line = password_line("\t23456789a");
        const std::string control_file = player(control_line);
        EXPECT_FALSE(recover_legacy_password(control_file));
        EXPECT_FALSE(recover_legacy_password(""));
    }

    TEST(LegacyPasswordCodec, RefusesThePublicPlaceholderOfAccountCharacters)
    {
        const std::string text = player_with_scrambled_password("*ACCOUNT*");
        EXPECT_FALSE(recover_legacy_password(text));
    }

    TEST(LegacyPasswordCodec, ComparesOnlyTheFirstTenBytesTyped)
    {
        EXPECT_EQ(significant_legacy_password("abcdefghijklm"), "abcdefghij");
        EXPECT_EQ(significant_legacy_password("abc"), "abc");
        EXPECT_EQ(significant_legacy_password(""), "");
    }
} // namespace
} // namespace rots::legacy_player_codec
