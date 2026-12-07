#include "login_test_fixtures.h"
#include "login_world_test.h"
#include "test_connection.h"

#include "msdp_mode.h"
#include "structs.h"
#include "utils.h"

#include <gtest/gtest.h>

#include <ctime>

namespace {

using namespace login_tests;

// The last second of 2025-09-25 UTC, the day before the MSDP preference replaced autoexits in its
// bit.
constexpr std::time_t SAVED_BEFORE_THE_MSDP_PREFERENCE = 1758844800 - 1;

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

    // Selects legolas at the roster and enters the game, returning the character in the game.
    char_data* enter_the_game()
    {
        connection.send("legolas");
        connection.send("1");
        EXPECT_EQ(connection.state(), CON_PLYNG) << connection.output();
        return connection.character();
    }

    // The connection logging in, waiting at the account roster.
    TestConnection connection { CON_ACCTSLCT };
};

} // namespace

// Legacy pin: a character last saved before the MSDP preference existed, whose bit is set because
// it was the autoexits default then, enters the game in 'always'. Changes when that bit is read as
// the autoexits default.
TEST_F(MsdpAutoexitsBitTest, ACharacterSavedBeforeTheMsdpPreferenceWithItsBitSetEntersInAlways)
{
    ASSERT_TRUE(link_legolas(SAVED_BEFORE_THE_MSDP_PREFERENCE, PRF_MSDP));

    char_data* legolas = enter_the_game();

    ASSERT_NE(legolas, nullptr);
    EXPECT_EQ(msdp_mode_of(*legolas), msdp_mode::always);
}
