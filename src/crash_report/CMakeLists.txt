cmake_minimum_required(VERSION 3.18...3.28)
project(rots_crash_report LANGUAGES CXX)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(CMAKE_CXX_EXTENSIONS OFF)
    include(CTest)
endif()

# Exactly one platform file is compiled; Linux and macOS share the POSIX one.
if(WIN32)
    set(ROTS_CRASH_REPORT_PLATFORM_SOURCE crash_report_windows.cpp)
else()
    set(ROTS_CRASH_REPORT_PLATFORM_SOURCE crash_report_posix.cpp)
endif()

include(../cmake/RotsLeaf.cmake)
rots_leaf(crash_report
    LAYER 0
    SOURCES crash_watchdog.cpp ${ROTS_CRASH_REPORT_PLATFORM_SOURCE}
    TESTS tests/crash_report_tests.cpp
)

find_package(Threads REQUIRED)
target_link_libraries(rots_crash_report PUBLIC Threads::Threads)
