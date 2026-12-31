# Loopback sockets, socket ownership and error setters for tests of rots_net and of the code
# built on it. The server's test binary links this library too.
add_library(rots_net_test_support STATIC
    socket_test_support.cpp
    scoped_socket.cpp
)
add_library(RotS::net_test_support ALIAS rots_net_test_support)
target_include_directories(rots_net_test_support PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(rots_net_test_support
    PUBLIC RotS::net GTest::gtest
    PRIVATE rots_net_warnings
)

if(ROTS_NET_BUILD_TESTS OR TARGET rots_codegen)
    include(../../cmake/RotsLeaf.cmake)
    rots_component_tests(net TESTS rots_net_tests.cpp
        SUPPORT RotS::net_test_support MAIN rots_net_test_main.cpp)
    if(ROTS_NET_BUILD_TESTS)
        if(TARGET rots_codegen)
            set_property(TARGET rots_net_tests PROPERTY EXCLUDE_FROM_ALL FALSE)
            add_test(NAME rots_net_tests COMMAND rots_net_tests --gtest_fail_if_no_test_linked)
        endif()
        set_tests_properties(rots_net_tests PROPERTIES TIMEOUT 60)
    endif()
endif()
