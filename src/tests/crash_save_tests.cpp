#include "../account_management.h"
#include "../handler.h"
#include "../owned_character.h"
#include "../structs.h"
#include "../utils.h"
#include "temporary_working_directory.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <string>
#include <system_error>

namespace {

namespace fs = std::filesystem;

constexpr char ACCOUNT_NAME[] = "crash-acct";
constexpr char ACCOUNT_EMAIL[] = "player@example.com";
constexpr char ACCOUNT_PASSWORD[] = "ValidPass1";
constexpr char CHARACTER_NAME[] = "aragorn";
constexpr long CREATED_AT = 1'700'010'101;

// Sets up a linked character with PLR_CRASH set inside a temporary working directory for
// exercising Crash_crashsave success and failure paths.
class CrashSave : public ::testing::Test {
protected:
    void SetUp() override
    {
        std::string error_message;
        ASSERT_TRUE(account::create_account(
            ".", ACCOUNT_NAME, ACCOUNT_EMAIL, ACCOUNT_PASSWORD, CREATED_AT, nullptr, &error_message))
            << error_message;
        ASSERT_TRUE(account::admin_link_character(
            ".", ACCOUNT_NAME, CHARACTER_NAME, CREATED_AT + 1, nullptr, &error_message))
            << error_message;

        character->player.name = str_dup(CHARACTER_NAME);
        character->in_room = NOWHERE;
        SET_BIT(PLR_FLAGS(character), PLR_CRASH);
    }

    // Creates the local plrobjs bucket directory so Crash_crashsave can open the character's .obj file.
    void create_local_object_directory()
    {
        std::error_code error;
        fs::create_directories("plrobjs/A-E", error);
        ASSERT_FALSE(error) << error.message();
    }

    // The linked player character saved by each test.
    owned_character character { MOB_VOID };

private:
    // The test's isolated directory, active as the working directory for the test lifetime.
    rots_tests::TemporaryWorkingDirectory working_directory;
};

TEST_F(CrashSave, ClearsCrashFlagWhenLocalAndAccountSaveSucceed)
{
    create_local_object_directory();

    EXPECT_TRUE(Crash_crashsave(character));
    EXPECT_TRUE(character->specials.saved_object_file);
    EXPECT_FALSE(PLR_FLAGGED(character, PLR_CRASH));
}

TEST_F(CrashSave, KeepsCrashFlagWhenAccountRefreshFails)
{
    create_local_object_directory();
    const std::string account_object_path = account::account_character_object_path(".", ACCOUNT_NAME, CHARACTER_NAME);
    const std::string account_object_temporary_path = account_object_path + ".tmp";
    std::error_code error;
    fs::create_directory(account_object_temporary_path, error);
    ASSERT_FALSE(error) << error.message();

    EXPECT_FALSE(Crash_crashsave(character));
    EXPECT_FALSE(character->specials.saved_object_file);
    EXPECT_TRUE(PLR_FLAGGED(character, PLR_CRASH));
}

TEST_F(CrashSave, KeepsCrashFlagWhenLocalObjectFileCannotOpen)
{
    EXPECT_FALSE(Crash_crashsave(character));
    EXPECT_FALSE(character->specials.saved_object_file);
    EXPECT_TRUE(PLR_FLAGGED(character, PLR_CRASH));
}

} // namespace
