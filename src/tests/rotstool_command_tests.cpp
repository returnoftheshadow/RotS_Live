#include "rotstool_command.h"

#include <gtest/gtest.h>

#include <sstream>
#include <string>
#include <utility>
#include <vector>

TEST(RotstoolCommand, NoArgumentsListsTheCommandsAndIsBadUsage)
{
    std::ostringstream out;
    std::ostringstream err;
    EXPECT_EQ(rotstool::run_rotstool({}, out, err), rotstool::EXIT_CODE_USAGE);
    EXPECT_NE(err.str().find("help"), std::string::npos);
}

TEST(RotstoolCommand, HelpListsEveryCommandOnStandardOutput)
{
    std::ostringstream out;
    std::ostringstream err;
    EXPECT_EQ(rotstool::run_rotstool({ "help" }, out, err), rotstool::EXIT_CODE_SUCCESS);
    const std::vector<rotstool::RotstoolCommand>& commands = rotstool::rotstool_commands();
    for (const rotstool::RotstoolCommand& command : commands) {
        EXPECT_NE(out.str().find(std::string(command.name)), std::string::npos) << command.name;
    }
}

TEST(RotstoolCommand, HelpForOneCommandPrintsItsUsage)
{
    std::ostringstream out;
    std::ostringstream err;
    EXPECT_EQ(rotstool::run_rotstool({ "help", "help" }, out, err), rotstool::EXIT_CODE_SUCCESS);
    EXPECT_NE(out.str().find("rotstool help"), std::string::npos);
}

TEST(RotstoolCommand, UnknownCommandIsBadUsageAndNamesIt)
{
    std::ostringstream out;
    std::ostringstream err;
    EXPECT_EQ(rotstool::run_rotstool({ "frobnicate" }, out, err), rotstool::EXIT_CODE_USAGE);
    EXPECT_NE(err.str().find("frobnicate"), std::string::npos);
}

TEST(RotstoolCommand, ListsCommandsInOrderAndDistinguishesDispatchFromHelpErrors)
{
    const std::string listing = "usage: rotstool <command> [options]\n\ncommands:\n"
                                "  help  Lists the commands, or prints one command's usage.\n"
                                "  fixtures write  Writes a test account and characters into a lib from a fixture spec.\n"
                                "  operational import  Converts an offline snapshot into a verified private copy.\n"
                                "  players import  Converts an offline copy of the player data into a verified private copy.\n"
                                "  catalog objects  Writes an offline object catalogue.\n"
                                "  legacy list  Lists archived legacy character bundles under a lib.\n"
                                "  legacy restore  Copies an archived legacy bundle back into legacy directories.\n";
    std::ostringstream out;
    std::ostringstream err;
    const int status = rotstool::run_rotstool({ "help" }, out, err);
    EXPECT_EQ(status, 0);
    EXPECT_EQ(out.str(), listing);
    EXPECT_TRUE(err.str().empty());

    // A partial verb and trailing words after a complete help topic both list all commands.
    const std::string unknown_topic = "rotstool help: no command named 'fixtures'.\n";
    const std::vector<std::pair<std::vector<std::string>, std::string>> refusals {
        { { }, "" },
        { { "fixtures" }, "rotstool: unknown command 'fixtures'.\n" },
        { { "operational", "impor" }, "rotstool: unknown command 'operational'.\n" },
        { { "legacy" }, "rotstool: unknown command 'legacy'.\n" },
        { { "help", "legacy" }, "rotstool help: no command named 'legacy'.\n" },
        { { "help", "fixtures" }, unknown_topic },
        { { "help", "fixtures", "write", "extra" }, unknown_topic },
    };
    for (const std::pair<std::vector<std::string>, std::string>& refusal : refusals) {
        std::ostringstream output;
        std::ostringstream errors;
        const int result = rotstool::run_rotstool(refusal.first, output, errors);
        EXPECT_EQ(result, 2);
        EXPECT_TRUE(output.str().empty());
        EXPECT_EQ(errors.str(), refusal.second + listing);
    }
}

TEST(RotstoolCommand, EscapesControlCharactersInUnknownWordsAndOptions)
{
    const std::vector<std::pair<std::vector<std::string>, std::string>> refusals {
        { { "\x1b[2J" }, "rotstool: unknown command '\\x1b[2J'.\n" },
        { { "two words\n" }, "rotstool: unknown command 'two words\\x0a'.\n" },
        { { "help", "a\\b\x7f" }, "rotstool help: no command named 'a\\x5cb\\x7f'.\n" },
        { { "fixtures", "write", "--\xc3\xa9\t" },
            "rotstool fixtures write: unknown option --\\xc3\\xa9\\x09.\n" },
    };
    for (const std::pair<std::vector<std::string>, std::string>& refusal : refusals) {
        std::ostringstream out;
        std::ostringstream err;
        const int result = rotstool::run_rotstool(refusal.first, out, err);
        const std::string message = err.str();
        EXPECT_EQ(result, rotstool::EXIT_CODE_USAGE);
        EXPECT_EQ(message.rfind(refusal.second, 0), 0u) << message;
    }
}
