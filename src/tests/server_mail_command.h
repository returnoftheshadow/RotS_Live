#ifndef ROTS_TESTS_SERVER_MAIL_COMMAND_H
#define ROTS_TESTS_SERVER_MAIL_COMMAND_H

#include <gtest/gtest.h>

#include <cstdlib>
#include <optional>
#include <string>

namespace rots_tests {

// A mail command that accepts every mail and sends none.
inline const std::string DISCARDS_MAIL = "dd of=/dev/null status=none";
// A mail command that reads every mail and then fails with exit code 1. Reading it first matters: a
// command that exits early can close the pipe while the server writes, which is another failure.
inline const std::string FAILS_TO_MAIL = "sh -c 'cat >/dev/null && exit 1'";

// Sets the command the server mails with, and restores the earlier one when the scope ends. Without
// it a test could send real mail.
//
// The server reads the command only from the environment, which standard C++ cannot set, so this
// helper uses setenv.
class ServerMailCommand {
public:
    explicit ServerMailCommand(const std::string& command)
    {
        const char* const earlier = std::getenv(VARIABLE);
        if (earlier != nullptr) {
            earlier_command = earlier;
        }
        set(command);
    }

    ~ServerMailCommand()
    {
        if (earlier_command) {
            setenv(VARIABLE, earlier_command->c_str(), 1);
        } else {
            unsetenv(VARIABLE);
        }
    }

    ServerMailCommand(const ServerMailCommand&) = delete;
    ServerMailCommand& operator=(const ServerMailCommand&) = delete;

    // Replaces the command for the rest of the scope.
    void set(const std::string& command) { EXPECT_EQ(setenv(VARIABLE, command.c_str(), 1), 0); }

private:
    static constexpr const char* VARIABLE = "ROTS_SENDMAIL_COMMAND";

    std::optional<std::string> earlier_command; // The command to restore; nothing when unset.
};

} // namespace rots_tests

#endif
