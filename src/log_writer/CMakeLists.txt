# log_writer: writes logs on a thread of its own. src/CMakeLists.txt adds it as a subdirectory,
# and it also builds on its own, natively, on Linux, macOS and Windows, without the rest of the
# server:
#     cmake -S src/log_writer -B build-log-writer && cmake --build build-log-writer
#     ctest --test-dir build-log-writer
cmake_minimum_required(VERSION 3.18...3.28)

project(RotSLogWriter
    DESCRIPTION "Return of the Shadow's background log writer"
    LANGUAGES CXX
)

# PROJECT_IS_TOP_LEVEL needs CMake 3.21; RotS supports 3.18.
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(ROTS_LOG_WRITER_IS_TOP_LEVEL ON)
else()
    set(ROTS_LOG_WRITER_IS_TOP_LEVEL OFF)
endif()

option(ROTS_LOG_WRITER_BUILD_TESTS "Build the log_writer_tests executable" ${ROTS_LOG_WRITER_IS_TOP_LEVEL})

if(ROTS_LOG_WRITER_IS_TOP_LEVEL)
    set(CMAKE_CXX_EXTENSIONS OFF)
    include(CTest)
endif()

find_package(Threads REQUIRED)

add_library(rots_log_writer STATIC
    file_log.cpp
    log_writer.cpp
)
add_library(RotS::log_writer ALIAS rots_log_writer)
target_include_directories(rots_log_writer PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_features(rots_log_writer PUBLIC cxx_std_17)
target_compile_options(rots_log_writer PRIVATE
    $<IF:$<CXX_COMPILER_ID:MSVC>,/W4,-Wall;-Wextra>
)
target_link_libraries(rots_log_writer PUBLIC Threads::Threads)

if(BUILD_TESTING AND ROTS_LOG_WRITER_BUILD_TESTS)
    include("${CMAKE_CURRENT_SOURCE_DIR}/../cmake/RotsGoogleTest.cmake")
    add_executable(log_writer_tests tests/log_writer_tests.cpp)
    target_link_libraries(log_writer_tests PRIVATE RotS::log_writer GTest::gtest_main)
    add_test(NAME log_writer_tests COMMAND log_writer_tests)
endif()
