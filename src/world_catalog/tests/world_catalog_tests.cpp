#include "rots/world_catalog/world_compiler.h"
#include <gtest/gtest.h>
#include <map>

namespace {
using namespace rots::world_catalog;
using namespace rots::domain_ids;
using namespace rots::persistence_dto;
using namespace rots::storage_ports;
using namespace rots::diagnostic_log;

// An in-memory world store that also records the diagnostics it is sent.
class Input final : public WorldDefinitionStore, public DiagnosticLogger {
public:
    std::map<Format, WorldDocument> documents; // The one document load returns for each family.
    mutable std::vector<Format> order; // Requested indexes in pass order.
    std::vector<Severity> levels; // Severity of each logged diagnostic, in delivery order.
    std::vector<std::string> messages; // Message text of each logged diagnostic, in delivery order.

    // Replaces a family's document with one holding only definition.
    template <class Definition>
    void put(Format format, Definition definition)
    {
        WorldFileDocument<Definition> file;
        file.records.push_back({ { }, definition });
        documents[format] = file;
    }

    // Populates one default document per family, including invalid reset and script references.
    Input()
    {
        WorldZoneDef zone;
        zone.top = 100;
        zone.commands
            = { { 'M', 0, { 7, 10 } }, { 'P', 1, { 77, 0, 9 } }, { 'L', 0, { 4, 0, -1 } } };
        put(Format::ZONES, zone);
        WorldRoomDef room;
        room.number = RoomVnum { 10 };
        room.exits.push_back({ 0, "", "", 0, -1, room.number, 4 });
        put(Format::ROOMS, room);
        WorldMobDef vendor;
        vendor.number = MobVnum { 7 };
        vendor.program = 8;
        vendor.options = "shop";
        put(Format::MOBILES, vendor);
        WorldObjDef item;
        item.number = ObjVnum { 8 };
        item.cost = 70;
        item.material = 4;
        put(Format::OBJECTS, item);
        WorldScriptDef script;
        script.commands = { { 50, 1, { 0, 6, 88 }, "" }, { 79, 2, { 0, 402 }, "" } };
        put(Format::SCRIPTS, script);
        put(Format::MUDLLE, WorldMudlleDef { 8, "Mend $00008 @end \140a b\140" });
        WorldShopDef shop;
        shop.keeper = vendor.number;
        shop.room = 10;
        shop.stock = 10;
        shop.products = { 8, -1, -1, -1, -1 };
        put(Format::SHOPS, shop);
    }

    StoreResult<std::vector<DocumentKey>> index(Format format) const override
    {
        order.push_back(format);
        return StoreResult<std::vector<DocumentKey>>::success({ { format, "named" } });
    }
    StoreResult<WorldDocument> load(const DocumentKey& key) const override
    {
        const auto found = documents.find(key.format);
        if (found == documents.end()) {
            return StoreResult<WorldDocument>::failure(StoreError::IO_FAILURE);
        }
        return StoreResult<WorldDocument>::success(found->second);
    }
    StoreStatus save(TransactionGuard&, const DocumentKey&, const WorldDocument&) override
    {
        ADD_FAILURE() << "Compilation must be read-only";
        return StoreStatus::failure(StoreError::INVALID_ARGUMENT);
    }
    void log(Severity level, std::string_view message) noexcept override
    {
        levels.push_back(level);
        messages.emplace_back(message);
    }
};

TEST(WorldCompiler, BindsInBootOrderAndReportsEveryMissingReference)
{
    Input input;
    const StoreResult<WorldCatalog> result = WorldCompiler::compile(input, input);
    ASSERT_TRUE(result);
    using Format = WorldFormat;
    const std::vector<Format> expected = { Format::SCRIPTS, Format::ZONES, Format::MUDLLE,
        Format::ROOMS, Format::MOBILES, Format::OBJECTS, Format::SHOPS };
    EXPECT_EQ(expected, input.order);
    const WorldCatalog& catalog = *result.value();
    const WorldCatalog::Tables& tables = catalog.tables();
    ASSERT_EQ(1u, tables.rooms.size());
    EXPECT_EQ(std::vector<RoomRnum> { RoomRnum { 0 } }, tables.rooms.front().destinations);
    ASSERT_EQ(1u, tables.programs.size());
    EXPECT_EQ("0010099999\140a b\140", tables.programs.front().source);
    const PrototypeCatalog& prototypes = *result.value();
    const WorldMobDef* vendor = prototypes.find_mobile(MobVnum { 7 });
    ASSERT_NE(nullptr, vendor);
    EXPECT_EQ(1, vendor->program);
    EXPECT_EQ("shop", vendor->options);
    EXPECT_EQ(nullptr, prototypes.find_mobile(MobVnum { 0 }));
    EXPECT_EQ(nullptr, prototypes.find_object(ObjVnum { 1 }));
    EXPECT_EQ(RoomRnum { -1 }, prototypes.resolve_load_room(RoomVnum { 33 }));
    ASSERT_EQ(1u, tables.shops.size());
    EXPECT_EQ(0, tables.shops[0].keeper);
    EXPECT_EQ(RoomRnum { 0 }, tables.shops[0].stock);
    EXPECT_EQ(0, tables.shops[0].definition.products[0]);
    ASSERT_EQ(1u, tables.zones.size());
    const WorldCatalog::Zone& zone = tables.zones.front();
    EXPECT_EQ(1, zone.disabled);
    EXPECT_EQ((std::vector<int> { 0, 3, 0 }), zone.bad_arguments);
    ASSERT_EQ(3u, zone.definition.commands.size());
    EXPECT_EQ('*', zone.definition.commands[1].opcode);
    EXPECT_EQ(-1, zone.definition.commands[2].args[2]);
    const std::vector<std::string> reports = {
        "ZONE ERROR: zone #-1, command 2 (P): object vnum 0 not found - command disabled",
        "ZONE ERROR: zone #-1, command 2 (P): room vnum 77 not found",
        "ZONE ERROR: zone #-1, command 2 (P): object vnum 9 not found",
        "SCRIPT ERROR: script #-1, line 1 (change exit to): direction 6 is not 0-5",
        "SCRIPT ERROR: script #-1, line 1 (change exit to): room vnum 88 not found"
    };
    EXPECT_EQ(reports, input.messages);
}

TEST(WorldCompiler, ReportsEveryRoomFieldOfAScriptThatNamesNoRoom)
{
    Input input;
    WorldScriptDef script;
    script.commands = { { 32, 1, { 90 }, "" }, { 33, 2, { 90 }, "" }, { 44, 3, { 0, 0, 90 }, "" },
        { 49, 4, { 0, 90 }, "" }, { 50, 5, { 90 }, "" }, { 66, 6, { 0, 90 }, "" }, { 68, 7, { 0, 0, 90 }, "" },
        { 74, 8, { 90 }, "" }, { 75, 9, { 90 }, "" }, { 80, 10, { 0, 90 }, "" }, { 40, 11, { 90 }, "" },
        { 65, 12, { 90 }, "" } };
    input.put(WorldFormat::SCRIPTS, script);
    WorldZoneDef zone;
    zone.top = 100;
    input.put(WorldFormat::ZONES, zone);
    ASSERT_TRUE(WorldCompiler::compile(input, input));

    const char* labels[] = { "send to room", "send to room x", "set exit state", "obj to room", "change exit to",
        "obj from room", "assign room", "if room sunlit", "teleport xl", "signal room", "teleport", "teleport x" };
    std::vector<std::string> expected;
    for (const char* label : labels) {
        expected.push_back("SCRIPT ERROR: script #-1, line " + std::to_string(expected.size() + 1) + " (" + label
            + "): room vnum 90 not found");
    }
    EXPECT_EQ(expected, input.messages);
}

TEST(WorldCompiler, AcceptsARoomVariableInEveryRoomFieldOfAScript)
{
    for (const int variable : { 102, 202, 302, 700, 800, 900 }) {
        Input input;
        WorldScriptDef script;
        script.commands = { { 32, 1, { variable }, "" }, { 40, 2, { variable }, "" },
            { 50, 3, { variable, 0, variable }, "" }, { 65, 4, { variable }, "" }, { 80, 5, { 0, variable }, "" } };
        input.put(WorldFormat::SCRIPTS, script);
        WorldZoneDef zone;
        zone.top = 100;
        input.put(WorldFormat::ZONES, zone);

        ASSERT_TRUE(WorldCompiler::compile(input, input));

        EXPECT_TRUE(input.messages.empty()) << variable << ": " << input.messages.front();
    }
}

TEST(WorldCompiler, WarnsForMissingShopReferencesAndKeepsNegativeProductMarkers)
{
    Input input;
    input.put(WorldFormat::SCRIPTS, WorldScriptDef { });
    WorldZoneDef zone;
    zone.top = 100;
    input.put(WorldFormat::ZONES, zone);
    WorldShopDef shop;
    shop.number = 91;
    shop.keeper = MobVnum { 71 };
    shop.room = 72;
    shop.stock = 73;
    shop.products = { 8, -1, 74, 0, -2 };
    input.put(WorldFormat::SHOPS, shop);
    const StoreResult<WorldCatalog> result = WorldCompiler::compile(input, input);
    ASSERT_TRUE(result);
    const std::vector<std::string> expected = {
        "SHOP ERROR: shop #91: keeper mobile 71 not found",
        "SHOP ERROR: shop #91: trading room 72 not found",
        "SHOP ERROR: shop #91: stock room 73 not found",
        "SHOP ERROR: shop #91: product object 74 not found",
        "SHOP ERROR: shop #91: product object 0 not found"
    };
    EXPECT_EQ(expected, input.messages);
    EXPECT_EQ(std::vector<Severity>(expected.size(), Severity::WARNING), input.levels);
    const WorldCatalog& catalog = *result.value();
    const std::vector<WorldCatalog::Shop>& shops = catalog.tables().shops;
    ASSERT_EQ(1u, shops.size());
    EXPECT_EQ(-1, shops.front().keeper);
    EXPECT_EQ(RoomRnum { -1 }, shops.front().stock);
    EXPECT_EQ((std::array<int, 5> { 0, -1, -1, -1, -2 }), shops.front().definition.products);
}

TEST(WorldCompiler, RejectsChainsBeforeDemotionAndKeepsOnlyOwnedOverrides)
{
    Input input;
    WorldDocument& document = input.documents[WorldFormat::OBJECTS];
    std::vector<WorldFileDocument<WorldObjDef>::AnnotatedRecord>& objects = std::get<WorldFileDocument<WorldObjDef>>(document).records;
    for (int number = 9; number <= 11; ++number) {
        WorldObjDef skin;
        skin.number = ObjVnum { number };
        skin.skin_base = number - 1;
        skin.skin_own = 1;
        skin.cost = 3;
        objects.push_back({ { }, skin });
    }
    const StoreResult<WorldCatalog> result = WorldCompiler::compile(input, input);
    ASSERT_TRUE(result);
    input.documents.clear();
    const WorldCatalog& catalog = *result.value();
    const std::vector<WorldObjDef>& items = catalog.tables().objects;
    ASSERT_EQ(4u, items.size());
    EXPECT_EQ(3, items[1].cost);
    EXPECT_EQ(4, items[1].material);
    EXPECT_EQ(0, items[2].skin_own);
    EXPECT_EQ(0, items[3].skin_base);
}

TEST(WorldCompiler, NeverPublishesAnIncompleteOrMisclassifiedWorld)
{
    Input input;
    input.documents.erase(WorldFormat::SHOPS);
    StoreResult<WorldCatalog> result = WorldCompiler::compile(input, input);
    ASSERT_FALSE(result);
    EXPECT_EQ(StoreError::IO_FAILURE, *result.error());
    input.put(WorldFormat::ZONES, WorldRoomDef { });
    result = WorldCompiler::compile(input, input);
    ASSERT_FALSE(result);
    EXPECT_EQ(StoreError::CORRUPT_DATA, *result.error());
    Input truncated;
    truncated.put(WorldFormat::MUDLLE, WorldMudlleDef { 1, "$7" });
    EXPECT_FALSE(WorldCompiler::compile(truncated, truncated));
    std::string labels;
    for (int count = 0; count <= 1000; ++count) {
        labels += "@abc";
    }
    truncated.put(WorldFormat::MUDLLE, WorldMudlleDef { 1, labels });
    EXPECT_FALSE(WorldCompiler::compile(truncated, truncated));
    Input outside;
    outside.put(WorldFormat::ZONES, WorldZoneDef { });
    EXPECT_FALSE(WorldCompiler::compile(outside, outside));
    EXPECT_EQ((std::vector<std::string> { "Room 10 is outside of any zone." }), outside.messages);
}
} // namespace
