#include "../db.h"
#include "../object_skins.h"
#include "../protos.h"
#include "../shop_data.h"
#include "../structs.h"
#include "../zone.h"
#include "rots/storage_fs/world_files.h"
#include "rots/world_catalog/world_compiler.h"
#include "world_fixture.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
#include <random>
#include <string>
#include <string_view>

extern shop_data* shop_index;
extern room_data world;
extern int top_of_world, top_of_mobt, top_of_objt, top_of_script_table;
extern int num_of_programs, number_of_shops;
extern int mini_mud, new_mud;
extern script_head* script_table;
extern int* mobile_program_zone;
extern char** mobile_program;
extern index_data *mob_index, *obj_index;
extern char_data* mob_proto;
extern obj_data* obj_proto;
void load_rooms(FILE*);
void load_objects(FILE*);
void index_boot(int mode);
void boot_the_shops(FILE*, const char*);
void boot_mudlle();
void renum_world();
void check_script_table();
void assign_the_shopkeepers();
void write_room(FILE*, const room_data*, int);
void write_proto(FILE*, const char_data*, int);
void write_object(FILE*, const obj_data*, int);
void write_zone(FILE*, const char_data*);
void write_script(FILE*, const char_data*);
int save_mudlle(const char_data*);

namespace {
namespace filesystem = std::filesystem;

// Runs each check in a newly started process, so the loaders' static indices never carry over.
class WorldBootDeathTest : public testing::Test {
protected:
    void SetUp() override
    {
        GTEST_FLAG_SET(death_test_style, "threadsafe");
    }
};

// A temporary copy of the fixture world that is the current directory from prepare() until
// destruction. Use it only in a death test's child process.
class ScratchWorld {
public:
    // Creates and enters the copy. Records a fatal test failure when any step fails.
    void prepare()
    {
        std::error_code error;
        original = filesystem::current_path(error);
        ASSERT_FALSE(error);
        const filesystem::path temporary = filesystem::temp_directory_path(error);
        ASSERT_FALSE(error);
        std::random_device random;
        const std::random_device::result_type suffix = random();
        const filesystem::path candidate = temporary / ("rots-boot-" + std::to_string(suffix));
        ASSERT_TRUE(filesystem::create_directory(candidate, error));
        root = candidate;
        const filesystem::path fixture = rots_tests::world_fixture("");
        filesystem::copy(fixture, root / "world", filesystem::copy_options::recursive, error);
        ASSERT_FALSE(error) << error.message();
        filesystem::current_path(root, error);
        ASSERT_FALSE(error);
    }

    ~ScratchWorld()
    {
        if (!root.empty()) {
            std::error_code error;
            filesystem::current_path(original, error);
            EXPECT_FALSE(error);
            filesystem::remove_all(root, error);
            EXPECT_FALSE(error);
        }
    }

private:
    filesystem::path original; // Restored before removing the copy.
    filesystem::path root; // Set only after exclusive creation.
};

// The whole file at path. Records a test failure when it cannot be opened.
std::string read_bytes(const char* path)
{
    std::ifstream input(path, std::ios::binary);
    EXPECT_TRUE(input);
    return { std::istreambuf_iterator<char>(input), { } };
}

// Replaces the file at path with contents. Records a fatal test failure when the write fails.
void write_bytes(const char* path, std::string_view contents)
{
    std::ofstream stream(path, std::ios::binary);
    stream << contents;
    stream.close();
    ASSERT_TRUE(stream);
}

// Rewrites the scratch world so its records refer to one another. Some references are broken: room
// 1999, mobile 1998, object 1997 and program 99998 do not exist, and object 1108 is a skin of a
// skin.
void add_references()
{
    write_bytes("world/mdl/11.mdl",
        "#1101 one\n@abc Mabc $01101$01102$99998 \140a b\140 \\discard\n"
        "#1102 two\nMbad!\n#99999\n");
    write_bytes("world/scr/11.scr",
        "#1100 quay~\nNotes~\n39 7 1105 1 2 3 4 5\nload~\n"
        "50 8 1 6 1999 0 0 0\nbroken~\n32 9 1998 0 0 0 0 0\nhello~\n"
        "40 10 102 0 0 0 0 0\ngo~\n81 11 1997 0 0 0 0 0\ncue~\n999 0 0 0 0 0 0\n#99999\n");
    write_bytes("world/wld/11.wld",
        "#1101\nDock~\nText~\n99 4 2 7\nD0\nGate~\ndoor~\n1 1106 1102 3\n"
        "D1\n~\n~\n0 -1 1999 0\nE\nfirst~\none~\nE\nlast~\ntwo~\nF\n8 9 10 11\nS\n"
        "#1102\nStore~\n~\n0 0 0 0\nS\n#99999\n$~\n");
    write_bytes("world/mob/index", "11.mob\nguildmasters.mob\n$\n");
    write_bytes("world/mob/guildmasters.mob",
        "#1107\nvendor~\nThe vendor~\nLong~\nFull~\n2 4 -5 N\ncry~\necho~\n"
        "6 7 8 9 10 11 12 13\n14 15 16\n8 7 1 2 3\n70 90 1102 87 88 89\n"
        "1 3 4 5\n-6 7 8 9 10 11 12\n2 13 14 15 1100 16 17\nstore=1\nprice 1 2x3~\n#99999\n");
    write_bytes("world/obj/11.obj",
        "#1106\nbase~\nThe base~\na base~\n~\n5 8 1\n1 2 3 4 5\n6 7 -1\n"
        "2 3 4 1100 -7\nE\nfirst~\none~\nE\nlast~\ntwo~\nA 4 -2\n"
        "#1107\nskin~\na skin~\nskin~\n~\n0 0 0\n0 0 0 0 0\n0 55 0\n0 0 0 0 0 1106 1\n"
        "#1108\nbad~\na bad skin~\nbad~\n~\n0 0 0\n0 0 0 0 0\n0 0 0\n0 0 0 0 0 1107 2\n#99999\n");
    std::string zone = read_bytes("world/zon/11.zon");
    const std::size_t stop = zone.find("\nS\n");
    ASSERT_NE(std::string::npos, stop);
    zone.insert(stop,
        "\nP 0 1999 1107 0 0 0 0\nM 1 1998 1999 0 0 0 1 1\nL 0 4 0 -1 0 0\n"
        "K 0 0 1107 1997 0 0 0 0\nA 0 5 0 1105 0 0\nO 0 1106 -1 0 0 0\nD 0 1102 1 2 0 0");
    write_bytes("world/zon/11.zon", zone);
    std::string shop = read_bytes("world/shp/11.shp");
    const std::size_t product = shop.find("-1");
    ASSERT_NE(std::string::npos, product);
    shop.replace(product, 2, "1107");
    write_bytes("world/shp/11.shp", shop);
}

using rots::world_catalog::WorldCatalog;
using namespace rots::persistence_dto;

// The compare functions below check field values with EXPECT_TRUE, so a failure never prints
// private text or numbers.

// Whether actual equals expected. A null expected matches empty text.
bool same_text(std::string_view actual, const char* expected)
{
    if (expected == nullptr) {
        return actual.empty();
    }
    return actual == expected;
}

void compare_extras(const std::vector<WorldExtra>& extras, const extra_descr_data* expected)
{
    for (const WorldExtra& extra : extras) {
        ASSERT_NE(nullptr, expected);
        EXPECT_TRUE(same_text(extra.keyword, expected->keyword));
        EXPECT_TRUE(same_text(extra.description, expected->description));
        expected = expected->next;
    }
    EXPECT_EQ(nullptr, expected);
}

void compare_room(const WorldCatalog::Room& compiled, const room_data& expected)
{
    const WorldRoomDef& room = compiled.definition;
    EXPECT_TRUE(room.number.value() == expected.number);
    EXPECT_TRUE(same_text(room.name, expected.name));
    EXPECT_TRUE(same_text(room.description, expected.description));
    EXPECT_TRUE(room.flags == expected.room_flags);
    EXPECT_TRUE(room.zone == expected.zone);
    EXPECT_TRUE(room.sector == expected.sector_type);
    EXPECT_TRUE(room.level == expected.level);
    compare_extras(room.extras, expected.ex_description);
    const affected_type* affect = expected.affected;
    for (const WorldRoomDef::Effect& effect : room.effects) {
        ASSERT_NE(nullptr, affect);
        EXPECT_TRUE(effect.type == affect->type);
        EXPECT_TRUE(effect.location == affect->location);
        EXPECT_TRUE(effect.modifier == affect->modifier);
        EXPECT_TRUE(effect.flags == affect->bitvector);
        EXPECT_TRUE(affect->duration == -1);
        affect = affect->next;
    }
    EXPECT_EQ(nullptr, affect);
    ASSERT_EQ(room.exits.size(), compiled.destinations.size());
    std::array<bool, NUM_OF_DIRS> present { };
    for (std::size_t index = 0; index < room.exits.size(); ++index) {
        const WorldRoomDef::Exit& exit = room.exits[index];
        ASSERT_TRUE(exit.direction >= 0 && exit.direction < NUM_OF_DIRS);
        EXPECT_FALSE(present[exit.direction]);
        present[exit.direction] = true;
        const room_direction_data* direction = expected.dir_option[exit.direction];
        ASSERT_NE(nullptr, direction);
        EXPECT_TRUE(same_text(exit.description, direction->general_description));
        EXPECT_TRUE(same_text(exit.keyword, direction->keyword));
        EXPECT_TRUE(exit.flags == direction->exit_info);
        EXPECT_TRUE(exit.width == direction->exit_width);
        EXPECT_TRUE(exit.key == direction->key);
        EXPECT_TRUE(compiled.destinations[index].value() == direction->to_room);
    }

    for (int direction = 0; direction < NUM_OF_DIRS; ++direction) {
        EXPECT_TRUE(present[direction] == (expected.dir_option[direction] != nullptr));
    }
}

void compare_mobile(const WorldMobDef& mobile, const char_data& expected)
{
    EXPECT_TRUE(same_text(mobile.keywords, expected.player.name));
    EXPECT_TRUE(same_text(mobile.short_description, expected.player.short_descr));
    EXPECT_TRUE(same_text(mobile.long_description, expected.player.long_descr));
    EXPECT_TRUE(same_text(mobile.description, expected.player.description));
    EXPECT_TRUE(same_text(mobile.cry, expected.player.death_cry));
    EXPECT_TRUE(same_text(mobile.distant_cry, expected.player.death_cry2));
    EXPECT_TRUE(same_text(mobile.options, expected.specials.mob_options));
    EXPECT_TRUE(mobile.flags == expected.specials2.act);
    EXPECT_TRUE(mobile.affected == expected.specials.affected_by);
    EXPECT_TRUE(mobile.alignment == expected.specials2.alignment);
    EXPECT_TRUE(mobile.level == expected.player.level);
    EXPECT_TRUE(mobile.offense == expected.points.OB);
    EXPECT_TRUE(mobile.parry == expected.points.parry);
    EXPECT_TRUE(mobile.dodge == expected.points.dodge);
    EXPECT_TRUE(mobile.hit == expected.tmpabilities.hit);
    EXPECT_TRUE(mobile.max_hit == expected.abilities.hit);
    EXPECT_TRUE(mobile.damage == expected.points.damage);
    EXPECT_TRUE(mobile.energy_regen == expected.points.ENE_regen);
    EXPECT_TRUE(mobile.gold == expected.points.gold);
    EXPECT_TRUE(mobile.experience == expected.points.exp);
    EXPECT_TRUE(mobile.position == expected.specials.position);
    EXPECT_TRUE(mobile.default_position == expected.specials.default_pos);
    EXPECT_TRUE(mobile.sex == expected.player.sex);
    EXPECT_TRUE(mobile.race == expected.player.race);
    EXPECT_TRUE(mobile.preferences == expected.specials2.pref);
    EXPECT_TRUE(mobile.weight == expected.player.weight);
    EXPECT_TRUE(mobile.height == expected.player.height);
    EXPECT_TRUE(mobile.program == expected.specials.store_prog_number);
    EXPECT_TRUE(mobile.butcher_item == expected.specials.butcher_item);
    EXPECT_TRUE(mobile.corpse == expected.player.corpse_num);
    EXPECT_TRUE(mobile.roleplay == expected.specials2.rp_flag);
    EXPECT_TRUE(mobile.profession == expected.player.prof);
    EXPECT_TRUE(mobile.mana == expected.abilities.mana);
    EXPECT_TRUE(mobile.movement == expected.abilities.move);
    EXPECT_TRUE(mobile.body == expected.player.bodytype);
    EXPECT_TRUE(mobile.saving_throw == expected.specials2.saving_throw);
    EXPECT_TRUE(mobile.strength == expected.abilities.str);
    EXPECT_TRUE(mobile.intelligence == expected.abilities.intel);
    EXPECT_TRUE(mobile.will == expected.abilities.wil);
    EXPECT_TRUE(mobile.dexterity == expected.abilities.dex);
    EXPECT_TRUE(mobile.constitution == expected.abilities.con);
    EXPECT_TRUE(mobile.learning == expected.abilities.lea);
    EXPECT_TRUE(mobile.language == expected.player.language);
    EXPECT_TRUE(mobile.perception == expected.specials2.perception);
    EXPECT_TRUE(mobile.resistance == expected.specials.resistance);
    EXPECT_TRUE(mobile.vulnerability == expected.specials.vulnerability);
    EXPECT_TRUE(mobile.script == expected.specials.script_number);
    EXPECT_TRUE(mobile.spirit == expected.points.spirit);
    EXPECT_TRUE(mobile.teach == expected.specials2.will_teach);
}

void compare_object(const WorldObjDef& item, const obj_data& expected)
{
    EXPECT_TRUE(same_text(item.keywords, expected.name));
    EXPECT_TRUE(same_text(item.short_description, expected.short_description));
    EXPECT_TRUE(same_text(item.description, expected.description));
    EXPECT_TRUE(same_text(item.action, expected.action_description));
    compare_extras(item.extras, expected.ex_description);
    const obj_flag_data& stats = expected.obj_flags;
    EXPECT_TRUE(item.type == stats.type_flag);
    EXPECT_TRUE(item.flags == stats.extra_flags);
    EXPECT_TRUE(item.wear == stats.wear_flags);
    EXPECT_TRUE(item.weight == stats.weight);
    EXPECT_TRUE(item.cost == stats.cost);
    EXPECT_TRUE(item.rent == stats.cost_per_day);
    EXPECT_TRUE(item.level == stats.level);
    EXPECT_TRUE(item.rarity == stats.rarity);
    EXPECT_TRUE(item.material == stats.material);
    EXPECT_TRUE(item.script == stats.script_number);
    EXPECT_TRUE(item.version == stats.version);
    EXPECT_TRUE(item.skin_base == stats.skin_base);
    EXPECT_TRUE(item.skin_own == stats.skin_own);
    for (std::size_t index = 0; index < item.values.size(); ++index) {
        EXPECT_TRUE(item.values[index] == stats.value[index]);
    }

    for (std::size_t index = 0; index < item.affects.size(); ++index) {
        EXPECT_TRUE(item.affects[index].location == expected.affected[index].location);
        EXPECT_TRUE(item.affects[index].modifier == expected.affected[index].modifier);
    }
}

void compare_zone(const WorldCatalog::Zone& compiled, const zone_data& expected)
{
    const WorldZoneDef& zone = compiled.definition;
    EXPECT_TRUE(zone.number.value() == expected.number);
    EXPECT_TRUE(same_text(zone.name, expected.name));
    EXPECT_TRUE(same_text(zone.description, expected.description));
    EXPECT_TRUE(same_text(zone.map, expected.map));
    EXPECT_TRUE(zone.symbol == expected.symbol);
    EXPECT_TRUE(zone.map_x == expected.x);
    EXPECT_TRUE(zone.map_y == expected.y);
    EXPECT_TRUE(zone.level == expected.level);
    EXPECT_TRUE(zone.top == expected.top);
    EXPECT_TRUE(zone.lifespan == expected.lifespan);
    EXPECT_TRUE(zone.mode == expected.reset_mode);
    const owner_list* owner = expected.owners;
    for (const int number : zone.owners) {
        ASSERT_NE(nullptr, owner);
        EXPECT_TRUE(number == owner->owner);
        owner = owner->next;
    }
    ASSERT_NE(nullptr, owner);
    EXPECT_TRUE(owner->owner == 0);
    EXPECT_TRUE(compiled.disabled == expected.cmds_disabled);
    ASSERT_EQ(zone.commands.size(), static_cast<std::size_t>(expected.cmdno));
    ASSERT_EQ(zone.commands.size(), compiled.bad_arguments.size());
    for (std::size_t index = 0; index < zone.commands.size(); ++index) {
        const WorldZoneDef::Command& command = zone.commands[index];
        const reset_com& row = expected.cmd[index];
        EXPECT_TRUE(command.opcode == row.command);
        EXPECT_TRUE(command.condition == row.if_flag);
        EXPECT_TRUE(compiled.bad_arguments[index] == row.bad_arg);
        const std::array<int, 7> arguments { row.arg1, row.arg2, row.arg3, row.arg4, row.arg5,
            row.arg6, row.arg7 };
        EXPECT_TRUE(command.args == arguments);
    }
}

void compare_script(const WorldScriptDef& script, const script_head& expected)
{
    EXPECT_TRUE(script.number == expected.number);
    EXPECT_TRUE(same_text(script.name, expected.name));
    EXPECT_TRUE(same_text(script.source, expected.description));
    const script_data* previous = nullptr;
    const script_data* row = expected.script;
    for (const WorldScriptDef::Instruction& command : script.commands) {
        ASSERT_NE(nullptr, row);
        EXPECT_TRUE(previous == row->prev);
        EXPECT_TRUE(command.opcode == row->command_type);
        EXPECT_TRUE(command.line == row->number);
        EXPECT_TRUE(same_text(command.text, row->text));
        for (std::size_t index = 0; index < command.parameters.size(); ++index) {
            EXPECT_TRUE(command.parameters[index] == row->param[index]);
        }
        previous = row;
        row = row->next;
    }
    EXPECT_EQ(nullptr, row);
}

void compare_shop(const WorldCatalog::Shop& compiled, const shop_data& expected)
{
    const WorldShopDef& shop = compiled.definition;
    EXPECT_TRUE(compiled.keeper == expected.keeper);
    EXPECT_TRUE(shop.stock == expected.stock_room);
    EXPECT_TRUE(compiled.stock.value() == real_room(expected.stock_room));
    EXPECT_TRUE(shop.buy == expected.profit_buy);
    EXPECT_TRUE(shop.sell == expected.profit_sell);
    EXPECT_TRUE(shop.temper == expected.temper1);
    EXPECT_TRUE(shop.attack == expected.temper2);
    EXPECT_TRUE(shop.material == expected.material);
    EXPECT_TRUE(shop.room == expected.in_room);
    EXPECT_TRUE(shop.hours[0] == expected.open1);
    EXPECT_TRUE(shop.hours[1] == expected.close1);
    EXPECT_TRUE(shop.hours[2] == expected.open2);
    // boot_the_shops leaves close2 unset for any shop after the first when the column is absent.
    if (shop.second_close) {
        EXPECT_TRUE(*shop.second_close == expected.close2);
    }

    for (std::size_t index = 0; index < shop.products.size(); ++index) {
        EXPECT_TRUE(shop.products[index] == expected.producing[index]);
        EXPECT_TRUE(shop.trades[index] == expected.type[index]);
    }
    const char* messages[] = { expected.no_such_item1, expected.no_such_item2,
        expected.do_not_buy, expected.missing_cash1, expected.missing_cash2, expected.message_buy,
        expected.message_sell };
    for (std::size_t index = 0; index < shop.messages.size(); ++index) {
        EXPECT_TRUE(same_text(shop.messages[index], messages[index]));
    }
}

// Records what the world compiler logs, so a test can compare it with the legacy boot log.
class BootDiagnostics final : public rots::diagnostic_log::DiagnosticLogger {
public:
    std::vector<std::string> messages; // Every message, in the order logged.
    void log(rots::diagnostic_log::Severity, std::string_view message) noexcept override
    {
        messages.emplace_back(message);
    }
};

// Compiles the current directory's world and checks it, entry by entry, against the tables the
// legacy loaders filled. The compiler logs to diagnostics.
void compare_catalog(BootDiagnostics& diagnostics)
{
    std::error_code error;
    const filesystem::path root = filesystem::current_path(error);
    ASSERT_FALSE(error);
    rots::storage_fs::AtomicFileStore storage(root, diagnostics);
    rots::storage_fs::WorldFiles files(storage, diagnostics);
    const rots::storage_ports::StoreResult<WorldCatalog> result = rots::world_catalog::WorldCompiler::compile(files, diagnostics);
    ASSERT_TRUE(result);
    const WorldCatalog& catalog = *result.value();
    const WorldCatalog::Tables& tables = catalog.tables();
    ASSERT_EQ(top_of_world, static_cast<int>(tables.rooms.size()));
    ASSERT_EQ(top_of_zone_table + 1, static_cast<int>(tables.zones.size()));
    ASSERT_EQ(top_of_mobt + 1, static_cast<int>(tables.mobiles.size()));
    ASSERT_EQ(top_of_objt + 1, static_cast<int>(tables.objects.size()));
    ASSERT_EQ(top_of_script_table + 1, static_cast<int>(tables.scripts.size()));
    ASSERT_EQ(num_of_programs, static_cast<int>(tables.programs.size()));
    ASSERT_EQ(number_of_shops, static_cast<int>(tables.shops.size()));
    for (int index = 0; index < top_of_world; ++index) {
        const WorldCatalog::Room& room = tables.rooms[index];
        const rots::domain_ids::RoomRnum resolved = catalog.resolve_load_room(room.definition.number);
        EXPECT_TRUE(resolved.value() == real_room(world[index].number));
        compare_room(room, world[index]);
    }

    for (int index = 0; index <= top_of_mobt; ++index) {
        const WorldMobDef& mobile = tables.mobiles[index];
        EXPECT_TRUE(mobile.number.value() == mob_index[index].virt);
        EXPECT_TRUE(catalog.mobile_index(mobile.number) == real_mobile(mob_index[index].virt));
        compare_mobile(mobile, mob_proto[index]);
    }

    for (int index = 0; index <= top_of_objt; ++index) {
        const WorldObjDef& item = tables.objects[index];
        EXPECT_TRUE(item.number.value() == obj_index[index].virt);
        EXPECT_TRUE(catalog.object_index(item.number) == real_object(obj_index[index].virt));
        compare_object(item, obj_proto[index]);
    }

    for (int index = 0; index <= top_of_zone_table; ++index) {
        compare_zone(tables.zones[index], zone_table[index]);
    }

    for (int index = 0; index <= top_of_script_table; ++index) {
        compare_script(tables.scripts[index], script_table[index]);
    }

    for (int index = 0; index < num_of_programs; ++index) {
        EXPECT_TRUE(tables.programs[index].number == mobile_program_zone[index + 1]);
        EXPECT_TRUE(same_text(tables.programs[index].source, mobile_program[index + 1]));
    }

    for (int index = 0; index < number_of_shops; ++index) {
        compare_shop(tables.shops[index], shop_index[index]);
    }
}

// Runs boot_db's definition passes on the current directory, then compares the result with the
// compiled catalog. The compiler logs to captured when it is not null.
void load_definitions(BootDiagnostics* captured = nullptr)
{
    index_boot(DB_BOOT_SCR);
    index_boot(DB_BOOT_ZON);
    index_boot(DB_BOOT_MDL);
    boot_mudlle();
    // Only this fresh child replaces the runner's dummy table with the boot-sized world.
    delete[] room_data::BASE_WORLD;
    room_data::BASE_WORLD = nullptr;
    index_boot(DB_BOOT_WLD);
    renum_world();
    index_boot(DB_BOOT_MOB);
    index_boot(DB_BOOT_OBJ);
    apply_object_skins();
    renum_zone_table();
    check_script_table();
    index_boot(DB_BOOT_SHP);
    BootDiagnostics local;
    if (captured == nullptr) {
        captured = &local;
    }

    compare_catalog(*captured);
}

// Applies edit to the first record of the family's only indexed file and stages the save.
template <class Definition, class Edit>
void stage_edit(rots::storage_fs::WorldFiles& files,
    rots::storage_ports::TransactionGuard& transaction, WorldFormat family, Edit edit)
{
    const rots::storage_ports::StoreResult<std::vector<rots::storage_ports::WorldDefinitionStore::DocumentKey>> keys = files.index(family);
    ASSERT_TRUE(keys);
    ASSERT_EQ(1u, keys.value()->size());
    const rots::storage_ports::WorldDefinitionStore::DocumentKey& key = keys.value()->front();
    const rots::storage_ports::StoreResult<WorldDocument> loaded = files.load(key);
    ASSERT_TRUE(loaded);
    WorldDocument document = *loaded.value();
    auto* file = std::get_if<WorldFileDocument<Definition>>(&document);
    ASSERT_NE(nullptr, file);
    ASSERT_FALSE(file->records.empty());
    edit(file->records.front().record);
    ASSERT_TRUE(files.save(transaction, key, document));
}

// Commits one edit in every family, then boots the result with the legacy loaders. A codec can
// read back its own mistaken spelling, which those loaders would misread.
void check_edited_world()
{
    ScratchWorld scratch;
    ASSERT_NO_FATAL_FAILURE(scratch.prepare());
    std::error_code error;
    const filesystem::path root = filesystem::current_path(error);
    ASSERT_FALSE(error);
    BootDiagnostics diagnostics;
    rots::storage_fs::AtomicFileStore storage(root, diagnostics);
    rots::storage_fs::WorldFiles files(storage, diagnostics);
    const rots::storage_ports::StoreResult<std::unique_ptr<rots::storage_ports::TransactionGuard>> batch = storage.begin_write();
    ASSERT_TRUE(batch);
    rots::storage_ports::TransactionGuard& transaction = **batch.value();
    ASSERT_NO_FATAL_FAILURE(stage_edit<WorldRoomDef>(files, transaction, WorldFormat::ROOMS,
        [](auto& room) -> void { room.name = "Dock"; }));
    ASSERT_NO_FATAL_FAILURE(stage_edit<WorldMobDef>(files, transaction, WorldFormat::MOBILES,
        [](auto& mobile) -> void { mobile.level = 15; }));
    ASSERT_NO_FATAL_FAILURE(stage_edit<WorldObjDef>(files, transaction, WorldFormat::OBJECTS,
        [](auto& item) -> void { item.cost = 258; }));
    ASSERT_NO_FATAL_FAILURE(stage_edit<WorldZoneDef>(files, transaction, WorldFormat::ZONES,
        [](auto& zone) -> void { zone.lifespan = 21; }));
    ASSERT_NO_FATAL_FAILURE(stage_edit<WorldShopDef>(files, transaction, WorldFormat::SHOPS,
        [](auto& shop) -> void { shop.sell = 75; }));
    ASSERT_NO_FATAL_FAILURE(stage_edit<WorldScriptDef>(files, transaction, WorldFormat::SCRIPTS,
        [](auto& script) -> void { script.name = "check"; }));
    ASSERT_NO_FATAL_FAILURE(stage_edit<WorldMudlleDef>(files, transaction, WorldFormat::MUDLLE,
        [](auto& program) -> void { program.source = "@abc Mabc\n"; }));
    ASSERT_TRUE(transaction.commit());
    ASSERT_NO_FATAL_FAILURE(load_definitions());
    ASSERT_EQ(2, top_of_world);
    EXPECT_STREQ("Dock", world[0].name);
    EXPECT_EQ(15, mob_proto[0].player.level);
    EXPECT_EQ(258, obj_proto[0].obj_flags.cost);
    EXPECT_EQ(21, zone_table[0].lifespan);
    EXPECT_EQ(75, shop_index[0].profit_sell);
    EXPECT_STREQ("check", script_table[0].name);
    EXPECT_STREQ("0000", mobile_program[1]);
}

TEST_F(WorldBootDeathTest, LoadsOneCommittedEditInEveryFamilyThroughBothReaders)
{
    rots_tests::expect_world_fixture(check_edited_world);
}

// Boots the fixture world unchanged and checks a few records of each family.
void check_public_world()
{
    ScratchWorld scratch;
    ASSERT_NO_FATAL_FAILURE(scratch.prepare());
    load_definitions();
    ASSERT_EQ(2, top_of_world);
    EXPECT_EQ(EXTENSION_ROOM_HEAD, world[2].number);
    EXPECT_STREQ("The quay cafe", world[0].name);
    EXPECT_STREQ("A caf\xe9 overlooks the quay.  \r\n\rTwo chairs face the water.\n\r",
        world[0].description);
    EXPECT_STREQ("Storeroom", world[1].name);
    ASSERT_EQ(0, top_of_script_table);
    EXPECT_STREQ("quay stub", script_table[0].name);
    EXPECT_EQ(nullptr, script_table[0].script);
    ASSERT_EQ(0, top_of_zone_table);
    ASSERT_EQ(3, zone_table[0].cmdno);
    EXPECT_EQ(0, zone_table[0].cmd[2].arg1);
    EXPECT_EQ(0, zone_table[0].cmd[2].arg2);
    ASSERT_EQ(1, num_of_programs);
    EXPECT_STREQ("", mobile_program[1]);
    ASSERT_EQ(0, top_of_mobt);
    EXPECT_EQ(1105, mob_index[0].virt);
    EXPECT_EQ(nullptr, mob_proto[0].specials.mob_options);
    ASSERT_EQ(0, top_of_objt);
    EXPECT_EQ(1106, obj_index[0].virt);
    EXPECT_EQ(18, obj_proto[0].obj_flags.type_flag);
    ASSERT_EQ(1, number_of_shops);
}

TEST_F(WorldBootDeathTest, LoadsEveryPublicFixtureFamily)
{
    rots_tests::expect_world_fixture(check_public_world);
}

// Checks how the loaders resolve add_references' records, and that the compiler reports the same
// problems in the same order.
void check_references()
{
    ScratchWorld scratch;
    ASSERT_NO_FATAL_FAILURE(scratch.prepare());
    ASSERT_NO_FATAL_FAILURE(add_references());
    BootDiagnostics compiled;
    testing::internal::CaptureStderr();
    load_definitions(&compiled);
    const std::string log = testing::internal::GetCapturedStderr();
    EXPECT_NE(std::string::npos, log.find("Room 1999 does not exist"));
    EXPECT_NE(std::string::npos, log.find("object #1108: base obj 1107 is a skin"));
    const char* diagnostics[] = {
        "ZONE ERROR: zone #11, command 4 (P): room vnum 1999 not found",
        "ZONE ERROR: zone #11, command 5 (M): mobile vnum 1998 not found - command disabled",
        "ZONE ERROR: zone #11, command 5 (M): room vnum 1999 not found",
        "ZONE ERROR: zone #11, command 7 (K): object vnum 1997 not found",
        "ZONE ERROR: zone #11, command 9 (O): room vnum 65535 not found - command disabled",
        "SCRIPT ERROR: script #1100, line 8 (change exit to): direction 6 is not 0-5",
        "SCRIPT ERROR: script #1100, line 8 (change exit to): room vnum 1 not found",
        "SCRIPT ERROR: script #1100, line 8 (change exit to): room vnum 1999 not found",
        "SCRIPT ERROR: script #1100, line 9 (send to room): room vnum 1998 not found"
    };
    auto diagnostic = std::find(compiled.messages.begin(), compiled.messages.end(),
        "Room 1999 does not exist in database");
    ASSERT_NE(compiled.messages.end(), diagnostic);
    std::size_t cursor = 0;
    for (const char* message : diagnostics) {
        diagnostic = std::find(diagnostic, compiled.messages.end(), message);
        ASSERT_NE(compiled.messages.end(), diagnostic) << message;
        ++diagnostic;
        const std::size_t found = log.find(message, cursor);
        ASSERT_NE(std::string::npos, found) << message;
        cursor = found + std::strlen(message);
        EXPECT_EQ('\n', log[cursor]);
    }
    // The mob loaded on line 7 exists, 102 on line 10 is ch1.room, and line 11 names no vnum.
    for (const char* sound_line : { "script #1100, line 7", "script #1100, line 10", "script #1100, line 11" }) {
        EXPECT_EQ(std::string::npos, log.find(sound_line)) << sound_line;
        for (const std::string& message : compiled.messages) {
            EXPECT_EQ(std::string::npos, message.find(sound_line)) << message;
        }
    }
    ASSERT_EQ(2, num_of_programs);
    EXPECT_STREQ("0000000001099999099999\140a b\140", mobile_program[1]);
    EXPECT_STREQ("Mark not found:Mbad!\n\r", mobile_program[2]);
    EXPECT_EQ(2, real_program(1102));
    EXPECT_EQ(0, real_program(7777));
    ASSERT_EQ(2, top_of_world);
    EXPECT_EQ(0, world[0].zone);
    EXPECT_EQ(7, world[0].level);
    ASSERT_NE(nullptr, world[0].dir_option[0]);
    EXPECT_EQ(1, world[0].dir_option[0]->to_room);
    EXPECT_EQ(3, world[0].dir_option[0]->exit_width);
    ASSERT_NE(nullptr, world[0].dir_option[1]);
    EXPECT_EQ(-1, world[0].dir_option[1]->to_room);
    ASSERT_NE(nullptr, world[0].ex_description);
    EXPECT_STREQ("last", world[0].ex_description->keyword);
    ASSERT_NE(nullptr, world[0].affected);
    EXPECT_EQ(11 | PERMAFFECT, world[0].affected->bitvector);
    ASSERT_NE(nullptr, world[0].affected->next);
    EXPECT_EQ(4 | PERMAFFECT, world[0].affected->next->bitvector);
    ASSERT_EQ(1, top_of_mobt);
    EXPECT_EQ(1107, mob_index[1].virt);
    const char_data& vendor = mob_proto[1];
    EXPECT_STREQ("the vendor", vendor.player.short_descr);
    EXPECT_STREQ("echo", vendor.player.death_cry2);
    EXPECT_EQ(88, vendor.player.corpse_num);
    EXPECT_EQ(10, vendor.specials2.act);
    EXPECT_EQ(4, vendor.specials.affected_by);
    EXPECT_EQ(-5, vendor.specials2.alignment);
    EXPECT_EQ(6, vendor.player.level);
    EXPECT_EQ(8, vendor.points.parry);
    EXPECT_EQ(11, vendor.constabilities.hit);
    EXPECT_EQ(1200, vendor.specials.ENERGY);
    EXPECT_EQ(1100, vendor.specials.script_number);
    EXPECT_EQ(17, vendor.specials2.will_teach);
    EXPECT_EQ(LANG_HUMAN, vendor.player.language);
    EXPECT_EQ(2, vendor.specials.store_prog_number);
    EXPECT_STREQ("store=1\n\rprice 1 2x3", vendor.specials.mob_options);
    ASSERT_EQ(2, top_of_objt);
    EXPECT_STREQ("the base", obj_proto[0].short_description);
    EXPECT_STREQ("A base", obj_proto[0].description);
    ASSERT_NE(nullptr, obj_proto[0].ex_description);
    EXPECT_STREQ("last", obj_proto[0].ex_description->keyword);
    EXPECT_STREQ("skin", obj_proto[1].name);
    EXPECT_EQ(55, obj_proto[1].obj_flags.cost);
    EXPECT_EQ(4, obj_proto[1].obj_flags.material);
    EXPECT_EQ(-7, obj_proto[1].obj_flags.version);
    EXPECT_EQ(-2, obj_proto[1].affected[0].modifier);
    EXPECT_EQ(0, obj_proto[2].obj_flags.skin_base);
    EXPECT_EQ(0, obj_proto[2].obj_flags.skin_own);
    const zone_data& zone = zone_table[0];
    ASSERT_EQ(10, zone.cmdno);
    EXPECT_EQ(2, zone.cmds_disabled);
    EXPECT_EQ('P', zone.cmd[3].command);
    EXPECT_EQ(3, zone.cmd[3].bad_arg);
    EXPECT_EQ(1, zone.cmd[3].arg2);
    EXPECT_EQ('*', zone.cmd[4].command);
    EXPECT_EQ(1, zone.cmd[4].bad_arg);
    EXPECT_EQ(-1, zone.cmd[5].arg3);
    EXPECT_EQ(0, zone.cmd[6].arg1);
    EXPECT_EQ(1, zone.cmd[6].arg2);
    EXPECT_EQ(2, zone.cmd[6].bad_arg);
    EXPECT_EQ(1105, zone.cmd[7].arg3);
    EXPECT_EQ('*', zone.cmd[8].command);
    EXPECT_EQ(1, zone.cmd[9].arg1);
    const script_data* first = script_table[0].script;
    ASSERT_NE(nullptr, first);
    ASSERT_NE(nullptr, first->next);
    EXPECT_EQ(first, first->next->prev);
    EXPECT_STREQ("load", first->text);
    EXPECT_EQ(1999, first->next->param[2]);
    ASSERT_EQ(1, number_of_shops);
    ASSERT_EQ(1105, mob_index[0].virt);
    assign_the_shopkeepers();
    EXPECT_NE(nullptr, mob_index[0].func);
    ASSERT_NE(nullptr, world[1].contents);
    EXPECT_EQ(1, world[1].contents->item_number);
}

TEST_F(WorldBootDeathTest, ResolvesNamedFilesProgramsExitsSkinsResetsScriptsAndStock)
{
    rots_tests::expect_world_fixture(check_references);
}

// Shows what the legacy readers do with short reset rows and with a blank line before the room
// numbers.
void check_record_boundaries()
{
    ScratchWorld scratch;
    ASSERT_NO_FATAL_FAILURE(scratch.prepare());
    write_bytes("world/zon/index", "11.zon\n$ignored\nmissing.zon\n");
    // Each short row swallows the row after it, so the last row before S is complete.
    write_bytes("world/zon/11.zon",
        "#11 Dock~\n~\n~\n0\nx 0 0 0\n1199\n10\n2\n"
        "M 0 1105 1101 1\nE 0 1106 0 0 0 0 1 1\n"
        "M 0 1105 1101 -\nE 0 1106 0 0 0 0 1 1\n"
        "* - old keeper\n* 999999999999999999999999 closed\n= 1 new section\nS\n");
    index_boot(DB_BOOT_ZON);
    ASSERT_EQ(0, top_of_zone_table);
    const zone_data& zone = zone_table[0];
    ASSERT_EQ(5, zone.cmdno);
    EXPECT_EQ('M', zone.cmd[0].command);
    EXPECT_EQ('M', zone.cmd[1].command);
    EXPECT_EQ('*', zone.cmd[2].command);
    EXPECT_EQ(0, zone.cmd[2].if_flag);
    EXPECT_EQ('*', zone.cmd[3].command);
    EXPECT_EQ(65535, zone.cmd[3].if_flag);
    EXPECT_EQ('=', zone.cmd[4].command);
    write_bytes("world/wld/11.wld", "#1101\nDock~\n~\n\n11 8 2 3\nS\n#99999\n$~\n");
    delete[] room_data::BASE_WORLD;
    room_data::BASE_WORLD = nullptr;
    index_boot(DB_BOOT_WLD);
    ASSERT_EQ(1, top_of_world);
    EXPECT_EQ(0, world[0].room_flags);
    EXPECT_EQ(0, world[0].sector_type);
    EXPECT_EQ(0, world[0].level);
}

TEST_F(WorldBootDeathTest, LegacyReadersConsumeTheNextResetAndIgnoreNumbersAfterABlankLine)
{
    rots_tests::expect_world_fixture(check_record_boundaries);
}

// Boots layouts the codec accepts: commented reset rows and a CR before the room numbers.
void check_safe_layouts()
{
    ScratchWorld scratch;
    ASSERT_NO_FATAL_FAILURE(scratch.prepare());
    write_bytes("world/zon/index", "11.zon\n$ignored\nmissing.zon\n");
    write_bytes("world/zon/11.zon",
        "#11 Dock~\n~\n~\n0\nx 0 0 0\n1199\n10\n2\n"
        "* - old keeper\n* 999999999999999999999999 closed\n= 1 new section\n"
        "M 0 1105 1101 1 note\nS\n");
    write_bytes("world/wld/11.wld",
        "#1101\nDock~\n~\n\r11 8 2 3\nS\n#1102\nB~\n~\n11 0 0 0\nS\n#99999\n$~\n");
    ASSERT_NO_FATAL_FAILURE(load_definitions());
    EXPECT_EQ(8, world[0].room_flags);
    EXPECT_EQ(3, world[0].level);
    ASSERT_EQ(4, zone_table[0].cmdno);
    EXPECT_EQ('M', zone_table[0].cmd[3].command);
}

TEST_F(WorldBootDeathTest, ReadsCommentedResetsAndCarriageReturnsLikeTheLegacyReaders)
{
    rots_tests::expect_world_fixture(check_safe_layouts);
}

// Boots the program family with index.new, then with index.min, which takes priority.
void check_alternate_indexes()
{
    ScratchWorld scratch;
    ASSERT_NO_FATAL_FAILURE(scratch.prepare());
    write_bytes("world/mdl/index.min", "tiny.mdl\n$\n");
    write_bytes("world/mdl/index.new", "new.mdl\n$\n");
    write_bytes("world/mdl/tiny.mdl", "#2\n#99999\n");
    write_bytes("world/mdl/new.mdl", "#3\n#99999\n");
    new_mud = 1;
    index_boot(DB_BOOT_MDL);
    EXPECT_EQ(3, mobile_program_zone[1]);
    mini_mud = 1;
    index_boot(DB_BOOT_MDL);
    EXPECT_EQ(2, mobile_program_zone[1]);
}

TEST_F(WorldBootDeathTest, PrefersMiniOverNewOverStandardIndex)
{
    rots_tests::expect_world_fixture(check_alternate_indexes);
}

TEST_F(WorldBootDeathTest, MissingAlternateIndexReportsItsPathAndExitsWithFailure)
{
    const char* const message = "Error opening index file 'world/wld/index.new'";
    EXPECT_EXIT({
        std::error_code error;
        const filesystem::path fixture_root = rots_tests::world_fixture("..");
        filesystem::current_path(fixture_root, error);
        if (error) {
            std::_Exit(2);
        }

        new_mud = 1;
        index_boot(DB_BOOT_WLD); }, testing::ExitedWithCode(1), message);
}

TEST_F(WorldBootDeathTest, OutOfZoneRoomReportsItsNumberDespiteSuccessExit)
{
    EXPECT_EXIT({
        zone_data zone {};
        zone.top = 1199;
        zone_table = &zone;
        top_of_zone_table = 0;
        std::FILE* file = std::tmpfile();
        if (!file) {
            std::_Exit(2);
        }
        std::fputs("#1200\nDock~\nText~\n11 0 0 0\nS\n#99999\n$~\n", file);
        std::rewind(file);
        ::load_rooms(file); }, testing::ExitedWithCode(0), "Room 1200 is outside of any zone");
}

// Use the real editor entry points and compare all bytes, including LF/CR order.
void check_writers()
{
    ScratchWorld scratch;
    ASSERT_NO_FATAL_FAILURE(scratch.prepare());
    ASSERT_NO_FATAL_FAILURE(add_references());
    load_definitions();
    std::unique_ptr<FILE, decltype(&std::fclose)> output(
        std::fopen("records", "wb"), &std::fclose);
    ASSERT_NE(nullptr, output);
    write_room(output.get(), &world[1], 1102);
    write_object(output.get(), &obj_proto[1], 1107);
    write_proto(output.get(), &mob_proto[1], 1107);

    char_data editor { };
    struct shape_zone zone { };
    editor.temp = &zone;
    zone.zone_number = 11;
    zone.zone_name = zone_table[0].name;
    zone.root_owner = zone_table[0].owners;
    zone.symbol = '?';
    zone.top = 1199;
    zone_tree section { };
    char title[] = "2 rooms | more";
    section.comm.command = '=';
    section.comment = title;
    zone.root = &section;
    zone_tree disabled { };
    char note[] = "  0 old keeper";
    disabled.comm.command = '*';
    disabled.comment = note;
    section.next = &disabled;
    write_zone(output.get(), &editor);

    struct shape_script script { };
    editor.temp = &script;
    char name[] = "$Quay#~";
    script.name = name;
    script.number = 1100;
    script.root = script_table[0].script;
    write_script(output.get(), &editor);
    ASSERT_EQ(0, std::fclose(output.release()));
    EXPECT_STREQ("Quay+-", name);
    EXPECT_EQ(
        "#1102  \n\rStore~\n\r~\n\r0 0 0 0\n\rS\n\r"
        "#1107\n\rskin~\n\ra skin~\n\rSkin~\n\r~\n\r5 8 1\n\r1 2 3 4 5\n\r6 55 -1\n\r"
        "2 3 4 1100 -7 1106 1\n\rA 4 -2\n\r"
        "#1107\nvendor~\nthe vendor~\nLong~\nFull~\n10 4 -5 N\ncry~\necho~\n"
        "6 7 8 9 10 11 12 13\n14 15 17\n8 7 1 2 3\n70 90 2 87 88 89\n"
        "1 3 4 5 \n-6 7 8 9 10 11 12\n122 13 14 15 1100 16 17\nstore=1\n\rprice 1 2x3~\n"
        "#11 Quayside~\n~\n~\n41 27 0\n? 0 0 0 \n1199 \n0 \n0\n"
        "= 2 rooms | more\n*  0 old keeper\nS\n"
        "#1100 Quay+-~\n~\n39 7 1105 1 2 3 4 5\n load~\n50 8 1 6 1999 0 0 0\n broken~\n"
        "32 9 1998 0 0 0 0 0\n hello~\n40 10 102 0 0 0 0 0\n go~\n81 11 1997 0 0 0 0 0\n cue~\n"
        "999 0 0 0 0 0 0\n",
        read_bytes("records"));

    struct shape_mudlle program { };
    editor.temp = &program;
    program.prog_num = 1101;
    char source[] = "#start~\n";
    program.txt = source;
    std::snprintf(program.f_from, sizeof(program.f_from), "%s", "program.mdl");
    std::snprintf(program.f_old, sizeof(program.f_old), "%s", "backup.mdl");
    const std::string before = "#1101 old\nabc\n#1102 next\nxyz\n#99999\n";
    write_bytes("program.mdl", before);
    EXPECT_EQ(-1, save_mudlle(&editor));
    EXPECT_EQ(before, read_bytes("program.mdl"));
    std::error_code error;
    EXPECT_FALSE(filesystem::exists("backup.mdl", error));
    ASSERT_FALSE(error);
    program.permission = 1;
    EXPECT_EQ(1101, save_mudlle(&editor));
    EXPECT_EQ(before, read_bytes("backup.mdl"));
    EXPECT_EQ("#1101\n+start-\n#1102 next\nxyz\n#99999\n", read_bytes("program.mdl"));
}

TEST_F(WorldBootDeathTest, WritesExactEditorBytesAndBacksUpAnAuthorizedProgram)
{
    rots_tests::expect_world_fixture(check_writers);
}

// Checks that lookup finds what a binary search over entries 0 to last finds, for the number of
// each of the first count entries. The table keeps file order, so duplicate or misplaced
// numbers can be missing or resolve to another entry.
template <class Lookup, class Number>
void verify_lookups(int count, int last, Lookup lookup, Number number)
{
    int missing = 0;
    int aliases = 0;
    for (int index = 0; index < count; ++index) {
        const int key = number(index);
        const int resolved = lookup(key);
        int lower = 0;
        int upper = last;
        while (lower < upper) {
            const int middle = (lower + upper) / 2;
            if (number(middle) == key) {
                lower = middle;
                upper = middle;
            } else if (number(middle) < key) {
                lower = middle + 1;
            } else {
                upper = middle - 1;
            }
        }

        const int candidate = (lower + upper) / 2;
        if (number(candidate) == key) {
            ASSERT_EQ(candidate, resolved);
        } else {
            ASSERT_EQ(-1, resolved);
        }

        if (resolved < 0) {
            ++missing;
        } else if (resolved != index) {
            ++aliases;
        }
    }
    std::fprintf(stderr, "Lookup counts %d %d %d\n", count, missing, aliases);
}

// Boots a shop whose last closing hour is missing.
void check_short_hours()
{
    ScratchWorld scratch;
    ASSERT_NO_FATAL_FAILURE(scratch.prepare());
    std::string shop = read_bytes("world/shp/11.shp");
    const std::size_t last = shop.find("13 18");
    ASSERT_NE(shop.npos, last);
    shop.erase(last + 2, 3);
    write_bytes("world/shp/11.shp", shop);
    load_definitions();
    ASSERT_EQ(1, number_of_shops);
    assign_the_shopkeepers();
    EXPECT_NE(nullptr, mob_index[0].func);
}

TEST_F(WorldBootDeathTest, BindsTheKeeperWhenTheFinalClosingHourIsAbsent)
{
    rots_tests::expect_world_fixture(check_short_hours);
}

// Boots a mobile flagged as a special procedure with program 1101.
void check_special()
{
    ScratchWorld scratch;
    ASSERT_NO_FATAL_FAILURE(scratch.prepare());
    std::string mobile = read_bytes("world/mob/11.mob");
    const std::size_t flags = mobile.find("2\n0 0 M");
    ASSERT_NE(std::string::npos, flags);
    mobile.replace(flags, 1, "1");
    const std::size_t program = mobile.find("150 70 0");
    ASSERT_NE(std::string::npos, program);
    mobile.replace(program, 8, "150 70 1101");
    write_bytes("world/mob/11.mob", mobile);
    load_definitions();
    ASSERT_EQ(0, top_of_mobt);
    EXPECT_EQ(1101, mob_proto[0].specials.store_prog_number);
    EXPECT_EQ(nullptr, mob_proto[0].player.death_cry);
}

TEST_F(WorldBootDeathTest, SpecialProceduresKeepTheirProgramNumber)
{
    rots_tests::expect_world_fixture(check_special);
}

// Loads an object whose last line is not a section or an end marker.
void load_broken_object()
{
    std::FILE* file = std::tmpfile();
    ASSERT_NE(nullptr, file);
    std::fputs(
        "#1106\nkey~\na key~\nKey~\n~\n18 8 1\n1 2 3 4 5\n1 2 3\n1 2 3 4\nbroken\n", file);
    std::rewind(file);
    obj_data objects[2] { };
    index_data indices[2] { };
    obj_proto = objects;
    obj_index = indices;
    load_objects(file);
    std::fclose(file);
}

TEST_F(WorldBootDeathTest, InvalidObjectTailReportsItsRecordAndExitsWithFailure)
{
    EXPECT_EXIT(load_broken_object(), testing::ExitedWithCode(1),
        "Format error in obj file at or near obj #1106");
}

// Boots rooms at and just past a zone's top, each authored with the other zone's number.
void check_boundaries()
{
    ScratchWorld scratch;
    ASSERT_NO_FATAL_FAILURE(scratch.prepare());
    write_bytes("world/zon/index", "11.zon\n12.zon\n$\n");
    write_bytes("world/zon/12.zon", "#12 Edge~\n~\n~\n0\n? 0 0 0\n1299\n20\n1\nS\n");
    write_bytes("world/wld/11.wld",
        "#1199\nA~\n~\n12 0 0 0\nS\n#1200\nB~\n~\n11 0 0 0\nS\n#99999\n$~\n");
    load_definitions();
    ASSERT_EQ(1, top_of_zone_table);
    ASSERT_EQ(2, top_of_world);
    EXPECT_EQ(0, world[0].zone);
    EXPECT_EQ(1, world[1].zone);
}

TEST_F(WorldBootDeathTest, AssignsZonesByInclusiveTopInsteadOfAuthoredZone)
{
    rots_tests::expect_world_fixture(check_boundaries);
}

// Boots a room with two north exits and an effect whose fields exceed 16 bits.
void check_duplicate_exit()
{
    ScratchWorld scratch;
    ASSERT_NO_FATAL_FAILURE(scratch.prepare());
    write_bytes("world/wld/11.wld",
        "#1101\nDock~\n~\n0 0 0 0\nD0\nOld~\n~\n1 -1 1102 3\nD0\nFinal~\n~\n2 -1 1101 4\n"
        "F\n65537 65538 65539 11\nS\n#1102\nB~\n~\n0 0 0 0\nS\n#99999\n$~\n");
    load_definitions();
    ASSERT_NE(nullptr, world[0].dir_option[0]);
    EXPECT_STREQ("Final", world[0].dir_option[0]->general_description);
    ASSERT_NE(nullptr, world[0].affected);
    EXPECT_EQ(1, world[0].affected->type);
    EXPECT_EQ(2, world[0].affected->location);
    EXPECT_EQ(3, world[0].affected->modifier);
}

TEST_F(WorldBootDeathTest, KeepsTheLastExitAndNarrowsAllThreeEffectFields)
{
    rots_tests::expect_world_fixture(check_duplicate_exit);
}

// Boots rooms and objects whose markers are split from their number or joined to text, using only
// the server's loaders because the codec refuses these files.
void check_marker_words()
{
    ScratchWorld scratch;
    ASSERT_NO_FATAL_FAILURE(scratch.prepare());
    write_bytes("world/wld/11.wld",
        "#1101\nDock~\n~\n0 0 0 0\nD 3\nEast~\ndoor~\n1 -1 1102 3\nElost~\nfound~\ntext~\nS\n"
        "#1102\nB~\n~\n0 0 0 0\nD2lost~\nSouth~\ngate~\n0 -1 1101 0\nS#1103\n"
        "C~\n~\n0 0 0 0\nS\n#99999\n$~\n");
    write_bytes("world/obj/11.obj",
        "#1106lost~\nbase~\nThe base~\na base~\n~\n5 8 1\n1 2 3 4 5\n6 7 -1\n2 3 4 0 0\n"
        "Elost~\nfound~\ntext~\nA9 4 -2\n#99999\n");
    index_boot(DB_BOOT_ZON);
    delete[] room_data::BASE_WORLD;
    room_data::BASE_WORLD = nullptr;
    index_boot(DB_BOOT_WLD);
    index_boot(DB_BOOT_OBJ);

    EXPECT_EQ(nullptr, world[0].dir_option[3]);
    ASSERT_NE(nullptr, world[0].dir_option[0]);
    EXPECT_STREQ("3\n\rEast", world[0].dir_option[0]->general_description);
    ASSERT_NE(nullptr, world[0].ex_description);
    EXPECT_STREQ("found", world[0].ex_description->keyword);
    ASSERT_NE(nullptr, world[1].dir_option[2]);
    EXPECT_STREQ("South", world[1].dir_option[2]->general_description);
    EXPECT_STREQ("C", world[2].name);
    EXPECT_EQ(1102, world[2].number);

    ASSERT_EQ(0, top_of_objt);
    EXPECT_EQ(1106, obj_index[0].virt);
    EXPECT_STREQ("base", obj_proto[0].name);
    ASSERT_NE(nullptr, obj_proto[0].ex_description);
    EXPECT_STREQ("found", obj_proto[0].ex_description->keyword);
    EXPECT_EQ(4, obj_proto[0].affected[0].location);
    EXPECT_EQ(-2, obj_proto[0].affected[0].modifier);
}

TEST_F(WorldBootDeathTest, LegacyReadersTakeEachMarkerAsOneWholeWord)
{
    rots_tests::expect_world_fixture(check_marker_words);
}

// Inserts prefix at the start of the file at path. When number is not empty, also pads the first
// marker that ends with it, such as "#1105", with zeros to length bytes.
void widen_first_marker(
    const char* path, std::string_view prefix, std::string_view number = { }, std::size_t length = 0)
{
    std::string bytes = read_bytes(path);
    if (!number.empty()) {
        const std::size_t position = bytes.find(number);
        ASSERT_NE(std::string::npos, position);
        ASSERT_GT(position, 0u);
        bytes.insert(position, length - 1 - number.size(), '0');
    }

    bytes.insert(0, prefix);
    write_bytes(path, bytes);
}

// Boots the longest markers that fit the server's buffers and the leading whitespace each loader
// passes over, then compares the server's tables with the compiled catalog. The mobile file ends
// with the line of tildes that repeated saves leave.
void check_accepted_markers()
{
    ScratchWorld scratch;
    ASSERT_NO_FATAL_FAILURE(scratch.prepare());
    ASSERT_NO_FATAL_FAILURE(widen_first_marker("world/mob/11.mob", " \r\n", "1105", 9));
    ASSERT_NO_FATAL_FAILURE(widen_first_marker("world/mob/11.mob", "", "99999", 9));
    ASSERT_NO_FATAL_FAILURE(widen_first_marker("world/obj/11.obj", " \n\t", "1106", 49));
    ASSERT_NO_FATAL_FAILURE(widen_first_marker("world/obj/11.obj", "", "99999", 49));
    ASSERT_NO_FATAL_FAILURE(widen_first_marker("world/zon/11.zon", " \n "));
    ASSERT_NO_FATAL_FAILURE(widen_first_marker("world/shp/11.shp", " \n\n\t"));
    ASSERT_NO_FATAL_FAILURE(widen_first_marker("world/mdl/11.mdl", "\r\t"));
    const std::string mobiles = read_bytes("world/mob/11.mob");
    write_bytes("world/mob/11.mob", mobiles + "$" + std::string(997, '~'));
    const std::string exit_marker = "D" + std::string(47, '0') + "3";
    write_bytes("world/wld/11.wld",
        "#1101\nDock~\n~\n0 0 0 0\n" + exit_marker
            + "\nEast~\n~\n0 -1 1102 3\nS\n#1102\nB~\n~\n0 0 0 0\nS\n#99999\n$~\n");
    load_definitions();

    ASSERT_NE(nullptr, world[0].dir_option[3]);
    EXPECT_STREQ("East", world[0].dir_option[3]->general_description);
    ASSERT_EQ(0, top_of_mobt);
    EXPECT_EQ(1105, mob_index[0].virt);
    ASSERT_EQ(0, top_of_objt);
    EXPECT_EQ(1106, obj_index[0].virt);
    ASSERT_EQ(0, top_of_zone_table);
    EXPECT_EQ(11, zone_table[0].number);
    EXPECT_EQ(1, number_of_shops);
    ASSERT_EQ(1, num_of_programs);
    EXPECT_EQ(1101, mobile_program_zone[1]);
}

TEST_F(WorldBootDeathTest, ReadsTheLongestMarkersAndLeadingWhitespaceLikeTheServer)
{
    rots_tests::expect_world_fixture(check_accepted_markers);
}

// Boots a room file that starts with a space, using only the server's loader because the codec
// refuses it.
void check_room_after_space()
{
    ScratchWorld scratch;
    ASSERT_NO_FATAL_FAILURE(scratch.prepare());
    write_bytes("world/wld/11.wld",
        " #1101\nDock~\n~\n0 0 0 0\nS\n#1102\nB~\n~\n0 0 0 0\nS\n#99999\n$~\n");
    index_boot(DB_BOOT_ZON);
    delete[] room_data::BASE_WORLD;
    room_data::BASE_WORLD = nullptr;
    index_boot(DB_BOOT_WLD);

    ASSERT_EQ(2, top_of_world);
    EXPECT_EQ(0, world[0].number);
    EXPECT_STREQ(" #1101\n\rDock", world[0].name);
    EXPECT_EQ(1102, world[1].number);
}

TEST_F(WorldBootDeathTest, RoomLoaderMissesANumberAfterLeadingWhitespace)
{
    rots_tests::expect_world_fixture(check_room_after_space);
}

// Loads a shop file that starts with a space. The server skips the shop's marker, reads the rest of
// the file as text and leaves through fread_string's exit(0).
void load_shop_after_space()
{
    const filesystem::path path = rots_tests::world_fixture("shp/11.shp");
    const std::string bytes = " " + read_bytes(path.string().c_str());
    std::FILE* file = std::tmpfile();
    if (!file) {
        std::_Exit(2);
    }

    std::fputs(bytes.c_str(), file);
    std::rewind(file);
    boot_the_shops(file, "11.shp");
    std::_Exit(2);
}

TEST_F(WorldBootDeathTest, ShopLoaderMissesAShopAfterALeadingSpace)
{
    EXPECT_EXIT(load_shop_after_space(), testing::ExitedWithCode(0),
        "format error at or near beginning of shop file");
}

TEST_F(WorldBootDeathTest, ReturningToAPreviousZoneReportsBothNumbers)
{
    EXPECT_EXIT({
        zone_data zones[2] {};
        zones[0].number = 11;
        zones[0].top = 1199;
        zones[1].top = 1299;
        zone_table = zones;
        top_of_zone_table = 1;
        std::FILE* file = std::tmpfile();
        if (!file) {
            std::_Exit(2);
        }
        std::fputs("#1200\nB~\n~\n12 0 0 0\nS\n#1199\nA~\n~\n11 0 0 0\nS\n#99999\n$~\n", file);
        std::rewind(file);
        load_rooms(file); }, testing::ExitedWithCode(0), "Room nr 1199 is below zone top 11");
}

// Boots rooms numbered 1102, 1101, 1101, in that file order.
void check_unordered()
{
    ScratchWorld scratch;
    ASSERT_NO_FATAL_FAILURE(scratch.prepare());
    write_bytes("world/wld/11.wld",
        "#1102\nA~\n~\n0 0 0 0\nS\n#1101\nB~\n~\n0 0 0 0\nS\n"
        "#1101\nC~\n~\n0 0 0 0\nS\n#99999\n$~\n");
    load_definitions();
    EXPECT_EQ(3, top_of_world);
    EXPECT_EQ(1102, world[0].number);
    EXPECT_EQ(-1, real_room(1102));
    EXPECT_EQ(1, real_room(1101));
    EXPECT_EQ(3, real_room(EXTENSION_ROOM_HEAD));
}

TEST_F(WorldBootDeathTest, LookupRetainsSourceOrderEvenWhenARoomIsUnreachable)
{
    rots_tests::expect_world_fixture(check_unordered);
}

// Boots the operator's snapshot and checks every room, mobile and object lookup.
void check_offline_world()
{
    const char* snapshot = std::getenv("ROTS_WORLD_SNAPSHOT");
    ASSERT_NE(nullptr, snapshot);
    std::error_code error;
    filesystem::current_path(snapshot, error);
    ASSERT_FALSE(error);
    // A failing death assertion echoes child stderr. Suppress private filenames even on early exit.
    struct SuppressDiagnostics {
        SuppressDiagnostics() { testing::internal::CaptureStderr(); }
        ~SuppressDiagnostics() { testing::internal::GetCapturedStderr(); }
    } suppressed;
    load_definitions();
    ASSERT_GT(top_of_world, 0);
    ASSERT_GE(top_of_mobt, 0);
    ASSERT_GE(top_of_objt, 0);
    ASSERT_GE(top_of_script_table, 0);
    ASSERT_GE(top_of_zone_table, 0);
    ASSERT_GT(num_of_programs, 0);
    ASSERT_GT(number_of_shops, 0);
    verify_lookups(top_of_world, top_of_world, real_room,
        [](int index) -> int { return world[index].number; });
    verify_lookups(top_of_mobt + 1, top_of_mobt, real_mobile,
        [](int index) -> int { return mob_index[index].virt; });
    verify_lookups(top_of_objt + 1, top_of_objt, real_object,
        [](int index) -> int { return obj_index[index].virt; });
}

TEST_F(WorldBootDeathTest, LoadsTheOperatorSnapshotLikeTheCompiledCatalog)
{
    if (!std::getenv("ROTS_WORLD_SNAPSHOT")) {
        GTEST_SKIP() << "Requires a verified read-only lib root";
    }

    rots_tests::expect_world_fixture(check_offline_world);
}

} // namespace
