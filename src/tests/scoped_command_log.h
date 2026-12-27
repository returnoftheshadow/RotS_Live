#ifndef SCOPED_COMMAND_LOG_H
#define SCOPED_COMMAND_LOG_H

#include <gtest/gtest.h>

#include <cstdio>
#include <string>

extern FILE* fpCommand;
extern int iCommands;

namespace rots_tests {

// Gives the game an empty command log at path, which process_input() needs to read a line typed in
// the game, and puts the previous one back when destroyed. The game reopens "last_cmds" in the
// working directory every 200 lines, so a test that types more uses that path.
class ScopedCommandLog {
public:
    explicit ScopedCommandLog(const std::string& path)
        : m_previous_command_file(fpCommand)
        , m_previous_command_count(iCommands)
    {
        fpCommand = std::fopen(path.c_str(), "w");
        EXPECT_NE(fpCommand, nullptr);
        iCommands = 0;
    }

    ~ScopedCommandLog()
    {
        if (fpCommand != nullptr) {
            std::fclose(fpCommand);
        }
        fpCommand = m_previous_command_file;
        iCommands = m_previous_command_count;
    }

    ScopedCommandLog(const ScopedCommandLog&) = delete;
    ScopedCommandLog& operator=(const ScopedCommandLog&) = delete;

private:
    // The game's log and its line count before the test.
    FILE* m_previous_command_file;
    int m_previous_command_count;
};

} // namespace rots_tests

#endif /* SCOPED_COMMAND_LOG_H */
