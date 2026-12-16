#include "login_test_fixtures.h"
#include "owned_character.h"
#include "profession_points.h"
#include "scoped_global.h"
#include "standard_classes.h"
#include "test_connection.h"

#include "db.h"
#include "interpre.h"
#include "structs.h"
#include "utils.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

extern struct help_index_summary help_content[];

namespace {

using login_tests::TestConnection;

// What the sex prompt sends once it has an answer.
constexpr std::string_view RACE_MENU = "\r\n"
                                       "Please choose a race:\r\n"
                                       "\r\n"
                                       "One of RotS' major features is the ongoing war between the\r\n"
                                       "good and evil races of Middle-earth.  Players on opposing\r\n"
                                       "sides of the war will not be able to see each other in the\r\n"
                                       "'who' listings or communicate over global or private\r\n"
                                       "channels: players of opposing races are sworn enemies and\r\n"
                                       "will attempt to kill each other on sight.\r\n"
                                       "\r\n"
                                       "If you are a new player, it is highly recommended that you\r\n"
                                       "begin as a member of the free peoples of Middle-earth.\r\n"
                                       "\r\n"
                                       "  Free peoples           Evil Races      \n\r"
                                       "  ------------           ----------------\n\r"
                                       "  [H]uman                * [U]ruk-hai Orc\n\r"
                                       "  [D]warf                # [C]ommon Orc  \n\r"
                                       "  [W]ood Elf             # Uruk-[L]huth  \n\r"
                                       "  Ho[B]bit               # [O]log-Hai    \n\r"
                                       "* Beor[N]ing             # Harad[R]im    \n\r"
                                       "\n\r"
                                       "Races marked with a * are hard to play.\n\r"
                                       "Races marked with a # are very hard to play.\n\r"
                                       "\r\n"
                                       "Type '? <race>' for help.\r\n"
                                       "\r\n"
                                       "Race: ";

// What the race prompt sends once it has an answer.
constexpr std::string_view CLASS_PROMPT = "\n\r"
                                          "Please choose a class:\n\r"
                                          "\r\n"
                                          "It is possible to create your own, custom class; however,\r\n"
                                          "we do not recommend this for new players, and even seasoned\r\n"
                                          "players should take caution when designing their own class.\r\n"
                                          "\r\n"
                                          "If you wish to create a custom class, enter 'o'. Otherwise,\r\n"
                                          "we invite you to choose amongst the following standard\r\n"
                                          "classes:\r\n"
                                          "\r\n"
                                          "  Mys[T]ic     [R]anger     [W]arrior    [M]age\r\n"
                                          "  Co[N]jurer   W[I]zard     [H]ealer     [S]washbuckler\r\n"
                                          "  [B]arbarian  [A]dventurer\r\n"
                                          "\r\n"
                                          "Enter '? <class>' for help on a class\r\n"
                                          "\r\n"
                                          "Class: ";

constexpr std::string_view RACE_REFUSAL = "\r\nThat's not a race.\r\nRace: ";
constexpr std::string_view SEX_REFUSAL = "\r\nThat's not a sex.\n\rWhat is your sex? ";
constexpr std::string_view CLASS_REFUSAL = "\n\rThat's not a class\n\rClass: ";
constexpr std::string_view UNRECOGNIZED_COMMAND = "Unrecognized command\n\rYour choice: ";

// The printable ASCII characters, space to tilde.
constexpr char FIRST_PRINTABLE = ' ';
constexpr char LAST_PRINTABLE = '~';

// One race the creation menu offers.
struct OfferedRace {
    // The lower-case letter that picks it.
    char letter;
    // The race it gives.
    int race;
};

// Every race the creation menu offers.
constexpr std::array<OfferedRace, 10> OFFERED_RACES = { {
    { 'h', RACE_HUMAN },
    { 'd', RACE_DWARF },
    { 'w', RACE_WOOD },
    { 'b', RACE_HOBBIT },
    { 'n', RACE_BEORNING },
    { 'u', RACE_URUK },
    { 'c', RACE_ORC },
    { 'l', RACE_MAGUS },
    { 'o', RACE_OLOGHAI },
    { 'r', RACE_HARADRIM },
} };

// A race no offered letter gives, so a test sees whether a line changed the character's race.
constexpr int RACE_BEFORE_THE_ANSWER = RACE_TROLL;

// The race letter picks, in either case, or nothing if the menu does not offer it.
std::optional<int> offered_race(char letter)
{
    const char lower_case_letter = LOWER(letter);
    const auto found = std::find_if(OFFERED_RACES.begin(), OFFERED_RACES.end(),
        [lower_case_letter](const OfferedRace& offered) { return offered.letter == lower_case_letter; });
    if (found == OFFERED_RACES.end()) {
        return std::nullopt;
    }
    return found->race;
}

// A connection in the creation dialogue, in state, holding a fresh character. It belongs to no
// account, so the dialogue reads no account files.
class CreationConnection {
public:
    explicit CreationConnection(int state)
        : connection(state)
    {
        descriptor_data& descriptor = connection.descriptor();
        descriptor.account_name[0] = '\0';
        descriptor.character = owned_character().release();
        descriptor.character->desc = &descriptor;
        GET_RACE(descriptor.character) = RACE_BEFORE_THE_ANSWER;
    }

    // Sends one line of player input and returns the text it produced.
    std::string answer(std::string_view line)
    {
        connection.send(line);
        return connection.output();
    }

    // The dialogue state the connection is in.
    int state() const
    {
        return connection.state();
    }

    // The character being created.
    char_data* character() const
    {
        return connection.character();
    }

    // The character's creation points in one profession.
    int points(int profession) const
    {
        return GET_PROF_POINTS(profession, connection.character());
    }

private:
    // The connection under test, which frees the character.
    TestConnection connection;
};

// A help chapter with one entry, as the first chapter for the life of the scope.
class ScopedHelpEntry {
public:
    // The text of the entry.
    static constexpr std::string_view TEXT = "Dwarves are sturdy.\r\n";

    ScopedHelpEntry()
        : chapter_file(std::tmpfile())
    {
        if (!chapter_file) {
            ADD_FAILURE() << "Could not create the help chapter file.";
            return;
        }
        std::fprintf(chapter_file.get(), "%.*s#\n", static_cast<int>(TEXT.size()), TEXT.data());
        help_content[0].file = chapter_file.get();
        help_content[0].index = &entry;
        help_content[0].top_of_helpt = 0;
    }

    ScopedHelpEntry(const ScopedHelpEntry&) = delete;
    ScopedHelpEntry& operator=(const ScopedHelpEntry&) = delete;

private:
    // Closes the chapter file.
    struct FileCloser {
        void operator()(std::FILE* file) const
        {
            std::fclose(file);
        }
    };

    // Restores the chapter the server started with.
    rots_tests::ScopedGlobal<help_index_summary> saved_chapter { help_content[0], help_content[0] };
    // The chapter's text on disk.
    std::unique_ptr<std::FILE, FileCloser> chapter_file;
    // The keyword of the chapter's entry, which the index points into.
    std::string keyword { "dwarf" };
    // The chapter's index.
    help_index_element entry { keyword.data(), 0 };
};

// The profession chart the custom-class prompt draws, with this many stars per profession.
std::string profession_chart(int mage, int mystic, int ranger, int warrior)
{
    return "\r\n"
           "    0%,      20%,      40%,      60%,      80%,      100%\n\r"
           "    |         |         |         |         |         |\n\r"
           "Mag: "
        + std::string(mage, '*') + "\n\rMys: " + std::string(mystic, '*') + "\n\rRan: " + std::string(ranger, '*')
        + "\n\rWar: " + std::string(warrior, '*') + "\n\r";
}

ProfessionPoints::Split make_split(int mage, int mystic, int ranger, int warrior)
{
    ProfessionPoints::Split split { };
    split[PROF_MAGE] = mage;
    split[PROF_CLERIC] = mystic;
    split[PROF_RANGER] = ranger;
    split[PROF_WARRIOR] = warrior;
    return split;
}

// The reason ProfessionPoints::create refuses split, or an empty string if it accepts it.
std::string create_refusal(const ProfessionPoints::Split& split)
{
    std::string error_message;
    if (ProfessionPoints::create(split, error_message)) {
        return "";
    }
    return error_message;
}

// Takes profession data away from a character for the life of the scope.
class ScopedMissingProfessionData {
public:
    explicit ScopedMissingProfessionData(char_data& character)
        : profession_data(character.profs, nullptr)
    {
    }

private:
    // Gives the profession data back when the scope ends.
    rots_tests::ScopedGlobal<char_prof_data*> profession_data;
};

} // namespace

TEST(CreationSexPrompt, TakesAnyAbbreviationOfMaleOrFemaleAndShowsTheRaceMenu)
{
    for (const std::string_view line : { "m", "ma", "male", "M", "MALE", "  m" }) {
        CreationConnection connection(CON_QSEX);
        EXPECT_EQ(connection.answer(line), RACE_MENU) << line;
        EXPECT_EQ(GET_SEX(connection.character()), SEX_MALE) << line;
        EXPECT_EQ(connection.state(), CON_QRACE) << line;
    }
    for (const std::string_view line : { "f", "fem", "female", "F", "FEMALE", "  f" }) {
        CreationConnection connection(CON_QSEX);
        EXPECT_EQ(connection.answer(line), RACE_MENU) << line;
        EXPECT_EQ(GET_SEX(connection.character()), SEX_FEMALE) << line;
        EXPECT_EQ(connection.state(), CON_QRACE) << line;
    }
}

TEST(CreationSexPrompt, RefusesAnythingElseAndAsksAgain)
{
    for (const std::string_view line : { "", " ", "x", "n", "males", "fm", "m ", "neutral" }) {
        CreationConnection connection(CON_QSEX);
        EXPECT_EQ(connection.answer(line), SEX_REFUSAL) << line;
        EXPECT_EQ(GET_SEX(connection.character()), SEX_NEUTRAL) << line;
        EXPECT_EQ(connection.state(), CON_QSEX) << line;
    }
}

TEST(CreationRacePrompt, EachOfferedLetterGivesItsRaceInEitherCaseAndAfterSpaces)
{
    for (const OfferedRace& offered : OFFERED_RACES) {
        const std::string lower_case(1, offered.letter);
        const std::string upper_case(1, static_cast<char>(UPPER(offered.letter)));
        for (const std::string& line : { lower_case, upper_case, "  " + lower_case, "\t" + upper_case }) {
            CreationConnection connection(CON_QRACE);
            EXPECT_EQ(connection.answer(line), CLASS_PROMPT) << line;
            EXPECT_EQ(GET_RACE(connection.character()), offered.race) << line;
            EXPECT_EQ(connection.state(), CON_QPROF) << line;
        }
    }
}

// Only the first letter counts, so a race typed by name gives the race its first letter stands for.
TEST(CreationRacePrompt, ReadsOnlyTheFirstLetterOfTheLine)
{
    const std::array<std::pair<std::string_view, int>, 4> named_races = { {
        { "human", RACE_HUMAN },
        { "hobbit", RACE_HUMAN },
        { "beorning", RACE_HOBBIT },
        { "dunadan", RACE_DWARF },
    } };
    for (const auto& [line, race] : named_races) {
        CreationConnection connection(CON_QRACE);
        connection.answer(line);
        EXPECT_EQ(GET_RACE(connection.character()), race) << line;
        EXPECT_EQ(connection.state(), CON_QPROF) << line;
    }
}

TEST(CreationRacePrompt, RefusesEveryPrintableCharacterTheMenuDoesNotOffer)
{
    int accepted_characters = 0;
    for (char letter = FIRST_PRINTABLE; letter <= LAST_PRINTABLE; ++letter) {
        if (letter == '?') {
            continue;
        }
        CreationConnection connection(CON_QRACE);
        const std::string output = connection.answer(std::string(1, letter));
        const std::optional<int> race = offered_race(letter);
        if (race) {
            ++accepted_characters;
            EXPECT_EQ(GET_RACE(connection.character()), *race) << letter;
            EXPECT_EQ(connection.state(), CON_QPROF) << letter;
        } else {
            EXPECT_EQ(output, RACE_REFUSAL) << letter;
            EXPECT_EQ(GET_RACE(connection.character()), RACE_BEFORE_THE_ANSWER) << letter;
            EXPECT_EQ(connection.state(), CON_QRACE) << letter;
        }
    }
    EXPECT_EQ(accepted_characters, 2 * static_cast<int>(OFFERED_RACES.size()));
}

TEST(CreationRacePrompt, RefusesAnEmptyLine)
{
    CreationConnection connection(CON_QRACE);
    EXPECT_EQ(connection.answer(""), RACE_REFUSAL);
    EXPECT_EQ(connection.state(), CON_QRACE);
}

TEST(CreationRacePrompt, QuestionMarkShowsTheHelpEntryAndAsksAgain)
{
    const ScopedHelpEntry help_entry;
    for (const std::string_view line : { "? dwarf", "?dwarf", "? DWA" }) {
        CreationConnection connection(CON_QRACE);
        EXPECT_EQ(connection.answer(line), std::string(ScopedHelpEntry::TEXT) + "\n\rRace: ") << line;
        EXPECT_EQ(GET_RACE(connection.character()), RACE_BEFORE_THE_ANSWER) << line;
        EXPECT_EQ(connection.state(), CON_QRACE) << line;
    }
}

// Bug: the general help text and the "There is no entry" reply go through send_to_char, which
// sends nothing before the character is in the game, so the player sees only the prompt again.
TEST(CreationRacePrompt, QuestionMarkWithoutAMatchingEntryShowsOnlyThePrompt)
{
    const ScopedHelpEntry help_entry;
    for (const std::string_view line : { "?", "? balrog" }) {
        CreationConnection connection(CON_QRACE);
        EXPECT_EQ(connection.answer(line), "\n\rRace: ") << line;
        EXPECT_EQ(connection.state(), CON_QRACE) << line;
    }
}

TEST(CreationClassPrompt, TakesAStandardClassInEitherCaseAndAfterSpaces)
{
    for (const std::string_view line : { "i", "I", "  i", "\tI", "ignored after the first letter" }) {
        CreationConnection connection(CON_QPROF);
        connection.answer(line);
        EXPECT_EQ(connection.points(PROF_MAGE), 121) << line;
        EXPECT_EQ(connection.points(PROF_WARRIOR), 4) << line;
        EXPECT_EQ(connection.state(), CON_COLOR) << line;
    }
}

TEST(CreationClassPrompt, RefusesEveryPrintableCharacterNoClassUses)
{
    constexpr std::string_view accepted_letters = "mtrwnihsbaoMTRWNIHSBAO?";
    for (char letter = FIRST_PRINTABLE; letter <= LAST_PRINTABLE; ++letter) {
        if (accepted_letters.find(letter) != std::string_view::npos) {
            continue;
        }
        CreationConnection connection(CON_QPROF);
        EXPECT_EQ(connection.answer(std::string(1, letter)), CLASS_REFUSAL) << letter;
        EXPECT_EQ(connection.state(), CON_QPROF) << letter;
    }
}

TEST(CreationClassPrompt, QuestionMarkShowsTheHelpEntryAndAsksAgain)
{
    const ScopedHelpEntry help_entry;
    CreationConnection connection(CON_QPROF);
    EXPECT_EQ(connection.answer("? dwarf"), std::string(ScopedHelpEntry::TEXT) + "\n\rClass: ");
    EXPECT_EQ(connection.state(), CON_QPROF);
}

TEST(CreationClassPrompt, CustomClassExplainsThePointsInEitherCase)
{
    for (const std::string_view line : { "o", "O", " o" }) {
        CreationConnection connection(CON_QPROF);
        EXPECT_EQ(connection.answer(line),
            "\n\r"
            "You are given 150 points to work with, and you can split\r\n"
            "them however you choose between the four classes.  But be\r\n"
            "warned: the more points you spend on any class, the less\r\n"
            "each following point will benefit you.\r\n"
            "\r\n"
            "Enter 'l' to list your choices or '=' to finalize your\r\n"
            "class selection\r\n\r\n"
            "Your choice: ")
            << line;
        EXPECT_EQ(connection.state(), CON_CREATE) << line;
    }
}

TEST(CreationPointsPrompt, ListShowsTheInstructions)
{
    CreationConnection connection(CON_CREATE);
    EXPECT_EQ(connection.answer("l"),
        "\r\n"
        "To become more proficient in a class, enter the number of\r\n"
        "points you wish to allocate to a class at the choice\r\n"
        "prompt.  At the following prompt, enter a class letter.\r\n"
        "Use a negative number of points to become less proficient\r\n"
        "in a class.\r\n"
        "\r\n"
        "Type '*' to see your current selection; enter '=' when\n\r"
        "you have finished building your class.  If you wish, you\r\n"
        "can allocate the point selections of any standard class\r\n"
        "by entering a class letter from the standard class\r\n"
        "selection dialogue.\r\n"
        "\r\n"
        "Your choice: ");
    EXPECT_EQ(connection.state(), CON_CREATE);
}

TEST(CreationPointsPrompt, StandardClassLetterDrawsItsChart)
{
    CreationConnection connection(CON_CREATE);
    EXPECT_EQ(connection.answer("i"),
        "Ok, your abilities are now as follows:\n\r" + profession_chart(55, 20, 15, 10)
            + "Points remaining: 0\n\rYour choice: ");
    EXPECT_EQ(connection.state(), CON_CREATE);
}

TEST(CreationPointsPrompt, StarShowsTheCurrentSelection)
{
    CreationConnection connection(CON_CREATE);
    EXPECT_EQ(connection.answer("*"),
        "Your current abilities are:\n\r" + profession_chart(0, 0, 0, 0)
            + "Points remaining: 150\n\r\n\rYour Choice: ");

    connection.answer("r");
    EXPECT_EQ(connection.answer("*"),
        "Your current abilities are:\n\r" + profession_chart(20, 15, 50, 25)
            + "Points remaining: 0\n\r\n\rYour Choice: ");
    EXPECT_EQ(connection.state(), CON_CREATE);
}

// The chart follows the race's scaling, so an Orc sees two thirds of the stars a Human does.
TEST(CreationPointsPrompt, ChartScalesWithTheRace)
{
    CreationConnection connection(CON_CREATE);
    GET_RACE(connection.character()) = RACE_ORC;
    EXPECT_EQ(connection.answer("i"),
        "Ok, your abilities are now as follows:\n\r" + profession_chart(36, 13, 10, 6)
            + "Points remaining: 0\n\rYour choice: ");
}

TEST(CreationPointsPrompt, AnythingElseIsUnrecognized)
{
    // The points prompt neither lowers a letter nor skips spaces, unlike the class prompt.
    for (const std::string_view line : { "M", "L", "I", "x", "o", "?", "-", "-m", " m", "m ", "ll", "mage" }) {
        CreationConnection connection(CON_CREATE);
        EXPECT_EQ(connection.answer(line), UNRECOGNIZED_COMMAND) << line;
        EXPECT_EQ(points_used(*connection.character()), 0) << line;
        EXPECT_EQ(connection.state(), CON_CREATE) << line;
    }
}

TEST(CreationPointsPrompt, NumberAsksForTheClass)
{
    for (const std::string_view line : { "60", "-5", "0" }) {
        CreationConnection connection(CON_CREATE);
        EXPECT_EQ(connection.answer(line), "Which class do you wish to add this number to (m/t/r/w)? ") << line;
        EXPECT_EQ(connection.state(), CON_CREATE2) << line;
    }
}

TEST(CreationPointsPrompt, NumberGoesToTheClassLetterInEitherCase)
{
    const std::array<std::pair<std::string_view, int>, 4> class_letters = { {
        { "mM", PROF_MAGE },
        { "tT", PROF_CLERIC },
        { "rR", PROF_RANGER },
        { "wW", PROF_WARRIOR },
    } };
    for (const auto& [letters, chosen_profession] : class_letters) {
        for (const char letter : letters) {
            CreationConnection connection(CON_CREATE);
            connection.answer("25");
            connection.answer(std::string(1, letter));
            for (int profession = PROF_MAGE; profession <= PROF_WARRIOR; ++profession) {
                EXPECT_EQ(connection.points(profession), profession == chosen_profession ? 25 : 0) << letter;
            }
            EXPECT_EQ(connection.state(), CON_CREATE) << letter;
        }
    }
}

TEST(CreationPointsPrompt, NumberForTheRangerDrawsTheChart)
{
    CreationConnection connection(CON_CREATE);
    connection.answer("25");
    EXPECT_EQ(connection.answer("r"), profession_chart(0, 0, 25, 0) + "Points remaining: 125\n\rOk.\n\rYour choice: ");
}

TEST(CreationPointsPrompt, UnknownClassLetterIsAnInvalidAbilityAndDropsTheNumber)
{
    for (const char letter : { 'x', 'X' }) {
        CreationConnection connection(CON_CREATE);
        connection.answer("25");
        EXPECT_EQ(connection.answer(std::string(1, letter)),
            "Invalid ability: x\n\r" + profession_chart(0, 0, 0, 0)
                + "Points remaining: 150\n\rOk.\n\rYour choice: ");
        EXPECT_EQ(points_used(*connection.character()), 0);
        EXPECT_EQ(connection.state(), CON_CREATE);
    }
}

// Bug: the empty line's terminator goes into the text as the letter, which cuts off the line end.
TEST(CreationPointsPrompt, EmptyClassLetterLosesTheLineEndOfTheRefusal)
{
    CreationConnection connection(CON_CREATE);
    connection.answer("25");
    EXPECT_EQ(connection.answer(""),
        "Invalid ability: " + profession_chart(0, 0, 0, 0) + "Points remaining: 150\n\rOk.\n\rYour choice: ");
    EXPECT_EQ(connection.state(), CON_CREATE);
}

TEST(ProfessionPointRules, RefusalsSayWhatIsWrong)
{
    EXPECT_EQ(create_refusal(make_split(0, 0, -1, 0)), "Profession points cannot be negative.");
    EXPECT_EQ(create_refusal(make_split(0, 151, 0, 0)), "One profession has more than 150 points.");
    EXPECT_EQ(create_refusal(make_split(100, 51, 0, 0)), "Profession points total 151; the most is 150.");
    EXPECT_EQ(create_refusal(make_split(150, 150, 150, 150)), "Profession points total 600; the most is 150.");
    EXPECT_EQ(create_refusal(make_split(0, 0, 0, 0)), "");
}

TEST(ProfessionPointRules, TheFirstWrongProfessionGivesTheReason)
{
    EXPECT_EQ(create_refusal(make_split(151, -1, 0, 0)), "One profession has more than 150 points.");
    EXPECT_EQ(create_refusal(make_split(-1, 151, 0, 0)), "Profession points cannot be negative.");
}

TEST(ProfessionPointRules, HugeValuesDoNotOverflowTheTotal)
{
    constexpr int largest = std::numeric_limits<int>::max();
    constexpr int smallest = std::numeric_limits<int>::min();
    EXPECT_EQ(create_refusal(make_split(largest, largest, largest, largest)),
        "One profession has more than 150 points.");
    EXPECT_EQ(create_refusal(make_split(150, largest, 0, 0)), "One profession has more than 150 points.");
    EXPECT_EQ(create_refusal(make_split(0, 0, 0, smallest)), "Profession points cannot be negative.");
}

TEST(ProfessionPointRules, TheUnusedSlotIsZeroOnTheCharacter)
{
    ProfessionPoints::Split split = make_split(10, 20, 30, 40);
    split[PROF_GENERAL] = 99;
    std::string error_message;
    const std::optional<ProfessionPoints> points = ProfessionPoints::create(split, error_message);
    ASSERT_TRUE(points.has_value()) << error_message;

    owned_character character;
    character->profs->prof_coof[PROF_GENERAL] = 7;
    points->apply_to(*character);

    const int* const character_points = character->profs->prof_coof;
    const std::array<int, 5> expected_points { 0, 10, 20, 30, 40 };
    EXPECT_TRUE(std::equal(expected_points.begin(), expected_points.end(), character_points));
}

TEST(ProfessionPointRules, FromCharacterGivesTheSameReasonsAsCreate)
{
    owned_character character;
    GET_PROF_POINTS(PROF_MAGE, character) = 100;
    GET_PROF_POINTS(PROF_WARRIOR, character) = 51;
    std::string error_message;
    EXPECT_FALSE(ProfessionPoints::from_character(*character, error_message).has_value());
    EXPECT_EQ(error_message, "Profession points total 151; the most is 150.");
}

TEST(ProfessionPointRules, WithoutProfessionDataNothingIsReadOrWrittenAndTheLogSaysSo)
{
    std::string error_message;
    const std::optional<ProfessionPoints> points = ProfessionPoints::create(make_split(10, 0, 0, 0), error_message);
    ASSERT_TRUE(points.has_value()) << error_message;
    owned_character character;
    const ScopedMissingProfessionData missing_profession_data(*character);

    testing::internal::CaptureStderr();
    const bool has_points = ProfessionPoints::from_character(*character, error_message).has_value();
    const std::string from_character_log = testing::internal::GetCapturedStderr();
    EXPECT_FALSE(has_points);
    EXPECT_EQ(error_message, "The character has no profession data.");
    EXPECT_NE(from_character_log.find("from_character: The character has no profession data."), std::string::npos)
        << from_character_log;

    testing::internal::CaptureStderr();
    points->apply_to(*character);
    const std::string apply_to_log = testing::internal::GetCapturedStderr();
    EXPECT_NE(apply_to_log.find("apply_to: the character has no profession data."), std::string::npos) << apply_to_log;

    testing::internal::CaptureStderr();
    const int used = points_used(*character);
    const std::string points_used_log = testing::internal::GetCapturedStderr();
    EXPECT_EQ(used, 0);
    EXPECT_NE(points_used_log.find("points_used: the character has no profession data."), std::string::npos)
        << points_used_log;
}

TEST(ProfessionPointRules, AskingForAnUnknownProfessionIsLogged)
{
    std::string error_message;
    const std::optional<ProfessionPoints> points = ProfessionPoints::create(make_split(10, 0, 0, 0), error_message);
    ASSERT_TRUE(points.has_value()) << error_message;

    for (const int profession : { -1, PROF_GENERAL, PROF_WARRIOR + 1 }) {
        testing::internal::CaptureStderr();
        const int unknown_points = points->points(profession);
        const std::string log_output = testing::internal::GetCapturedStderr();
        EXPECT_EQ(unknown_points, 0) << profession;
        const std::string expected_line = "points: profession " + std::to_string(profession)
            + " is not one of the four.";
        EXPECT_NE(log_output.find(expected_line), std::string::npos) << log_output;
    }
}

// Callers that accept upper case lower the letter first.
TEST(StandardClassRules, AnUpperCaseLetterFindsNoClass)
{
    for (const char letter : std::string_view("MTRWNIHSBA")) {
        EXPECT_EQ(find_standard_class(letter), nullptr) << letter;
    }
}
