#include "temporary_working_directory.h"

#include "new_character_names.h"
#include "structs.h"

#include <gtest/gtest.h>

#include <array>
#include <optional>
#include <string>
#include <string_view>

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

TEST(ValidName, NewCharacterNameRefusalAcceptsValidLettersOnlyNames)
{
    const rots_tests::TemporaryWorkingDirectory no_forbidden_words;

    const std::optional<std::string> beren_refusal = new_character_name_refusal("Beren");
    EXPECT_FALSE(beren_refusal.has_value());

    const std::optional<std::string> aragorn_refusal = new_character_name_refusal("Aragorn");
    EXPECT_FALSE(aragorn_refusal.has_value());
}

TEST(ValidName, NewCharacterNameRefusalRejectsEmptyAndNonLetterNames)
{
    const rots_tests::TemporaryWorkingDirectory no_forbidden_words;
    constexpr std::array<std::string_view, 7> REJECTED_NAMES = {
        "",
        "Bob2",
        "Bob-one",
        "Bob_one",
        "Bob One",
        "Bob!",
        "B\xC3\xA9ren",
    };

    for (const std::string_view rejected_name : REJECTED_NAMES) {
        const std::optional<std::string> refusal = new_character_name_refusal(rejected_name);
        ASSERT_TRUE(refusal.has_value()) << "expected refusal for '" << rejected_name << "'";
        EXPECT_EQ(*refusal, "Character names may contain only letters.")
            << "for '" << rejected_name << "'";
    }
}

TEST(ValidName, NewCharacterNameRefusalRejectsFillWordsIgnoringCase)
{
    const rots_tests::TemporaryWorkingDirectory no_forbidden_words;
    constexpr std::array<std::string_view, 2> FILL_WORDS = { "From", "THE" };

    for (const std::string_view word : FILL_WORDS) {
        const std::optional<std::string> refusal = new_character_name_refusal(word);
        ASSERT_TRUE(refusal.has_value()) << "expected refusal for '" << word << "'";
        EXPECT_EQ(*refusal, "That word cannot be used as a character name.")
            << "for '" << word << "'";
    }
}

TEST(ValidName, NewCharacterNameRefusalChecksLengthBounds)
{
    const rots_tests::TemporaryWorkingDirectory no_forbidden_words;
    const std::string min_length_text = std::to_string(MIN_NAME_LENGTH);
    const std::string max_length_text = std::to_string(MAX_NAME_LENGTH);
    const std::string expected_message = "Character names must be " + min_length_text + " to "
        + max_length_text + " letters long.";

    const std::string too_short_name(MIN_NAME_LENGTH - 1, 'b');
    const std::optional<std::string> too_short = new_character_name_refusal(too_short_name);
    ASSERT_TRUE(too_short.has_value());
    EXPECT_EQ(*too_short, expected_message);

    const std::string min_length_name(MIN_NAME_LENGTH, 'b');
    const std::optional<std::string> min_length_refusal = new_character_name_refusal(min_length_name);
    EXPECT_FALSE(min_length_refusal.has_value());

    const std::string max_length_name(MAX_NAME_LENGTH, 'b');
    const std::optional<std::string> max_length_refusal = new_character_name_refusal(max_length_name);
    EXPECT_FALSE(max_length_refusal.has_value());

    const std::string too_long_name(MAX_NAME_LENGTH + 1, 'b');
    const std::optional<std::string> too_long = new_character_name_refusal(too_long_name);
    ASSERT_TRUE(too_long.has_value());
    EXPECT_EQ(*too_long, expected_message);
}
