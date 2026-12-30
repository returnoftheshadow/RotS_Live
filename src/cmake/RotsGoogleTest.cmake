# Fetches and builds the one GoogleTest release every RotS test build uses, from source, so the
# tests and GoogleTest are compiled with the same settings. Included by src/CMakeLists.txt and by
# the standalone builds of src/net, src/log_writer and src/crash_report. To build offline, set FETCHCONTENT_SOURCE_DIR_GOOGLETEST to an
# unpacked copy of this release.
include(FetchContent)
FetchContent_Declare(googletest
    URL https://github.com/google/googletest/releases/download/v1.17.0/googletest-1.17.0.tar.gz
    URL_HASH SHA256=65fab701d9829d38cb77c14acdc431d2108bfdbf8979e40eb8ae567edf10b27c
)
set(BUILD_GMOCK OFF CACHE BOOL "" FORCE)
set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
# MSVC: use the same C runtime as the code under test instead of GoogleTest's static default.
set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest)
