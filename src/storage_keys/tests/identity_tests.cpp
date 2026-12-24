#include "rots/storage_keys/identity.h"

#include <gtest/gtest.h>

#include <array>
#include <string>
#include <string_view>

namespace {
using namespace rots::storage_keys;

TEST(StorageKeysIdentity, NormalizesByTrimmingAndFoldingAsciiCapitalsOnly)
{
    EXPECT_EQ(normalize("\t Player@Example.COM\r\n"), "player@example.com");
    EXPECT_EQ(normalize(" two  Words "), "two  words");
    EXPECT_EQ(normalize(" \v\f"), "");
    EXPECT_EQ(normalize(""), "");
    EXPECT_EQ(normalize("\xC3\x89OWYN"), "\xC3\x89owyn");
}

TEST(StorageKeysIdentity, NameKeysAreNormalizedAndCharacterNamesNeedNotBe)
{
    const std::string safe = "abcdefghijklmnopqrstuvwxyz0123456789_-";
    for (int byte = 0; byte < 256; ++byte) {
        const char character = static_cast<char>(byte);
        const std::string name = std::string("a") + character + "b";
        const bool key = safe.find(character) != std::string::npos;
        const bool capital = byte >= 'A' && byte <= 'Z';
        EXPECT_EQ(valid_name(name), key) << byte;
        EXPECT_EQ(valid_character_name(name), key || capital) << byte;
    }

    const std::array<std::string_view, 6> invalid_names {
        "", " bob", "bob ", "bo b", "\tbob", "bob\n"
    };
    for (const std::string_view name : invalid_names) {
        EXPECT_FALSE(valid_name(name)) << name;
        EXPECT_FALSE(valid_character_name(name)) << name;
    }

    EXPECT_TRUE(valid_name(std::string(20, 'a')));
    EXPECT_FALSE(valid_name(std::string(21, 'a')));
    EXPECT_TRUE(valid_character_name(std::string(20, 'A')));
    EXPECT_FALSE(valid_character_name(std::string(21, 'A')));
}

TEST(StorageKeysIdentity, EmailsAreJudgedInNormalizedForm)
{
    const std::array<std::string_view, 2> valid_emails {
        "a@b.c", "a_b%c+d-e.f1@mail-1.example.com"
    };
    for (const std::string_view email : valid_emails) {
        EXPECT_TRUE(valid_email(email)) << email;
    }

    const std::array<std::string_view, 14> invalid_emails {
        "", "player", "@example.com", "player@", "player@example",
        ".a@b.c", "a.@b.c", "a@.b.c", "a@b.c.", "a..b@c.d", "a@b@c.d", "Player@example.com",
        " a@b.c", "a@b_c.d"
    };
    for (const std::string_view email : invalid_emails) {
        EXPECT_FALSE(valid_email(email)) << email;
    }

    EXPECT_TRUE(valid_email(std::string(88, 'a') + "@example.com"));
    EXPECT_FALSE(valid_email(std::string(89, 'a') + "@example.com"));
}

} // namespace
