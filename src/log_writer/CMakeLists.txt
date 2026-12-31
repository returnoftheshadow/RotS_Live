cmake_minimum_required(VERSION 3.18...3.28)
project(rots_log_writer LANGUAGES CXX)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(CMAKE_CXX_EXTENSIONS OFF)
    include(CTest)
endif()
include(../cmake/RotsLeaf.cmake)
rots_leaf(log_writer
    LAYER 0
    SOURCES file_log.cpp log_writer.cpp
    TESTS tests/log_writer_tests.cpp
)

find_package(Threads REQUIRED)
target_link_libraries(rots_log_writer PUBLIC Threads::Threads)
