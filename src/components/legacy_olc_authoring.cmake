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
    TEST_SOURCES
        tests/loader_editor_bounds_tests.cpp
        tests/shape_section_tests.cpp
    DEPENDS
        color_palette
        clocks
        intrusive_lists
        bit_flags
        text_formatting
        json
        net
        legacy_entities_and_world
)
