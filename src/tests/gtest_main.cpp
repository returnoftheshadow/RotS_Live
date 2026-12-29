#include "rots/net/rots_net.h"
#include "../storage_services.h"
#include "../structs.h"
#include "test_storage.h"
#include <gtest/gtest.h>
#include <cstdio>
#include <type_traits>

// The tests exercise the code the server ships only when they are built with its settings
// (rots_codegen in src/CMakeLists.txt); these stop the build if that link is ever lost.
static_assert(sizeof(void*) == 4, "the unit tests must build 32-bit (-m32), like the server");
static_assert(std::is_unsigned<char>::value,
    "the unit tests must build with -funsigned-char, like the server");

extern room_data world;

// AddressSanitizer's defaults for the unit tests: the ASan CI job's ASAN_OPTIONS
// (.github/workflows/asan.yml; keep the two in step). An ASAN_OPTIONS variable still overrides
// them. Leak checks stay off because LeakSanitizer needs ptrace, which qemu-i386 lacks, and that
// is how Docker on Apple silicon runs this 32-bit binary: every exit, so every death test, would
// spin forever.
extern "C" const char* __asan_default_options()
{
    return "detect_leaks=0:detect_container_overflow=0:exitcode=23";
}

#ifdef TESTING
int main(int argc, char* argv[])
{
    ::testing::InitGoogleTest(&argc, argv);
    // The world can be sized only once per process (create_bulk() exits on a
    // second call), and world[] silently aliases indexes past the allocation
    // onto r_immort_start_room. Size it here, once, above every suite's room
    // numbers (highest claimed: 991), so no TU's capacity depends on which
    // suite happens to run first.
    world.create_bulk(1024);
    // The server installs its storage in run_the_game(), which no test calls.
    // This one uses the server's files too, unless a test redirects it.
    install_storage(rots_tests::forwarding_storage().services());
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
#endif
