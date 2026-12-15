#pragma once

#include "rots/domain_ids/domain_ids.h"
#include <cstdint>
#include <string>
#include <variant>
#include <vector>

namespace rots::persistence_dto {

// An authored room before exit resolution.
struct WorldRoomDef {
    domain_ids::RoomVnum number { -1 }; // Authored room key.
    std::string name; // Display label.
};

// Mobile prototype before runtime allocation.
struct WorldMobDef {
    domain_ids::MobVnum number { -1 }; // Authored mobile key.
    std::string keywords; // Lookup text.
};

// Object prototype before skin merging.
struct WorldObjDef {
    domain_ids::ObjVnum number { -1 }; // Authored item key.
    std::string keywords; // Lookup text.
};

// An authored zone before reset compilation.
struct WorldZoneDef {
    domain_ids::ZoneVnum number { -1 }; // Zone key.
    std::string name; // Builder label.
};

// Shop binding before mobile resolution.
struct WorldShopDef {
    std::int32_t number = -1; // Shop key.
    domain_ids::MobVnum keeper { -1 }; // Authored keeper.
};

// An uncompiled script.
struct WorldScriptDef {
    std::int32_t number = -1; // Script key.
    std::string source; // Authored script body.
};

// An uncompiled mudlle program.
struct WorldMudlleDef {
    std::int32_t number = -1; // Program key.
    std::string source; // Authored program body.
};

// Own all original bytes, including trivia between records. Offsets survive copies and moves.
template <class Definition>
struct WorldFileDocument {
    // Range in the original source, measured in bytes.
    struct SourceSpan {
        std::uint64_t offset = 0; // First byte.
        std::uint64_t length = 0; // Number of bytes.
    };

    // Authored value with its original extent for localized edits.
    struct AnnotatedRecord {
        SourceSpan source; // Excludes leading and trailing trivia.
        Definition record; // Editable value.
    };

    std::string source; // Verbatim file including comments and line endings.
    std::vector<AnnotatedRecord> records; // In file order.
};

// Room definitions from one authored file.
using RoomFileDocument = WorldFileDocument<WorldRoomDef>;
// Every supported world document keeps its format-specific record type.
using WorldDocument = std::variant<RoomFileDocument, WorldFileDocument<WorldMobDef>,
    WorldFileDocument<WorldObjDef>, WorldFileDocument<WorldZoneDef>, WorldFileDocument<WorldShopDef>,
    WorldFileDocument<WorldScriptDef>, WorldFileDocument<WorldMudlleDef>>;

} // namespace rots::persistence_dto
