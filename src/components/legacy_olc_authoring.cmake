rots_component(
    NAME legacy_olc_authoring
    LAYER 4
    SOURCES
        shapemdl.cpp
        shapemob.cpp
        shapeobj.cpp
        shaperom.cpp
        shapescript.cpp
        shapezon.cpp
        shape_copy.cpp
    TEST_SOURCES
        tests/loader_editor_bounds_tests.cpp
        tests/shape_section_tests.cpp
        tests/shape_copy_tests.cpp
    DEPENDS
        color_palette
        clocks
        intrusive_lists
        bit_flags
        text_formatting
        boot_options
        json
        net
        legacy_entities_and_world
        legacy_gameplay_world_actors
        legacy_session_and_transport
)
