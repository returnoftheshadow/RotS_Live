# Names checked in the shipped server, ageland, however it is built. CMakeLists.txt uses them for
# the CMake build, and check_server_symbols.cmake for the GNU Make build. Both are comma-separated
# and matched as literal text.

# Shows that the program still has its symbols.
set(ROTS_SERVER_REQUIRED_SYMBOLS "run_the_game(")

# Code the shipped server must not contain: the test harness, the offline tool and the new storage.
string(JOIN "," ROTS_SERVER_REFUSED_SYMBOLS
    "harness::"
    "rotstool::"
    "rots::storage_fs::"
    "rots::character_repository::"
)
