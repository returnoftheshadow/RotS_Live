# rots_net: the socket layer. src/CMakeLists.txt adds it as a subdirectory, and it also builds
# on its own, natively, on Linux, macOS and Windows, without the rest of the server:
#     cmake -S src/net -B build-net && cmake --build build-net && ctest --test-dir build-net
cmake_minimum_required(VERSION 3.18...3.28)

project(RotSNet
    DESCRIPTION "Return of the Shadow's portable socket layer"
    LANGUAGES CXX
)

# PROJECT_IS_TOP_LEVEL needs CMake 3.21; RotS supports 3.18.
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(ROTS_NET_IS_TOP_LEVEL ON)
else()
    set(ROTS_NET_IS_TOP_LEVEL OFF)
endif()

option(ROTS_NET_BUILD_TESTS "Build the rots_net_tests executable" ${ROTS_NET_IS_TOP_LEVEL})

if(ROTS_NET_IS_TOP_LEVEL)
    set(CMAKE_CXX_EXTENSIONS OFF)
    include(CTest)
endif()

# Warnings for this directory's own targets, linked PRIVATE so they never reach a consumer.
add_library(rots_net_warnings INTERFACE)
if(MSVC)
    target_compile_options(rots_net_warnings INTERFACE /W4)
else()
    target_compile_options(rots_net_warnings INTERFACE -Wall -Wextra -Werror=unused-result)
endif()

# Exactly one platform file is compiled; Linux and Apple share the POSIX one.
if(WIN32)
    set(ROTS_NET_PLATFORM_SOURCE rots_net_winsock.cpp)
else()
    set(ROTS_NET_PLATFORM_SOURCE rots_net_posix.cpp)
endif()

add_library(rots_net STATIC
    rots_net.cpp
    ${ROTS_NET_PLATFORM_SOURCE}
)
add_library(RotS::net ALIAS rots_net)
set_property(TARGET rots_net PROPERTY INTERFACE_ROTS_LAYER 0)
if(TARGET rots_codegen)
    target_link_libraries(rots_net PUBLIC rots_codegen)
    target_compile_options(rots_net PRIVATE ${ROTS_LIBRARY_OPTIMIZATION})
endif()
target_include_directories(rots_net PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_compile_features(rots_net PUBLIC cxx_std_17)
target_link_libraries(rots_net
    PUBLIC $<$<PLATFORM_ID:Windows>:ws2_32>
    PRIVATE rots_net_warnings
)

if(BUILD_TESTING)
    if(ROTS_NET_IS_TOP_LEVEL)
        include("${CMAKE_CURRENT_SOURCE_DIR}/../cmake/RotsGoogleTest.cmake")
    endif()
    add_subdirectory(tests)
endif()
