cmake_minimum_required(VERSION 3.18...3.28)
project(rots_staff_codecs LANGUAGES CXX)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(CMAKE_CXX_EXTENSIONS OFF)
    include(CTest)
endif()
include(../cmake/RotsLeaf.cmake)
rots_leaf(staff_codecs
    LAYER 1
    PUBLIC_DEPENDS persistence_dto
    PRIVATE_DEPENDS json
    SOURCES
        ban_codec.cpp
        board_codec.cpp
        kill_codec.cpp
        mail_codec.cpp
        operational_json.cpp
    TESTS
        tests/ban_codec_tests.cpp
        tests/board_codec_tests.cpp
        tests/kill_codec_tests.cpp
        tests/mail_codec_tests.cpp
        tests/operational_contract_tests.cpp
        tests/operational_json_tests.cpp
)
