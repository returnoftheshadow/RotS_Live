#include "passes.h"
#include <algorithm>
#include <limits>
#include <utility>

namespace rots::world_catalog {
using namespace persistence_dto;
using namespace storage_ports;
using namespace domain_ids;
using diagnostic_log::DiagnosticLogger;
using diagnostic_log::Severity;

namespace {
    // Passes every record of one family to append, in index order. Fails with the store's error, or
    // CORRUPT_DATA for a foreign document, a record append refuses, or an empty family other than
    // shops.
    template <class Definition, class Append>
    StoreStatus collect(const WorldDefinitionStore& store, WorldFormat format, Append append)
    {
        const StoreResult<std::vector<WorldDefinitionStore::DocumentKey>> index = store.index(format);
        if (!index) {
            return StoreStatus::failure(*index.error());
        }

        const std::vector<WorldDefinitionStore::DocumentKey>& keys = *index.value();
        int count = 0;
        for (const WorldDefinitionStore::DocumentKey& key : keys) {
            if (key.format != format) {
                return StoreStatus::failure(StoreError::CORRUPT_DATA);
            }

            const StoreResult<WorldDocument> loaded = store.load(key);
            if (!loaded) {
                return StoreStatus::failure(*loaded.error());
            }

            const auto* document = std::get_if<WorldFileDocument<Definition>>(loaded.value());
            if (document == nullptr) {
                return StoreStatus::failure(StoreError::CORRUPT_DATA);
            }

            for (const typename WorldFileDocument<Definition>::AnnotatedRecord& record : document->records) {
                if (count == std::numeric_limits<int>::max() || !append(record.record)) {
                    return StoreStatus::failure(StoreError::CORRUPT_DATA);
                }
                ++count;
            }
        }

        if (count == 0 && format != WorldFormat::SHOPS) {
            return StoreStatus::failure(StoreError::CORRUPT_DATA);
        }
        return StoreStatus::success({ });
    }

    // Appends room in its boot-time form. Returns false, adding nothing, when no zone from the last
    // room's on holds it or it has an invalid exit.
    bool add_room(
        WorldCatalog::Tables& in_out_tables, WorldRoomDef room, DiagnosticLogger& diagnostics)
    {
        const std::vector<WorldCatalog::Zone>& zones = in_out_tables.zones;
        std::size_t zone = 0;
        if (!in_out_tables.rooms.empty()) {
            zone = in_out_tables.rooms.back().definition.zone;
        }

        int previous_top = -1;
        int previous_number = -1;
        if (zone > 0) {
            const WorldZoneDef& previous = zones[zone - 1].definition;
            previous_top = previous.top;
            previous_number = previous.number.value();
        }

        const std::int32_t number = room.number.value();
        if (number <= previous_top) {
            diagnostics.log(Severity::ERROR,
                "Room nr " + std::to_string(number) + " is below zone top "
                    + std::to_string(previous_number) + ".");
            return false;
        }

        while (zone < zones.size() && number > zones[zone].definition.top) {
            ++zone;
        }

        if (zone == zones.size()) {
            diagnostics.log(Severity::ERROR,
                "Room " + std::to_string(number) + " is outside of any zone.");
            return false;
        }

        room.zone = static_cast<int>(zone);
        constexpr int LAST_SECTOR = 12; // SECT_SWAMP, the highest terrain code.
        const int sector = std::clamp(room.sector, 0, LAST_SECTOR);
        if (sector != room.sector) {
            diagnostics.log(Severity::WARNING,
                "SYSERR: checked_sector_type: room " + std::to_string(number) + " has sector type "
                    + std::to_string(room.sector) + "; using " + std::to_string(sector) + ".");
            room.sector = sector;
        }

        room.level = static_cast<std::uint8_t>(room.level);
        // Repeated directions replace a slot in setup_dir. Keep the final
        // occurrence only, leaving every row in the editable document.
        constexpr int DIRECTION_COUNT = 6; // NUM_OF_DIRS: exits 0-5.
        std::array<bool, DIRECTION_COUNT> seen { };
        const auto is_replaced = [&](const WorldRoomDef::Exit& exit) -> bool {
            if (exit.direction < 0 || exit.direction >= DIRECTION_COUNT) {
                return false;
            }
            return std::exchange(seen[exit.direction], true);
        };
        const auto unique_start
            = std::remove_if(room.exits.rbegin(), room.exits.rend(), is_replaced);
        room.exits.erase(room.exits.begin(), unique_start.base());
        for (WorldRoomDef::Exit& exit : room.exits) {
            if (exit.direction < 0 || exit.direction >= DIRECTION_COUNT) {
                return false;
            }
            exit.width = static_cast<std::uint8_t>(exit.width);
        }

        std::reverse(room.extras.begin(), room.extras.end());
        std::reverse(room.effects.begin(), room.effects.end());
        constexpr int PERMANENT = 32; // PERMAFFECT.
        constexpr int SPELL_EFFECT = 1; // ROOMAFF_SPELL.
        constexpr int NO_SPELL = 127; // SPELL_NONE.
        for (WorldRoomDef::Effect& effect : room.effects) {
            effect.type = static_cast<std::int16_t>(effect.type);
            effect.location = static_cast<std::int16_t>(effect.location);
            effect.modifier = static_cast<std::int16_t>(effect.modifier);
            effect.flags |= PERMANENT;
        }

        if (room.flags != 0) {
            room.effects.push_back({ SPELL_EFFECT, NO_SPELL, 0, room.flags | PERMANENT });
        }
        in_out_tables.rooms.push_back({ std::move(room), { } });
        return true;
    }

    // Converts an ASCII uppercase letter to lowercase.
    char lowercase(char letter)
    {
        if (letter >= 'A' && letter <= 'Z') {
            return static_cast<char>(letter - 'A' + 'a');
        }
        return letter;
    }

    // Lowercases the first letter when the first word is a, an or the.
    void normalize_article(std::string& in_out_text)
    {
        std::string word;
        for (const char letter : in_out_text) {
            const char folded = lowercase(letter);
            if (folded < 'a' || folded > 'z') {
                break;
            }
            word += folded;
            if (word.size() > 3) {
                return;
            }
        }

        if (word == "a" || word == "an" || word == "the") {
            in_out_text.front() = lowercase(in_out_text.front());
        }
    }

    // Puts one authored mobile into its boot-time form: program index, language skill, field
    // widths.
    void bind_mobile(WorldMobDef& in_out_mobile, const WorldCatalog::Tables& tables,
        DiagnosticLogger& diagnostics)
    {
        normalize_article(in_out_mobile.short_description);
        constexpr int NPC_FLAG = 8; // MOB_ISNPC.
        constexpr int SPECIAL_FLAG = 1; // MOB_SPEC: program is a special procedure, not a mudlle vnum.
        in_out_mobile.flags |= NPC_FLAG;
        if ((in_out_mobile.flags & SPECIAL_FLAG) == 0 && in_out_mobile.program != 0) {
            const std::vector<WorldMudlleDef>& programs = tables.programs;
            const auto is_named = [&](const WorldMudlleDef& program) -> bool {
                return program.number == in_out_mobile.program;
            };
            const auto found = std::find_if(programs.begin(), programs.end(), is_named);
            in_out_mobile.program = 0;
            if (found != programs.end()) {
                in_out_mobile.program = static_cast<int>(found - programs.begin() + 1);
            }
        }

        constexpr int LAST_RACE = 20; // RACE_TROLL, the highest race code.
        if (in_out_mobile.race < 0 || in_out_mobile.race > LAST_RACE) {
            diagnostics.log(Severity::WARNING,
                "MOB ERROR: mobile #" + std::to_string(in_out_mobile.number.value()) + ": race "
                    + std::to_string(in_out_mobile.race) + " out of range 0-"
                    + std::to_string(LAST_RACE));
        }

        if (in_out_mobile.kind == 'M') {
            in_out_mobile.corpse = 0;
        }

        constexpr int LANGUAGE_COUNT = 3; // Authored codes 1-3: animal, human and orc.
        constexpr int LANGUAGE_BASE = 120; // LANG_ANIMAL - 1, so code 1 becomes LANG_ANIMAL.
        if (in_out_mobile.language >= 1 && in_out_mobile.language <= LANGUAGE_COUNT) {
            in_out_mobile.language += LANGUAGE_BASE;
        } else {
            in_out_mobile.language = 0;
        }

        // Preserve the prototype field widths independently of host char signedness.
        for (std::int32_t* field : { &in_out_mobile.sex, &in_out_mobile.profession, &in_out_mobile.body }) {
            *field = static_cast<std::uint8_t>(*field);
        }

        for (std::int32_t* field : { &in_out_mobile.position, &in_out_mobile.default_position,
                 &in_out_mobile.offense, &in_out_mobile.parry, &in_out_mobile.dodge,
                 &in_out_mobile.damage, &in_out_mobile.energy_regen, &in_out_mobile.mana,
                 &in_out_mobile.movement, &in_out_mobile.resistance,
                 &in_out_mobile.vulnerability }) {
            *field = static_cast<std::int16_t>(*field);
        }

        for (std::int32_t* field : { &in_out_mobile.strength, &in_out_mobile.intelligence,
                 &in_out_mobile.will, &in_out_mobile.dexterity, &in_out_mobile.constitution,
                 &in_out_mobile.learning }) {
            *field = static_cast<std::int8_t>(*field);
        }
    }

    // Puts one authored object into its boot-time form: text case, extra order, field widths.
    void normalize_object(WorldObjDef& in_out_item)
    {
        normalize_article(in_out_item.short_description);
        std::string& description = in_out_item.description;
        if (!description.empty() && description.front() >= 'a' && description.front() <= 'z') {
            description.front() -= 'a' - 'A';
        }

        std::reverse(in_out_item.extras.begin(), in_out_item.extras.end());
        for (std::int32_t* field : { &in_out_item.type, &in_out_item.level, &in_out_item.rarity,
                 &in_out_item.skin_own }) {
            *field = static_cast<std::uint8_t>(*field);
        }

        for (WorldObjDef::Affect& affect : in_out_item.affects) {
            affect.location = static_cast<std::uint8_t>(affect.location);
        }
        in_out_item.material = static_cast<std::int8_t>(in_out_item.material);
        in_out_item.rent = static_cast<std::int16_t>(in_out_item.rent);
    }

    // Returns why item cannot be a skin of base (null when its vnum is unknown); empty when it can.
    std::string skin_problem(const WorldObjDef& item, const WorldObjDef* base)
    {
        if (item.number.value() == item.skin_base) {
            return "an object can't be its own base";
        }

        const std::string label = "base obj " + std::to_string(item.skin_base);
        if (base == nullptr) {
            return label + " not found";
        }

        constexpr int ITEM_KEY = 18; // ITEM_KEY.
        constexpr int ITEM_NOTE = 16; // ITEM_NOTE.
        if (base->type == ITEM_KEY) {
            return label + " is a key";
        }

        if (base->type == ITEM_NOTE) {
            return label + " is a note";
        }

        if (base->skin_base != 0) {
            return label + " is a skin of obj " + std::to_string(base->skin_base);
        }
        return { };
    }

    // Copies each valid skin's base stats into it and turns invalid skins into plain objects,
    // logging each of those.
    void apply_skins(const WorldCatalog& catalog, std::vector<WorldObjDef>& in_out_objects,
        DiagnosticLogger& diagnostics)
    {
        // Judge every chain before demoting any base, even a forward reference.
        std::vector<WorldObjDef*> invalid;
        for (WorldObjDef& item : in_out_objects) {
            if (item.skin_base == 0) {
                continue;
            }

            const WorldObjDef* base = catalog.find_object(ObjVnum { item.skin_base });
            const std::string problem = skin_problem(item, base);
            if (!problem.empty()) {
                diagnostics.log(Severity::WARNING,
                    "OBJ ERROR: object #" + std::to_string(item.number.value()) + ": " + problem
                        + " - loaded as plain object");
                invalid.push_back(&item);
            }
        }

        for (WorldObjDef* item : invalid) {
            item->skin_base = 0;
            item->skin_own = 0;
        }

        constexpr int OWN_COST = 1; // SKIN_OWN_COST.
        constexpr int OWN_MATERIAL = 2; // SKIN_OWN_MATERIAL.
        for (WorldObjDef& item : in_out_objects) {
            if (item.skin_base == 0) {
                continue;
            }

            const WorldObjDef& base = *catalog.find_object(ObjVnum { item.skin_base });
            item.type = base.type;
            item.flags = base.flags;
            item.wear = base.wear;
            item.values = base.values;
            item.weight = base.weight;
            item.rent = base.rent;
            item.level = base.level;
            item.rarity = base.rarity;
            item.script = base.script;
            item.version = base.version;
            item.affects = base.affects;
            if ((item.skin_own & OWN_COST) == 0) {
                item.cost = base.cost;
            }

            if ((item.skin_own & OWN_MATERIAL) == 0) {
                item.material = base.material;
            }
        }
    }
} // namespace

StoreResult<WorldCatalog> WorldCompiler::compile(
    const WorldDefinitionStore& store, DiagnosticLogger& diagnostics)
{
    using Result = StoreResult<WorldCatalog>;
    WorldCatalog catalog;
    WorldCatalog::Tables& tables = catalog.data;
    StoreStatus status = collect<WorldScriptDef>(
        store, WorldFormat::SCRIPTS, [&](const WorldScriptDef& script) -> bool {
            tables.scripts.push_back(script);
            return true;
        });

    if (!status) {
        return Result::failure(*status.error());
    }

    status = collect<WorldZoneDef>(store, WorldFormat::ZONES, [&](const WorldZoneDef& zone) -> bool {
        tables.zones.push_back({ zone, { }, 0 });
        return true;
    });

    if (!status) {
        return Result::failure(*status.error());
    }

    status = collect<WorldMudlleDef>(
        store, WorldFormat::MUDLLE, [&](const WorldMudlleDef& program) -> bool {
            tables.programs.push_back(program);
            return true;
        });

    if (!status) {
        return Result::failure(*status.error());
    }

    if (!detail::convert_programs(tables.programs)) {
        return Result::failure(StoreError::CORRUPT_DATA);
    }

    status = collect<WorldRoomDef>(store, WorldFormat::ROOMS, [&](const WorldRoomDef& room) -> bool {
        return add_room(tables, room, diagnostics);
    });

    if (!status) {
        return Result::failure(*status.error());
    }

    for (WorldCatalog::Room& room : tables.rooms) {
        for (const WorldRoomDef::Exit& exit : room.definition.exits) {
            const RoomRnum resolved = catalog.resolve_load_room(exit.destination);
            if (resolved.value() < 0 && exit.destination.value() != -1
                && exit.destination.value() != 0) {
                diagnostics.log(Severity::WARNING,
                    "Room " + std::to_string(exit.destination.value())
                        + " does not exist in database");
            }
            room.destinations.push_back(resolved);
        }
    }

    status = collect<WorldMobDef>(
        store, WorldFormat::MOBILES, [&](const WorldMobDef& mobile) -> bool {
            tables.mobiles.push_back(mobile);
            bind_mobile(tables.mobiles.back(), tables, diagnostics);
            return true;
        });

    if (!status) {
        return Result::failure(*status.error());
    }

    status = collect<WorldObjDef>(store, WorldFormat::OBJECTS, [&](const WorldObjDef& item) -> bool {
        tables.objects.push_back(item);
        normalize_object(tables.objects.back());
        return true;
    });

    if (!status) {
        return Result::failure(*status.error());
    }

    apply_skins(catalog, tables.objects, diagnostics);
    for (WorldCatalog::Zone& zone : tables.zones) {
        detail::resolve_commands(catalog, zone, diagnostics);
    }
    detail::validate_scripts(catalog, diagnostics);
    status = collect<WorldShopDef>(
        store, WorldFormat::SHOPS, [&](const WorldShopDef& shop) -> bool {
            const int keeper = catalog.mobile_index(shop.keeper);
            const RoomRnum stock = catalog.resolve_load_room(RoomVnum { shop.stock });
            tables.shops.push_back({ shop, keeper, stock });
            WorldCatalog::Shop& compiled = tables.shops.back();
            const auto warn = [&](const char* kind, int number) -> void {
                diagnostics.log(Severity::WARNING,
                    "SHOP ERROR: shop #" + std::to_string(shop.number) + ": " + kind + " "
                        + std::to_string(number) + " not found");
            };

            if (compiled.keeper < 0) {
                warn("keeper mobile", shop.keeper.value());
            }

            const RoomRnum trading_room = catalog.resolve_load_room(RoomVnum { shop.room });
            if (trading_room.value() < 0) {
                warn("trading room", shop.room);
            }

            if (compiled.stock.value() < 0) {
                warn("stock room", shop.stock);
            }

            WorldShopDef& definition = compiled.definition;
            for (std::int32_t& product : definition.products) {
                if (product >= 0) {
                    const int resolved = catalog.object_index(ObjVnum { product });
                    if (resolved < 0) {
                        warn("product object", product);
                    }
                    product = resolved;
                }
            }

            for (std::int32_t& trade : definition.trades) {
                trade = static_cast<std::uint8_t>(trade);
            }
            return true;
        });

    if (!status) {
        return Result::failure(*status.error());
    }
    return Result::success(std::move(catalog));
}
} // namespace rots::world_catalog
