#include "rotstool_command.h"

#include <csignal>
#include <iostream>
#include <string>
#include <vector>

int main(int argc, char** argv)
{
    std::vector<std::string> arguments;
    if (argc > 1) {
        arguments.reserve(static_cast<std::size_t>(argc - 1));
    }
    for (int argument_index = 1; argument_index < argc; ++argument_index) {
        arguments.emplace_back(argv[argument_index]);
    }
#ifdef SIGPIPE
    // A reader can close either report pipe after a successful commit. Keep the
    // import's exit status authoritative through the final process stream flush.
    if (!arguments.empty() && arguments.front() == "operational") {
        if (std::signal(SIGPIPE, SIG_IGN) == SIG_ERR) {
            return rotstool::EXIT_CODE_FAILURE;
        }
    }
#endif
    return rotstool::run_rotstool(arguments, std::cout, std::cerr);
}
