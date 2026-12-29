# crash_report: reports a crash and keeps a crashing program from getting stuck. src/CMakeLists.txt adds it as a subdirectory,
# and it also builds on its own, natively, on Linux, macOS and Windows, without the rest of the
# server:
#     cmake -S src/crash_report -B build-crash-report && cmake --build build-crash-report
#     ctest --test-dir build-crash-report
cmake_minimum_required(VERSION 3.18...3.28)

project(RotSCrashReport
    DESCRIPTION "Return of the Shadow's crash report"
    LANGUAGES CXX
)

# PROJECT_IS_TOP_LEVEL needs CMake 3.21; RotS supports 3.18.
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(ROTS_CRASH_REPORT_IS_TOP_LEVEL ON)
else()
    set(ROTS_CRASH_REPORT_IS_TOP_LEVEL OFF)
endif()

option(ROTS_CRASH_REPORT_BUILD_TESTS "Build the crash_report_tests executable" ${ROTS_CRASH_REPORT_IS_TOP_LEVEL})

if(ROTS_CRASH_REPORT_IS_TOP_LEVEL)
    set(CMAKE_CXX_EXTENSIONS OFF)
    include(CTest)
endif()

find_package(Threads REQUIRED)

# Exactly one platform file is compiled; Linux and macOS share the POSIX one.
if(WIN32)
    set(ROTS_CRASH_REPORT_PLATFORM_SOURCE crash_report_windows.cpp)
else()
    set(ROTS_CRASH_REPORT_PLATFORM_SOURCE crash_report_posix.cpp)
endif()

add_library(rots_crash_report STATIC
    crash_watchdog.cpp
    ${ROTS_CRASH_REPORT_PLATFORM_SOURCE}
)
add_library(RotS::crash_report ALIAS rots_crash_report)
target_include_directories(rots_crash_report PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_features(rots_crash_report PUBLIC cxx_std_17)
target_compile_options(rots_crash_report PRIVATE
    $<IF:$<CXX_COMPILER_ID:MSVC>,/W4,-Wall;-Wextra>
)
target_link_libraries(rots_crash_report PUBLIC Threads::Threads)

if(BUILD_TESTING AND ROTS_CRASH_REPORT_BUILD_TESTS)
    include("${CMAKE_CURRENT_SOURCE_DIR}/../cmake/RotsGoogleTest.cmake")
    add_executable(crash_report_tests tests/crash_report_tests.cpp)
    target_link_libraries(crash_report_tests PRIVATE RotS::crash_report GTest::gtest_main)
    add_test(NAME crash_report_tests COMMAND crash_report_tests)
endif()
