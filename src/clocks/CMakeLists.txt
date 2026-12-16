cmake_minimum_required(VERSION 3.18...3.28)
project(rots_clocks LANGUAGES CXX)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(CMAKE_CXX_EXTENSIONS OFF)
    include(CTest)
endif()
include(../cmake/RotsLeaf.cmake)
rots_leaf(clocks
    LAYER 0
    SOURCES world_clock.cpp lap_timer.cpp crashsave_schedule.cpp clock.cpp
    TESTS
        tests/lap_timer_tests.cpp
        tests/world_clock_tests.cpp
        tests/crashsave_schedule_tests.cpp
        tests/clock_tests.cpp
)
