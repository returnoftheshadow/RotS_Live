#include "login_test_fixtures.h"
#include "login_world_test.h"
#include "test_connection.h"

#include "account_management.h"
#include "db.h"
#include "msdp_autoexits_bit.h"
#include "msdp_mode.h"
#include "owned_character.h"
#include "structs.h"
#include "utils.h"

#include <gtest/gtest.h>

#include <ctime>
#include <string>

namespace {

using namespace login_tests;

constexpr std::time_t SECONDS_PER_DAY = 24 * 60 * 60;
// Days from 1970-01-01 to 2025-01-01: 55 years including 14 leap years (1972-2024).
constexpr std::time_t DAYS_TO_2025 = 55 * 365 + 14;
// Days from 2025-01-01 to 2025-09-26 (Jan-Aug plus 25 days of September).
constexpr std::time_t DAYS_TO_SEPTEMBER_26_IN_2025 = 31 + 28 + 31 + 30 + 31 + 30 + 31 + 31 + 25;

constexpr std::time_t JUST_BEFORE_THE_CUTOFF = MSDP_PREFERENCE_INTRODUCED_AT - 1;
constexpr std::time_t A_DAY_AFTER_THE_CUTOFF = MSDP_PREFERENCE_INTRODUCED_AT + SECONDS_PER_DAY;
constexpr std::time_t NEVER_SAVED = 0; // Save with no recorded last_logon timestamp.

constexpr long MSDP_MODE_BITS = PRF_MSDP | PRF_MSDP_STANDARD;

// Arbitrary mortal character attributes for the test fixture.
constexpr int LEGOLAS_LEVEL = 45;
constexpr long LEGOLAS_IDNUM = 5252;

// Test fixture driving a linked character ("legolas") through account roster selection and login.
class MsdpAutoexitsBitTest : public LoginWorldTest {
protected:
    // Links a saved "legolas" character with the given `last_logon` timestamp and preference flags.
    ::testing::AssertionResult link_legolas(std::time_t last_logon, long preference_flags)
    {
        char_file_u stored_legolas = make_stored_character("legolas", LEGOLAS_LEVEL, LEGOLAS_IDNUM);
        stored_legolas.last_logon = last_logon;
        stored_legolas.specials2.pref = preference_flags;
        return link_character(stored_legolas);
    }

    // Selects "legolas" from the account roster (loading its save) and returns the character.
    char_data* select_legolas()
    {
        connection.send("legolas");
        EXPECT_EQ(connection.state(), CON_SLCT) << connection.output();
        return connection.character();
    }

    // Selects "legolas" from the roster, enters the game, and returns the playing character.
    char_data* enter_the_game()
    {
        select_legolas();
        connection.send("1");
        EXPECT_EQ(connection.state(), CON_PLYNG) << connection.output();
        return connection.character();
    }

    // Reads the test account's stored preferences from disk.
    account::AccountPreferences account_preferences()
    {
        account::AccountData account_data;
        std::string error_message;
        const bool read
            = account::read_account_file(".", ACCOUNT_NAME, &account_data, &error_message);
        EXPECT_TRUE(read) << error_message;
        return account_data.preferences;
    }

    // Reads the saved `char_file_u` record for "legolas" from the test account.
    char_file_u saved_legolas()
    {
        char_file_u stored_legolas { };
        std::string error_message;
        const bool read = account::read_account_character_file(".", ACCOUNT_NAME, "legolas",
            &stored_legolas, &error_message);
        EXPECT_TRUE(read) << error_message;
        return stored_legolas;
    }

private:
    // Simulated client connection positioned at the account roster prompt.
    TestConnection connection { CON_ACCTSLCT };
};

} // namespace

TEST(MsdpAutoexitsBitCutoff, IsTheStartOf2025September26Utc)
{
    const std::time_t days_to_the_cutoff = DAYS_TO_2025 + DAYS_TO_SEPTEMBER_26_IN_2025;

    EXPECT_EQ(MSDP_PREFERENCE_INTRODUCED_AT, days_to_the_cutoff * SECONDS_PER_DAY);
}

// Pre-cutoff save with PRF_MSDP set migrates to `standard` without disturbing other flags.
TEST_F(MsdpAutoexitsBitTest, ACharacterSavedBeforeTheCutoffWithItsBitSetLoadsInStandard)
{
    ASSERT_TRUE(link_legolas(JUST_BEFORE_THE_CUTOFF, PRF_MSDP | PRF_COMPACT));

    char_data* legolas = select_legolas();

    ASSERT_NE(legolas, nullptr);
    EXPECT_EQ(msdp_mode_of(*legolas), msdp_mode::standard);
    EXPECT_TRUE(PRF_FLAGGED(legolas, PRF_COMPACT));
}

// Entering the game migrates the character before seeding an unseeded account's preferences.
TEST_F(MsdpAutoexitsBitTest, ACharacterSavedBeforeTheCutoffSeedsTheAccountWithStandard)
{
    ASSERT_TRUE(link_legolas(JUST_BEFORE_THE_CUTOFF, PRF_MSDP));
    const account::AccountPreferences unseeded = account_preferences();
    ASSERT_FALSE(unseeded.present);

    char_data* legolas = enter_the_game();

    ASSERT_NE(legolas, nullptr);
    EXPECT_EQ(msdp_mode_of(*legolas), msdp_mode::standard);
    const account::AccountPreferences seeded = account_preferences();
    ASSERT_TRUE(seeded.present);
    EXPECT_EQ(seeded.preference_flags & MSDP_MODE_BITS, MSDP_MODE_BITS);
}

TEST_F(MsdpAutoexitsBitTest, ACharacterWithNoSavedTimeLoadsInStandard)
{
    ASSERT_TRUE(link_legolas(NEVER_SAVED, PRF_MSDP));

    char_data* legolas = select_legolas();

    ASSERT_NE(legolas, nullptr);
    EXPECT_EQ(msdp_mode_of(*legolas), msdp_mode::standard);
}

TEST_F(MsdpAutoexitsBitTest, ACharacterSavedAtTheCutoffKeepsAlways)
{
    ASSERT_TRUE(link_legolas(MSDP_PREFERENCE_INTRODUCED_AT, PRF_MSDP));

    char_data* legolas = enter_the_game();

    ASSERT_NE(legolas, nullptr);
    EXPECT_EQ(msdp_mode_of(*legolas), msdp_mode::always);
}

TEST_F(MsdpAutoexitsBitTest, ACharacterSavedAfterTheCutoffKeepsAlways)
{
    ASSERT_TRUE(link_legolas(A_DAY_AFTER_THE_CUTOFF, PRF_MSDP));

    char_data* legolas = enter_the_game();

    ASSERT_NE(legolas, nullptr);
    EXPECT_EQ(msdp_mode_of(*legolas), msdp_mode::always);
}

TEST_F(MsdpAutoexitsBitTest, ACharacterSavedBeforeTheCutoffWithItsBitClearStaysOff)
{
    ASSERT_TRUE(link_legolas(JUST_BEFORE_THE_CUTOFF, PRF_COMPACT));

    char_data* legolas = enter_the_game();

    ASSERT_NE(legolas, nullptr);
    EXPECT_EQ(msdp_mode_of(*legolas), msdp_mode::off);
    EXPECT_TRUE(PRF_FLAGGED(legolas, PRF_COMPACT));
}

// Existing account-level `always` preference overrides the pre-cutoff character and stays intact.
TEST_F(MsdpAutoexitsBitTest, AnAccountsStoredAlwaysIsKeptForACharacterSavedBeforeTheCutoff)
{
    ASSERT_TRUE(link_legolas(JUST_BEFORE_THE_CUTOFF, PRF_MSDP));
    ASSERT_TRUE(set_account_preferences(PRF_MSDP));

    char_data* legolas = enter_the_game();

    ASSERT_NE(legolas, nullptr);
    EXPECT_EQ(msdp_mode_of(*legolas), msdp_mode::always);
    const account::AccountPreferences kept = account_preferences();
    EXPECT_EQ(kept.preference_flags & MSDP_MODE_BITS, PRF_MSDP);
}

// Entering the game saves a post-cutoff timestamp, so switching to `always` afterward persists.
TEST_F(MsdpAutoexitsBitTest, ALaterChoiceOfAlwaysIsKept)
{
    ASSERT_TRUE(link_legolas(JUST_BEFORE_THE_CUTOFF, PRF_MSDP));
    char_data* legolas = enter_the_game();
    ASSERT_NE(legolas, nullptr);
    const char_file_u saved_on_entry = saved_legolas();
    EXPECT_GE(saved_on_entry.last_logon, MSDP_PREFERENCE_INTRODUCED_AT);

    set_msdp_mode(*legolas, msdp_mode::always);
    save_char(legolas, LOAD_ROOM_VNUM, 0);
    const char_file_u resaved_legolas = saved_legolas();
    owned_character reloaded_legolas;
    store_to_char(&resaved_legolas, reloaded_legolas);

    EXPECT_EQ(msdp_mode_of(*reloaded_legolas), msdp_mode::always);
}
