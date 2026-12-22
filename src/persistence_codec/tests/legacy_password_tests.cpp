#include "rots/persistence_codec/legacy_password.h"
#include <cstddef>
#include <gtest/gtest.h>
#include <string>

namespace rots::persistence_codec {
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
    std::string player(const std::string& lines)
    {
        return "#player\nversion     1\nname        Aux\nlevel       5\n" + lines + "end\n";
    }

    // Returns a password line holding value.
    std::string password_line(const std::string& value) { return "password    " + value + "\n"; }

    TEST(LegacyPasswordCodec, RecoversPasswordsOfEveryLength)
    {
        for (const std::string password : { "a", "abc", "abcdefghi", "abcdefghij", "p w ~!" }) {
            const std::string text = player(password_line(scrambled(password)));
            EXPECT_EQ(recover_legacy_password(text), password);
        }
    }

    TEST(LegacyPasswordCodec, ReadsTheLastLineOutsideTheDescriptionAndIgnoresExtraBytes)
    {
        const std::string first = password_line(scrambled("first"));
        const std::string second = password_line(scrambled("second") + "extra");
        const std::string hidden = "description \n" + password_line(scrambled("hidden")) + "~\n";
        EXPECT_EQ(recover_legacy_password(player(first + second + hidden)), "second");
    }

    TEST(LegacyPasswordCodec, RefusesPasswordsNoPlayerCouldType)
    {
        EXPECT_FALSE(recover_legacy_password(player("")));
        EXPECT_FALSE(recover_legacy_password(player(password_line(""))));
        EXPECT_FALSE(recover_legacy_password(player(password_line(scrambled("")))));
        EXPECT_FALSE(recover_legacy_password(player(password_line(scrambled(" leading")))));
        EXPECT_FALSE(recover_legacy_password(player(password_line(scrambled("bell\a")))));
        EXPECT_FALSE(recover_legacy_password(player(password_line(scrambled("abc").substr(0, 9)))));
        EXPECT_FALSE(recover_legacy_password(player(password_line("\t23456789a"))));
        EXPECT_FALSE(recover_legacy_password(""));
    }

    TEST(LegacyPasswordCodec, RefusesThePublicPlaceholderOfAccountCharacters)
    {
        const std::string text = player(password_line(scrambled("*ACCOUNT*")));
        EXPECT_FALSE(recover_legacy_password(text));
    }

    TEST(LegacyPasswordCodec, ComparesOnlyTheFirstTenBytesTyped)
    {
        EXPECT_EQ(significant_legacy_password("abcdefghijklm"), "abcdefghij");
        EXPECT_EQ(significant_legacy_password("abc"), "abc");
        EXPECT_EQ(significant_legacy_password(""), "");
    }
} // namespace
} // namespace rots::persistence_codec
