cmake_minimum_required(VERSION 3.18...3.28)
project(rots_account_domain LANGUAGES CXX)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(CMAKE_CXX_EXTENSIONS OFF)
    include(CTest)
endif()
include(../cmake/RotsLeaf.cmake)
rots_leaf(account_domain
    LAYER 2
    PUBLIC_DEPENDS storage_ports persistence_dto outcome
    PRIVATE_DEPENDS storage_keys text_formatting
    SOURCES account_emails.cpp account_service.cpp email_redaction.cpp identity_rules.cpp mailed_code.cpp sha512_crypt_hasher.cpp
    TESTS
        tests/account_changes_tests.cpp
        tests/account_emails_tests.cpp
        tests/account_service_tests.cpp
        tests/email_redaction_tests.cpp
        tests/identity_rules_tests.cpp
        tests/mailed_code_tests.cpp
        tests/sha512_crypt_hasher_tests.cpp
)

# identity_rules_tests.cpp compares the rules with the ones for stored keys.
if(TARGET rots_account_domain_test_objects)
    target_link_libraries(rots_account_domain_test_objects PRIVATE RotS::storage_keys)
endif()
