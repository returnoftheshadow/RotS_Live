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

// Seconds in a day.
constexpr std::time_t SECONDS_PER_DAY = 24 * 60 * 60;
// Days from 1970-01-01 to 2025-01-01: 55 years, 14 of them leap years (1972 to 2024).
constexpr std::time_t DAYS_TO_2025 = 55 * 365 + 14;
// Days from 2025-01-01 to 2025-09-26: January to August, then 25 days of September.
constexpr std::time_t DAYS_TO_SEPTEMBER_26_IN_2025 = 31 + 28 + 31 + 30 + 31 + 30 + 31 + 31 + 25;

// The last second before the cutoff.
constexpr std::time_t JUST_BEFORE_THE_CUTOFF = MSDP_PREFERENCE_INTRODUCED_AT - 1;
// A day after the cutoff.
constexpr std::time_t A_DAY_AFTER_THE_CUTOFF = MSDP_PREFERENCE_INTRODUCED_AT + SECONDS_PER_DAY;
// The save time of a character whose save never recorded one.
constexpr std::time_t NEVER_SAVED = 0;

// The two preference bits that hold a character's MSDP mode.
constexpr long MSDP_MODE_BITS = PRF_MSDP | PRF_MSDP_STANDARD;

// The account's existing character, legolas, entering the game through the account roster.
class MsdpAutoexitsBitTest : public LoginWorldTest {
protected:
    // Links legolas to the account, last saved at last_logon with preference_flags.
    ::testing::AssertionResult link_legolas(std::time_t last_logon, long preference_flags)
    {
        char_file_u stored_legolas = make_stored_character("legolas", 45, 5252);
        stored_legolas.last_logon = last_logon;
        stored_legolas.specials2.pref = preference_flags;
        return link_character(stored_legolas);
    }

    // Selects legolas at the roster, which loads its save, and returns the loaded character.
    char_data* select_legolas()
    {
        connection.send("legolas");
        EXPECT_EQ(connection.state(), CON_SLCT) << connection.output();
        return connection.character();
    }

    // Selects legolas at the roster and enters the game, returning the character in the game.
    char_data* enter_the_game()
    {
        select_legolas();
        connection.send("1");
        EXPECT_EQ(connection.state(), CON_PLYNG) << connection.output();
        return connection.character();
    }

    // The account's stored preferences.
    account::AccountPreferences account_preferences()
    {
        account::AccountData account_data;
        std::string error_message;
        const bool read
            = account::read_account_file(".", ACCOUNT_NAME, &account_data, &error_message);
        EXPECT_TRUE(read) << error_message;
        return account_data.preferences;
    }

    // Legolas's save as the account holds it.
    char_file_u saved_legolas()
    {
        char_file_u stored_legolas { };
        std::string error_message;
        const bool read = account::read_account_character_file(".", ACCOUNT_NAME, "legolas",
            &stored_legolas, &error_message);
        EXPECT_TRUE(read) << error_message;
        return stored_legolas;
    }

    // The connection logging in, waiting at the account roster.
    TestConnection connection { CON_ACCTSLCT };
};

} // namespace

TEST(MsdpAutoexitsBitCutoff, IsTheStartOf2025September26Utc)
{
    const std::time_t days_to_the_cutoff = DAYS_TO_2025 + DAYS_TO_SEPTEMBER_26_IN_2025;

    EXPECT_EQ(MSDP_PREFERENCE_INTRODUCED_AT, days_to_the_cutoff * SECONDS_PER_DAY);
}

// Pins that a character saved before the cutoff with its MSDP bit set loads in 'standard', its
// other preferences untouched.
TEST_F(MsdpAutoexitsBitTest, ACharacterSavedBeforeTheCutoffWithItsBitSetLoadsInStandard)
{
    ASSERT_TRUE(link_legolas(JUST_BEFORE_THE_CUTOFF, PRF_MSDP | PRF_COMPACT));

    char_data* legolas = select_legolas();

    ASSERT_NE(legolas, nullptr);
    EXPECT_EQ(msdp_mode_of(*legolas), msdp_mode::standard);
    EXPECT_TRUE(PRF_FLAGGED(legolas, PRF_COMPACT));
}

// Pins that such a character enters the game in 'standard' and seeds an account that has no
// stored preferences with it.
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

// Pins that a character whose save records no time counts as saved before the cutoff.
TEST_F(MsdpAutoexitsBitTest, ACharacterWithNoSavedTimeLoadsInStandard)
{
    ASSERT_TRUE(link_legolas(NEVER_SAVED, PRF_MSDP));

    char_data* legolas = select_legolas();

    ASSERT_NE(legolas, nullptr);
    EXPECT_EQ(msdp_mode_of(*legolas), msdp_mode::standard);
}

// Pins that a character saved at the cutoff keeps 'always'.
TEST_F(MsdpAutoexitsBitTest, ACharacterSavedAtTheCutoffKeepsAlways)
{
    ASSERT_TRUE(link_legolas(MSDP_PREFERENCE_INTRODUCED_AT, PRF_MSDP));

    char_data* legolas = enter_the_game();

    ASSERT_NE(legolas, nullptr);
    EXPECT_EQ(msdp_mode_of(*legolas), msdp_mode::always);
}

// Pins that a character saved after the cutoff keeps 'always'.
TEST_F(MsdpAutoexitsBitTest, ACharacterSavedAfterTheCutoffKeepsAlways)
{
    ASSERT_TRUE(link_legolas(A_DAY_AFTER_THE_CUTOFF, PRF_MSDP));

    char_data* legolas = enter_the_game();

    ASSERT_NE(legolas, nullptr);
    EXPECT_EQ(msdp_mode_of(*legolas), msdp_mode::always);
}

// Pins that a character saved before the cutoff with its MSDP bit clear stays in 'off'.
TEST_F(MsdpAutoexitsBitTest, ACharacterSavedBeforeTheCutoffWithItsBitClearStaysOff)
{
    ASSERT_TRUE(link_legolas(JUST_BEFORE_THE_CUTOFF, PRF_COMPACT));

    char_data* legolas = enter_the_game();

    ASSERT_NE(legolas, nullptr);
    EXPECT_EQ(msdp_mode_of(*legolas), msdp_mode::off);
    EXPECT_TRUE(PRF_FLAGGED(legolas, PRF_COMPACT));
}

// Pins that an account's stored 'always' is kept: the character saved before the cutoff takes
// the account's mode in the game, as any character does, and the account's copy is unchanged.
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

// Pins that loading the character saves it with a time after the cutoff, so the change is made
// once and a later choice of 'always' is kept.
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
