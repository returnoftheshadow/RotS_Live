cmake_minimum_required(VERSION 3.18...3.28)
project(rots_pulse_timing LANGUAGES CXX)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(CMAKE_CXX_EXTENSIONS OFF)
    include(CTest)
endif()
include(../cmake/RotsLeaf.cmake)
rots_leaf(pulse_timing
    LAYER 0
    SOURCES log_limiter.cpp network_health.cpp perf_stats.cpp perf_text.cpp script_place.cpp
    TESTS
        tests/network_health_tests.cpp
        tests/perf_stats_tests.cpp
        tests/perf_text_tests.cpp
        tests/script_place_tests.cpp
)
