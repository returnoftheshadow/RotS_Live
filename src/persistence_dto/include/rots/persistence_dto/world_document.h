#pragma once

#include "rots/domain_ids/domain_ids.h"
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace rots::persistence_dto {

// The seven legacy file families.
enum class WorldFormat {
    Rooms, // wld
    Mobiles, // mob
    Objects, // obj
    Zones, // zon
    Shops, // shp
    Scripts, // scr
    Mudlle // mdl
};

// A keyword and its inspectable text, in file order.
struct WorldExtra {
    std::string keyword; // Lookup words.
    std::string description; // Text shown on inspection.
};

// An authored room before exit resolution.
struct WorldRoomDef {
    domain_ids::RoomVnum number { -1 }; // Authored room key.
    std::string name; // Display label.
    std::string description; // Room text.
    std::int32_t zone = 0; // Builder hint, superseded by zone tops at boot.
    std::int32_t flags = 0; // Permanent room bits.
    std::int32_t sector = 0; // Terrain code.
    std::int32_t level = 0; // Suggested level.

    // One direction and its destination.
    struct Exit {
        std::int32_t direction = 0; // Compass index.
        std::string description; // Directional look text.
        std::string keyword; // Door command keyword.
        std::int32_t flags = 0; // Door properties.
        std::int32_t key = -1; // Key object number.
        domain_ids::RoomVnum destination { -1 }; // Unresolved target.
        std::int32_t width = 0; // Passage width.
    };
    // A permanent room effect.
    struct Effect {
        std::int32_t type = 0; // Affect code.
        std::int32_t location = 0; // Target or spell.
        std::int32_t modifier = 0; // Applied magnitude.
        std::int32_t flags = 0; // Effect bits.
    };
    std::vector<Exit> exits; // Direction records in source order.
    std::vector<WorldExtra> extras; // Inspectable room details.
    std::vector<Effect> effects; // Authored F rows.
};

// Mobile prototype before runtime allocation.
struct WorldMobDef {
    domain_ids::MobVnum number { -1 }; // Authored mobile key.
    std::string keywords; // Lookup text.
    std::string short_description; // Inline name.
    std::string long_description; // Presence in a room.
    std::string description; // Inspection text.
    std::int32_t flags = 0; // Mobile behavior bits.
    std::int32_t affected = 0; // Innate effects.
    std::int32_t alignment = 0; // Moral alignment.
    char kind = 'M'; // N includes death cries.
    std::string cry; // Local death message.
    std::string distant_cry; // Adjacent death message.
    std::int32_t level = 0; // Experience level.
    std::int32_t offense = 0; // Offensive bonus.
    std::int32_t parry = 0; // Parry bonus.
    std::int32_t dodge = 0; // Dodge bonus.
    std::int32_t hit = 0; // Starting health.
    std::int32_t max_hit = 0; // Maximum health.
    std::int32_t damage = 0; // Damage bonus.
    std::int32_t energy_regen = 0; // Energy per pulse.
    std::int32_t gold = 0; // Starting coins.
    std::int32_t experience = 0; // Experience reward.
    std::int32_t owner = 0; // Legacy owner column discarded at boot.
    std::int32_t position = 0; // Initial posture.
    std::int32_t default_position = 0; // Resting posture.
    std::int32_t sex = 0; // Sex code.
    std::int32_t race = 0; // Race code.
    std::int32_t preferences = 0; // Preference bits.
    std::int32_t weight = 0; // Body weight.
    std::int32_t height = 0; // Body height.
    std::int32_t program = 0; // Special procedure or mudlle reference.
    std::int32_t butcher_item = 0; // Butcher product.
    std::int32_t corpse = 0; // Corpse prototype for N records.
    std::int32_t roleplay = 0; // Roleplay bits.
    std::int32_t profession = 0; // Profession code.
    std::int32_t mana = 0; // Maximum mana.
    std::int32_t movement = 0; // Maximum movement.
    std::int32_t body = 0; // Body plan.
    std::int32_t saving_throw = 0; // Saving throw bonus.
    std::int32_t strength = 0; // Strength score.
    std::int32_t intelligence = 0; // Intelligence score.
    std::int32_t will = 0; // Will score.
    std::int32_t dexterity = 0; // Dexterity score.
    std::int32_t constitution = 0; // Constitution score.
    std::int32_t learning = 0; // Learning score.
    std::int32_t language = 0; // Spoken language.
    std::int32_t perception = 0; // Perception score.
    std::int32_t resistance = 0; // Resistance bits.
    std::int32_t vulnerability = 0; // Vulnerability bits.
    std::int32_t script = 0; // Script reference.
    std::int32_t spirit = 0; // Starting spirit.
    std::int32_t teach = 0; // Guildmaster teaching mask.
    std::string options; // Optional behavior settings.
};

// Object prototype before skin merging.
struct WorldObjDef {
    domain_ids::ObjVnum number { -1 }; // Authored item key.
    std::string keywords; // Lookup text.
    std::string short_description; // Inline label.
    std::string description; // Presence in a room.
    std::string action; // Use message.
    std::int32_t type = 0; // Item code.
    std::int32_t flags = 0; // Property bits.
    std::int32_t wear = 0; // Wear slots.
    std::array<std::int32_t, 5> values { }; // Type-specific values.
    std::int32_t weight = 0; // Raw weight.
    std::int32_t cost = 0; // Sale price.
    std::int32_t rent = 0; // Daily cost.
    std::int32_t level = 0; // Item level.
    std::int32_t rarity = 0; // Rarity tier.
    std::int32_t material = 0; // Material code.
    std::int32_t script = 0; // Script reference.
    std::int32_t version = 0; // Refresh generation.
    std::int32_t skin_base = 0; // Parent object number.
    std::int32_t skin_own = 0; // Cost and material overrides.
    std::vector<WorldExtra> extras; // Inspectable item details.
    // One applied stat modifier.
    struct Affect {
        std::int32_t location = 0; // Stat code.
        std::int32_t modifier = 0; // Applied amount.
    };
    std::array<Affect, 2> affects { }; // Unused slots remain zero.
};

// An authored zone before reset compilation.
struct WorldZoneDef {
    domain_ids::ZoneVnum number { -1 }; // Zone key.
    std::string name; // Builder label.
    std::string description; // Area summary.
    std::string map; // Builder map.
    std::vector<std::int32_t> owners; // Ordered builder IDs without sentinel.
    char symbol = '?'; // Map glyph.
    std::int32_t map_x = 0; // Map column.
    std::int32_t map_y = 0; // Map row.
    std::int32_t level = 0; // Suggested level.
    std::int32_t top = 0; // Inclusive room limit.
    std::int32_t lifespan = 0; // Minutes between resets.
    std::int32_t mode = 0; // Reset policy.
    // One reset, section or disabled row.
    struct Command {
        char opcode = '.'; // Reset operation.
        std::int32_t condition = 0; // Prior command dependency.
        std::array<std::int32_t, 7> args { }; // Arguments in wire order.
    };
    std::vector<Command> commands; // All rows before S.
};

// Shop binding before mobile resolution.
struct WorldShopDef {
    std::int32_t number = -1; // Shop key.
    domain_ids::MobVnum keeper { -1 }; // Authored keeper.
    std::array<std::int32_t, 5> products { }; // Object numbers or negative sentinels.
    std::int32_t buy = 0; // Purchase markup.
    std::int32_t sell = 0; // Sale markdown.
    std::array<std::int32_t, 5> trades { }; // Accepted item types.
    std::array<std::string, 7> messages; // Transaction responses in file order.
    std::int32_t temper = 0; // Response to lack of money.
    std::int32_t attack = 0; // Response to attack.
    std::int32_t material = 0; // Accepted materials.
    std::int32_t room = 0; // Trading room number.
    std::int32_t stock = 0; // Storeroom number.
    std::array<std::int32_t, 3> hours { }; // First interval and second opening time.
    std::optional<std::int32_t> second_close; // Absent in some authored shops.
};

// An uncompiled script.
struct WorldScriptDef {
    std::int32_t number = -1; // Script key.
    std::string source; // Authored script description.
    std::string name; // Builder label.
    // A script instruction and its operands.
    struct Instruction {
        std::int32_t opcode = 0; // Command code.
        std::int32_t line = 0; // Builder line number.
        std::array<std::int32_t, 6> parameters { }; // Script operands.
        std::string text; // Command string.
    };
    std::vector<Instruction> commands; // Execution order.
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
