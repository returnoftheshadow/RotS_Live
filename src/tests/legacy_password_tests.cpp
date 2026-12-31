#include "../db.h"
#include "../interpre.h"
#include "../structs.h"
#include "../utils.h"
#include "rots/account_domain/sha512_crypt_hasher.h"
#include "rots/legacy_player_codec/legacy_password.h"
#include "temporary_working_directory.h"
#include "test_cleanup.h"

#include <cstdio>
#include <fstream>
#include <gtest/gtest.h>
#include <random>
#include <string>

void encrypt_line(unsigned char* line, int len);
int load_char_from_text(char* name, const char* player_text, struct char_file_u* char_element);

namespace {

constexpr char LEGACY_NAME[] = "aragorn";
constexpr char LEGACY_FILE[] = "legacy-player";

// Returns the 10 bytes the server saves for a password of at most 10 characters.
std::string saved_password(const std::string& password)
{
    std::string saved = password;
    saved.resize(MAX_PWD_LENGTH, '\0');
    encrypt_line(reinterpret_cast<unsigned char*>(saved.data()), MAX_PWD_LENGTH);
    return saved;
}

// Returns a minimal legacy player file whose password line holds saved.
std::string player_text(const std::string& saved)
{
    return "#player\nversion     1\nname        aragorn\nlevel       50\nidnum       4242\npassword    "
        + saved + "\nhost        test-host\nend\n";
}

// Returns length printable characters, none of them a space.
std::string random_password(std::mt19937& random_source, std::size_t length)
{
    std::uniform_int_distribution<int> printable('!', '~');
    std::string password;
    for (std::size_t index = 0; index < length; ++index) {
        const int character = printable(random_source);
        password.push_back(static_cast<char>(character));
    }
    return password;
}

// Gives each test an empty player index holding one legacy character, in a folder of its own.
class LegacyPassword : public testing::Test {
protected:
    void SetUp() override
    {
        const int index = create_entry(const_cast<char*>(LEGACY_NAME));
        ASSERT_GE(index, 0);
        std::snprintf(player_table[index].ch_file, sizeof(player_table[index].ch_file), "%s", LEGACY_FILE);
    }

    // Loads text as the server does and returns the password it keeps in memory.
    static std::string loaded_password(const std::string& text)
    {
        std::string name = LEGACY_NAME;
        char_file_u stored { };
        EXPECT_GE(load_char_from_text(name.data(), text.c_str(), &stored), 0);
        return stored.pwd;
    }

    // True when the account menu accepts typed as the password of the character saved in text.
    // The link itself then fails, because the account does not exist.
    static bool menu_accepts(const std::string& text, std::string typed)
    {
        std::ofstream(LEGACY_FILE, std::ios::binary) << text;
        descriptor_data descriptor { };
        descriptor.output = descriptor.small_outbuf;
        descriptor.bufspace = SMALL_BUFSIZE - 1;
        TestDescriptorRelease release(&descriptor);
        descriptor.connected = CON_ACCTLEGPWD;
        std::snprintf(descriptor.account_name, sizeof(descriptor.account_name), "%s", "nobody");
        std::snprintf(descriptor.account_character_name, sizeof(descriptor.account_character_name),
            "%s", LEGACY_NAME);
        nanny(&descriptor, typed.data());
        const std::string reply = descriptor.output;
        EXPECT_FALSE(reply.empty());
        return reply.find("Incorrect legacy character password.") == reply.npos;
    }

private:
    rots_tests::TemporaryWorkingDirectory m_directory; // Holds the one player file.
    ScopedPlayerTableReset m_player_index; // Restores the index the test replaces.
};

TEST_F(LegacyPassword, ServerRecoversTheExactPasswordItSaved)
{
    std::mt19937 random_source(20261221);
    for (int round = 0; round < 2000; ++round) {
        const std::size_t length = round % (MAX_PWD_LENGTH + 1);
        const std::string password = random_password(random_source, length);
        const std::string text = player_text(saved_password(password));
        ASSERT_EQ(loaded_password(text), password) << "round " << round;
    }
}

TEST_F(LegacyPassword, ServerReadsOnlyTheFirstTenSavedBytesAndTheLastPasswordLine)
{
    const std::string saved = saved_password("first");
    EXPECT_EQ(loaded_password(player_text(saved + "trailing")), "first");
    const std::string repeated = saved + "\npassword    " + saved_password("second");
    EXPECT_EQ(loaded_password(player_text(repeated)), "second");
}

TEST_F(LegacyPassword, ServerIgnoresAPasswordLineInsideTheDescription)
{
    const std::string hidden = "\ndescription \npassword    " + saved_password("hidden") + "\n~";
    const std::string text = player_text(saved_password("real") + hidden);
    EXPECT_EQ(loaded_password(text), "real");
}

TEST_F(LegacyPassword, MenuComparesOnlyTheFirstTenTypedBytes)
{
    const std::string ten = player_text(saved_password("abcdefghij"));
    EXPECT_TRUE(menu_accepts(ten, "abcdefghij"));
    EXPECT_TRUE(menu_accepts(ten, "abcdefghijXYZ"));
    EXPECT_FALSE(menu_accepts(ten, "abcdefghi"));
    EXPECT_FALSE(menu_accepts(ten, "abcdefghiX"));

    const std::string nine = player_text(saved_password("abcdefghi"));
    EXPECT_TRUE(menu_accepts(nine, "abcdefghi"));
    EXPECT_FALSE(menu_accepts(nine, "abcdefghij"));
    EXPECT_FALSE(menu_accepts(nine, "ABCDEFGHI"));
}

TEST_F(LegacyPassword, OfflineRecoveryReturnsWhatTheServerLoads)
{
    std::mt19937 random_source(577);
    for (int round = 0; round < 2000; ++round) {
        const std::size_t length = 1 + round % MAX_PWD_LENGTH;
        const std::string password = random_password(random_source, length);
        const std::string text = player_text(saved_password(password));
        const std::optional<std::string> recovered = rots::legacy_player_codec::recover_legacy_password(text);
        ASSERT_TRUE(recovered) << "round " << round;
        ASSERT_EQ(*recovered, loaded_password(text)) << "round " << round;
    }
}

TEST_F(LegacyPassword, TheNewHashAcceptsExactlyWhatTheMenuAccepts)
{
    rots::account_domain::Sha512CryptHasher hasher(1'000);
    std::mt19937 random_source(94);
    for (std::size_t length = 1; length <= MAX_PWD_LENGTH; ++length) {
        const std::string password = random_password(random_source, length);
        const std::string text = player_text(saved_password(password));
        const std::optional<std::string> recovered = rots::legacy_player_codec::recover_legacy_password(text);
        ASSERT_TRUE(recovered);
        const std::optional<rots::account_domain::HashedSecret> secret = hasher.hash(*recovered);
        ASSERT_TRUE(secret);
        const std::string shorter = password.substr(0, length - 1);
        for (const std::string& typed : { password, password + "x", "x" + password, shorter }) {
            if (typed.empty()) {
                continue; // The menu treats an empty line as cancelling.
            }
            const std::string_view compared = rots::legacy_player_codec::significant_legacy_password(typed);
            EXPECT_EQ(hasher.matches(compared, secret->hash), menu_accepts(text, typed))
                << "length " << length << ", typed " << typed.size() << " bytes";
        }
    }
}
} // namespace
