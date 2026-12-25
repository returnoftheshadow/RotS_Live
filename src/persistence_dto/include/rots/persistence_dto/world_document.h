#ifndef ROTS_PERSISTENCE_DTO_WORLD_DOCUMENT_H
#define ROTS_PERSISTENCE_DTO_WORLD_DOCUMENT_H

#include "rots/domain_ids/domain_ids.h"
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace rots::persistence_dto {

// World file families, each with its legacy file extension.
enum class WorldFormat {
    ROOMS, // wld
    MOBILES, // mob
    OBJECTS, // obj
    ZONES, // zon
    SHOPS, // shp
    SCRIPTS, // scr
    MUDLLE // mdl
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
    std::int32_t flags = 0; // Permanent room flag bits.
    std::int32_t sector = 0; // SECT_* terrain code, 0-12.
    std::int32_t level = 0; // Builder-assigned level, 0-255; 0 when the column is absent.

    // One direction and its destination.
    struct Exit {
        std::int32_t direction = 0; // 0-5: north, east, south, west, up, down.
        std::string description; // Directional look text.
        std::string keyword; // Words that name the door in commands; the first one is shown.
        std::int32_t flags = 0; // EX_* door bits.
        std::int32_t key = -1; // Vnum of the key; -1 for no keyhole.
        domain_ids::RoomVnum destination { -1 }; // Destination room vnum; -1 leads nowhere.
        std::int32_t width = 0; // 1-6, or 0 for the sector default.
    };

    // A permanent room effect.
    struct Effect {
        std::int32_t type = 0; // ROOMAFF_* code.
        std::int32_t location = 0; // Spell number for a spell effect.
        std::int32_t modifier = 0; // Spell level.
        std::int32_t flags = 0; // Room flags the effect sets.
    };

    std::vector<Exit> exits; // Direction records in source order.
    std::vector<WorldExtra> extras; // Inspectable room details.
    std::vector<Effect> effects; // Authored F rows.
};

// One mobile prototype.
struct WorldMobDef {
    domain_ids::MobVnum number { -1 }; // Authored mobile key.
    std::string keywords; // Lookup text.
    std::string short_description; // Inline name.
    std::string long_description; // Presence in a room.
    std::string description; // Inspection text.
    std::int32_t flags = 0; // MOB_* behavior bits.
    std::int32_t affected = 0; // AFF_* bits always active.
    std::int32_t alignment = 0; // -1000 to 1000; good from 100, evil from -100.
    char kind = 'M'; // N includes death cries.
    std::string cry; // Local death message.
    std::string distant_cry; // Adjacent death message.

    std::int32_t level = 0; // Combat level of the mobile.
    std::int32_t offense = 0; // Base offensive combat bonus.
    std::int32_t parry = 0; // Base parry defense bonus.
    std::int32_t dodge = 0; // Base dodge defense bonus.
    std::int32_t hit = 0; // Minimum hit points rolled when loaded.
    std::int32_t max_hit = 0; // Maximum hit points rolled when loaded.
    std::int32_t damage = 0; // Bonus added to each hit before offense and strength scale it.
    std::int32_t energy_regen = 0; // Rate attack energy returns; higher attacks faster.
    std::int32_t gold = 0; // Copper coins carried when loaded.
    std::int32_t experience = 0; // Experience points awarded for killing the mobile.
    std::int32_t owner = 0; // Legacy owner column discarded at boot.
    std::int32_t position = 0; // Initial POSITION_* posture when loaded.
    std::int32_t default_position = 0; // Default POSITION_* posture the mobile returns to.
    std::int32_t sex = 0; // Gender code: 0 neutral, 1 male, 2 female.
    std::int32_t race = 0; // RACE_* code of the mobile.
    std::int32_t preferences = 0; // Races it attacks on sight, bit N for race N.
    std::int32_t weight = 0; // Weight in hundredths of a pound.
    std::int32_t height = 0; // Height in centimeters.

    // Special procedure number when MOB_SPEC is set, otherwise a mudlle vnum; 0 for none.
    std::int32_t program = 0;

    std::int32_t butcher_item = 0; // Vnum of the object butchering yields; 0 for none.
    std::int32_t corpse = 0; // Vnum of a special corpse, read only from N records; 0 for none.
    std::int32_t roleplay = 0; // Races it offers its services to, bit N for race N; 0 for all.
    std::int32_t profession = 0; // PROF_* code.
    std::int32_t mana = 0; // Maximum mana points.
    std::int32_t movement = 0; // Maximum movement points.
    std::int32_t body = 0; // Index into the server's hit-location table.
    std::int32_t saving_throw = 0; // Higher means less spell damage taken; may be negative.
    std::int32_t strength = 0; // Strength score; values of 0 or less load as 17.
    std::int32_t intelligence = 0; // Intelligence score; values of 0 or less load as 17.
    std::int32_t will = 0; // Willpower score; values of 0 or less load as 17.
    std::int32_t dexterity = 0; // Dexterity score; values of 0 or less load as 17.
    std::int32_t constitution = 0; // Constitution score; values of 0 or less load as 17.
    std::int32_t learning = 0; // Learning score; values of 0 or less load as 17.

    // Authored 0 common, 1 animal, 2 human, 3 orc; a WorldCatalog holds the skill number.
    std::int32_t language = 0;

    std::int32_t perception = 0; // 0-100; -1 for the race default.
    std::int32_t resistance = 0; // Resisted RESIST_* attack kinds, bit N for kind N.
    std::int32_t vulnerability = 0; // Vulnerable RESIST_* attack kinds, bit N for kind N.

    std::int32_t script = 0; // Script vnum; 0 for none.
    std::int32_t spirit = 0; // Spirit points.
    std::int32_t teach = 0; // Races a guildmaster teaches, bit N for race N.
    std::string options; // Mob program settings, one per line.
};

// One object prototype.
struct WorldObjDef {
    domain_ids::ObjVnum number { -1 }; // Authored item key.
    std::string keywords; // Lookup text.
    std::string short_description; // Inline label.
    std::string description; // Presence in a room.
    std::string action; // Text shown on looking at it, such as the writing on a note.
    std::int32_t type = 0; // ITEM_* type code.
    std::int32_t flags = 0; // ITEM_* property bits.
    std::int32_t wear = 0; // ITEM_TAKE and the bits for the slots it fits.
    std::array<std::int32_t, 5> values { }; // Meaning depends on type.
    std::int32_t weight = 0; // Hundredths of a pound.
    std::int32_t cost = 0; // Base value in copper; shops refuse items below 1.

    // Daily rent rate in copper; -1 for a hundredth of cost, lower for items that cannot be rented.
    std::int32_t rent = 0;

    std::int32_t level = 0; // Item power, 0-255.
    std::int32_t rarity = 0; // Rarity tier; unused by the game.
    std::int32_t material = 0; // Material index, such as 1 cloth or 3 chain.
    std::int32_t script = 0; // Script vnum; 0 for none.
    std::int32_t version = 0; // 0 never versioned, positive active, negative disabled.
    std::int32_t skin_base = 0; // Vnum of the object this is a skin of; 0 for none.
    std::int32_t skin_own = 0; // SKIN_OWN_* bits: 1 keeps its own cost, 2 its own material.
    std::vector<WorldExtra> extras; // Inspectable item details.

    // One applied stat modifier.
    struct Affect {
        std::int32_t location = 0; // APPLY_* code of the changed attribute.
        std::int32_t modifier = 0; // Amount applied to location; for APPLY_RESIST, a RESIST_* kind.
    };

    std::array<Affect, 2> affects { }; // Unused slots remain zero.
};

// One zone and its reset rows.
struct WorldZoneDef {
    domain_ids::ZoneVnum number { -1 }; // From the file's opening # line.
    std::string name; // Builder label.
    std::string description; // Area summary.
    std::string map; // Builder map.
    std::vector<std::int32_t> owners; // Ordered builder IDs without sentinel.
    char symbol = '?'; // Map glyph.

    std::int32_t map_x = 0; // World map column coordinate.
    std::int32_t map_y = 0; // World map row coordinate.

    std::int32_t level = 0; // Suggested level.
    std::int32_t top = 0; // Highest room vnum in the zone.
    std::int32_t lifespan = 0; // Minutes between resets.

    // Reset policy: 0 never, 1 when empty, 2 always, 3 when empty or after three lifespans.
    std::int32_t mode = 0;

    // One reset, section or disabled row.
    struct Command {
        // Reset opcode, such as M for mobile; '=' is a section title and '*' a disabled row.
        char opcode = '.';

        // Bits for what must hold first, such as the previous command having run.
        std::int32_t condition = 0;

        std::array<std::int32_t, 7> args { }; // Arguments in wire order.
    };

    std::vector<Command> commands; // All rows before S.
};

// One shop and its trading rules.
struct WorldShopDef {
    std::int32_t number = -1; // From the shop's opening # line.
    domain_ids::MobVnum keeper { -1 }; // Vnum of the shopkeeper.
    std::array<std::int32_t, 5> products { }; // Object numbers or negative sentinels.
    std::int32_t buy = 0; // Percent of an item's cost the player pays.
    std::int32_t sell = 0; // Percent of an item's cost the keeper pays.
    std::array<std::int32_t, 5> trades { }; // ITEM_* types the keeper buys.

    // Keeper's replies: item not stocked, player lacks the item, will not buy it, keeper cannot
    // pay, player cannot pay, item bought from the shop, item sold to it.
    std::array<std::string, 7> messages;

    std::int32_t temper = 0; // Reaction code when the player cannot pay.

    std::int32_t attack = 0; // Authored attack-reaction code retained for round-trip compatibility.
    std::int32_t material = 0; // Bits of the materials the keeper buys; 0 for all.
    std::int32_t room = 0; // Vnum of the trading room.
    std::int32_t stock = 0; // Vnum of the stock room holding shop inventory.

    std::array<std::int32_t, 3> hours { }; // Game hours: first opening and closing, second opening.
    std::optional<std::int32_t> second_close; // Absent in some authored shops.
};

// One script and its instructions.
struct WorldScriptDef {
    std::int32_t number = -1; // Script vnum.
    std::string source; // Authored script description.
    std::string name; // Builder label.

    // A script instruction and its operands.
    struct Instruction {
        std::int32_t opcode = 0; // SCRIPT_* command number.
        std::int32_t line = 0; // Builder line number.
        std::array<std::int32_t, 6> parameters { }; // Arguments whose meaning depends on opcode.
        std::string text; // Text argument, such as a line to say.
    };

    std::vector<Instruction> commands; // Execution order.
};

// One mudlle program.
struct WorldMudlleDef {
    std::int32_t number = -1; // Program vnum.
    std::string source; // Authored text; bytecode in a WorldCatalog.
};

// A world file's bytes and the records decoded from them.
template <class Definition>
struct WorldFileDocument {
    // A byte range within source.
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

// A decoded world file of any family.
using WorldDocument = std::variant<RoomFileDocument, WorldFileDocument<WorldMobDef>,
    WorldFileDocument<WorldObjDef>, WorldFileDocument<WorldZoneDef>,
    WorldFileDocument<WorldShopDef>, WorldFileDocument<WorldScriptDef>,
    WorldFileDocument<WorldMudlleDef>>;

} // namespace rots::persistence_dto

#endif
