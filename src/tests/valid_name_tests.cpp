#include "temporary_working_directory.h"

#include "structs.h"

#include <gtest/gtest.h>

#include <string>

int valid_name(char* newname);

namespace {

// Whether the game accepts name as a character's name.
bool is_accepted(std::string name)
{
    return valid_name(name.data()) != 0;
}

} // namespace

// Nothing else holds a staff rename to the longest name a saved character has room for.
TEST(ValidName, ChecksTheLengthWhenTheForbiddenWordsCannotBeRead)
{
    // The list of forbidden words is read from the working directory, which is empty here.
    const rots_tests::TemporaryWorkingDirectory no_forbidden_words;

    EXPECT_FALSE(is_accepted(std::string(MIN_NAME_LENGTH - 1, 'b')));
    EXPECT_TRUE(is_accepted(std::string(MIN_NAME_LENGTH, 'b')));
    EXPECT_TRUE(is_accepted(std::string(MAX_NAME_LENGTH, 'b')));
    EXPECT_FALSE(is_accepted(std::string(MAX_NAME_LENGTH + 1, 'b')));
}
