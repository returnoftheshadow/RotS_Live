// The entry point of the standalone rots_net tests (src/net/CMakeLists.txt). The server's test
// binary has its own main in src/tests/gtest_main.cpp.

#include "rots/net/rots_net.h"

#include <gtest/gtest.h>

#include <cstdio>

int main(int argc, char* argv[])
{
    ::testing::InitGoogleTest(&argc, argv);
    // Tests open real sockets, which Windows allows only after the socket library has started.
    const int socket_startup_error = rots_net::startup();
    if (socket_startup_error != 0) {
        std::fprintf(stderr, "Could not start the socket library: error %d\n", socket_startup_error);
        return 1;
    }
    const int test_result = RUN_ALL_TESTS();
    rots_net::shutdown();
    return test_result;
}
