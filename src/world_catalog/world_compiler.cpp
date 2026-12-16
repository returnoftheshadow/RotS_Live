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
    template <class Definition, class Append>
    StoreStatus collect(const WorldDefinitionStore& store, WorldFormat format, Append append)
    {
        const auto index = store.index(format);
        if (!index) {
            return StoreStatus::failure(*index.error());
        }
        int count = 0;
        for (const auto& key : *index.value()) {
            if (key.format != format) {
                return StoreStatus::failure(StoreError::CorruptData);
            }
            const auto loaded = store.load(key);
            if (!loaded) {
                return StoreStatus::failure(*loaded.error());
            }
            const auto* document = std::get_if<WorldFileDocument<Definition>>(loaded.value());
            if (!document) {
                return StoreStatus::failure(StoreError::CorruptData);
            }
            for (const auto& record : document->records) {
                if (count == std::numeric_limits<int>::max() || !append(record.record)) {
                    return StoreStatus::failure(StoreError::CorruptData);
                }
                ++count;
            }
        }
        if (!count && format != WorldFormat::Shops) {
            return StoreStatus::failure(StoreError::CorruptData);
        }
        return StoreStatus::success({ });
    }

    bool add_room(WorldCatalog::Tables& tables, WorldRoomDef room, DiagnosticLogger& diagnostics)
    {
        std::size_t zone = tables.rooms.empty() ? 0 : tables.rooms.back().definition.zone;
        const auto number = room.number.value();
        if (number <= (zone ? tables.zones[zone - 1].definition.top : -1)) {
            const int previous = zone ? tables.zones[zone - 1].definition.number.value() : -1;
            diagnostics.log(Severity::Error, "Room nr " + std::to_string(number) + " is below zone top " + std::to_string(previous) + ".");
            return false;
        }
        while (zone < tables.zones.size() && number > tables.zones[zone].definition.top) {
            ++zone;
        }
        if (zone == tables.zones.size()) {
            diagnostics.log(Severity::Error, "Room " + std::to_string(number) + " is outside of any zone.");
            return false;
        }
        room.zone = static_cast<int>(zone);
        const int sector = std::clamp(room.sector, 0, 12);
        if (sector != room.sector) {
            diagnostics.log(Severity::Warning, "SYSERR: checked_sector_type: room " + std::to_string(number) + " has sector type " + std::to_string(room.sector) + "; using " + std::to_string(sector) + ".");
            room.sector = sector;
        }
        room.level = static_cast<std::uint8_t>(room.level);
        // Repeated directions replace a slot in setup_dir. Keep the final
        // occurrence only, leaving every row in the editable document.
        std::array<bool, 6> seen { };
        auto unique_start = std::remove_if(room.exits.rbegin(), room.exits.rend(), [&](const auto& exit) -> bool {
            if (exit.direction < 0 || exit.direction >= 6) {
                return false;
            }
            return std::exchange(seen[exit.direction], true);
        });
        room.exits.erase(room.exits.begin(), unique_start.base());
        for (auto& exit : room.exits) {
            if (exit.direction < 0 || exit.direction >= 6) {
                return false;
            }
            exit.width = static_cast<std::uint8_t>(exit.width);
        }
        std::reverse(room.extras.begin(), room.extras.end());
        std::reverse(room.effects.begin(), room.effects.end());
        constexpr int permanent = 32;
        for (auto& effect : room.effects) {
            effect.type = static_cast<std::int16_t>(effect.type);
            effect.location = static_cast<std::int16_t>(effect.location);
            effect.modifier = static_cast<std::int16_t>(effect.modifier);
            effect.flags |= permanent;
        }
        if (room.flags) {
            room.effects.push_back({ 1, 127, 0, room.flags | permanent });
        }
        tables.rooms.push_back({ std::move(room), { } });
        return true;
    }

    char lowercase(char letter)
    {
        return letter >= 'A' && letter <= 'Z' ? letter + 'a' - 'A' : letter;
    }

    void normalize_article(std::string& text)
    {
        std::string word;
        for (const auto letter : text) {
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
            text.front() = lowercase(text.front());
        }
    }

    void bind_mobile(WorldMobDef& mobile, const WorldCatalog::Tables& tables, DiagnosticLogger& diagnostics)
    {
        normalize_article(mobile.short_description);
        constexpr int npc = 8;
        constexpr int special = 1;
        mobile.flags |= npc;
        if (!(mobile.flags & special) && mobile.program) {
            const auto found = std::find_if(tables.programs.begin(), tables.programs.end(), [&](const auto& program) -> bool { return program.number == mobile.program; });
            mobile.program = found == tables.programs.end() ? 0 : static_cast<int>(found - tables.programs.begin() + 1);
        }
        if (mobile.race < 0 || mobile.race > 20) {
            diagnostics.log(Severity::Warning, "MOB ERROR: mobile #" + std::to_string(mobile.number.value()) + ": race " + std::to_string(mobile.race) + " out of range 0-20");
        }
        if (mobile.kind == 'M') {
            mobile.corpse = 0;
        }
        mobile.language = mobile.language >= 1 && mobile.language <= 3 ? 120 + mobile.language : 0;
        // Preserve the prototype field widths independently of host char signedness.
        for (auto* field : { &mobile.sex, &mobile.profession, &mobile.body }) {
            *field = static_cast<std::uint8_t>(*field);
        }
        for (auto* field : { &mobile.position, &mobile.default_position, &mobile.offense, &mobile.parry, &mobile.dodge, &mobile.damage, &mobile.energy_regen, &mobile.mana, &mobile.movement, &mobile.resistance, &mobile.vulnerability }) {
            *field = static_cast<std::int16_t>(*field);
        }
        for (auto* field : { &mobile.strength, &mobile.intelligence, &mobile.will, &mobile.dexterity, &mobile.constitution, &mobile.learning }) {
            *field = static_cast<std::int8_t>(*field);
        }
    }

    void normalize_object(WorldObjDef& item)
    {
        normalize_article(item.short_description);
        if (!item.description.empty() && item.description.front() >= 'a' && item.description.front() <= 'z') {
            item.description.front() -= 'a' - 'A';
        }
        std::reverse(item.extras.begin(), item.extras.end());
        for (auto* field : { &item.type, &item.level, &item.rarity, &item.skin_own }) {
            *field = static_cast<std::uint8_t>(*field);
        }
        for (auto& affect : item.affects) {
            affect.location = static_cast<std::uint8_t>(affect.location);
        }
        item.material = static_cast<std::int8_t>(item.material);
        item.rent = static_cast<std::int16_t>(item.rent);
    }

    std::string skin_problem(const WorldObjDef& item, const WorldObjDef* base)
    {
        if (item.number.value() == item.skin_base) {
            return "an object can't be its own base";
        }
        const auto label = "base obj " + std::to_string(item.skin_base);
        if (!base) {
            return label + " not found";
        }
        constexpr int key = 18;
        constexpr int note = 16;
        if (base->type == key) {
            return label + " is a key";
        }
        if (base->type == note) {
            return label + " is a note";
        }
        if (base->skin_base) {
            return label + " is a skin of obj " + std::to_string(base->skin_base);
        }
        return { };
    }

    void apply_skins(const WorldCatalog& catalog, std::vector<WorldObjDef>& objects, DiagnosticLogger& diagnostics)
    {
        // Judge every chain before demoting any base, even a forward reference.
        std::vector<WorldObjDef*> invalid;
        for (auto& item : objects) {
            if (!item.skin_base) {
                continue;
            }
            const auto problem = skin_problem(item, catalog.find_object(ObjVnum { item.skin_base }));
            if (!problem.empty()) {
                diagnostics.log(Severity::Warning, "OBJ ERROR: object #" + std::to_string(item.number.value()) + ": " + problem + " - loaded as plain object");
                invalid.push_back(&item);
            }
        }
        for (auto* item : invalid) {
            item->skin_base = 0;
            item->skin_own = 0;
        }
        for (auto& item : objects) {
            if (!item.skin_base) {
                continue;
            }
            const auto& base = *catalog.find_object(ObjVnum { item.skin_base });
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
            if (!(item.skin_own & 1)) {
                item.cost = base.cost;
            }
            if (!(item.skin_own & 2)) {
                item.material = base.material;
            }
        }
    }
} // namespace

StoreResult<WorldCatalog> WorldCompiler::compile(const WorldDefinitionStore& store, DiagnosticLogger& diagnostics)
{
    using Result = StoreResult<WorldCatalog>;
    WorldCatalog catalog;
    auto& tables = catalog.data;
    auto status = collect<WorldScriptDef>(store, WorldFormat::Scripts, [&](const auto& script) -> bool {
        tables.scripts.push_back(script);
        return true;
    });
    if (!status) {
        return Result::failure(*status.error());
    }
    status = collect<WorldZoneDef>(store, WorldFormat::Zones, [&](const auto& zone) -> bool {
        tables.zones.push_back({ zone, { }, 0 });
        return true;
    });
    if (!status) {
        return Result::failure(*status.error());
    }
    status = collect<WorldMudlleDef>(store, WorldFormat::Mudlle, [&](const auto& program) -> bool {
        tables.programs.push_back(program);
        return true;
    });
    if (!status) {
        return Result::failure(*status.error());
    }
    if (!detail::convert_programs(tables.programs)) {
        return Result::failure(StoreError::CorruptData);
    }
    status = collect<WorldRoomDef>(store, WorldFormat::Rooms, [&](const auto& room) -> bool {
        return add_room(tables, room, diagnostics);
    });
    if (!status) {
        return Result::failure(*status.error());
    }
    for (auto& room : tables.rooms) {
        for (const auto& exit : room.definition.exits) {
            const auto resolved = catalog.resolve_load_room(exit.destination);
            if (resolved.value() < 0 && exit.destination.value() != -1 && exit.destination.value() != 0) {
                diagnostics.log(Severity::Warning, "Room " + std::to_string(exit.destination.value()) + " does not exist in database");
            }
            room.destinations.push_back(resolved);
        }
    }
    status = collect<WorldMobDef>(store, WorldFormat::Mobiles, [&](const auto& mobile) -> bool {
        tables.mobiles.push_back(mobile);
        bind_mobile(tables.mobiles.back(), tables, diagnostics);
        return true;
    });
    if (!status) {
        return Result::failure(*status.error());
    }
    status = collect<WorldObjDef>(store, WorldFormat::Objects, [&](const auto& item) -> bool {
        tables.objects.push_back(item);
        normalize_object(tables.objects.back());
        return true;
    });
    if (!status) {
        return Result::failure(*status.error());
    }
    apply_skins(catalog, tables.objects, diagnostics);
    for (auto& zone : tables.zones) {
        detail::resolve_commands(catalog, zone, diagnostics);
    }
    detail::validate_scripts(catalog, diagnostics);
    status = collect<WorldShopDef>(store, WorldFormat::Shops, [&](const auto& shop) -> bool {
        tables.shops.push_back({ shop, catalog.mobile_index(shop.keeper), catalog.resolve_load_room(RoomVnum { shop.stock }) });
        auto& compiled = tables.shops.back();
        const auto warn = [&](const char* kind, int number) -> void {
            diagnostics.log(Severity::Warning, "SHOP ERROR: shop #" + std::to_string(shop.number) + ": " + kind + " " + std::to_string(number) + " not found");
        };
        if (compiled.keeper < 0) {
            warn("keeper mobile", shop.keeper.value());
        }
        if (catalog.resolve_load_room(RoomVnum { shop.room }).value() < 0) {
            warn("trading room", shop.room);
        }
        if (compiled.stock.value() < 0) {
            warn("stock room", shop.stock);
        }
        auto& definition = compiled.definition;
        for (auto& product : definition.products) {
            if (product >= 0) {
                const int resolved = catalog.object_index(ObjVnum { product });
                if (resolved < 0) {
                    warn("product object", product);
                }
                product = resolved;
            }
        }
        for (auto& trade : definition.trades) {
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
