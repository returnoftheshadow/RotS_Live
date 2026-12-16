#include "rots/world_codecs/world_codec.h"
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <iterator>
#include <set>
#include <type_traits>

namespace {
using namespace rots::persistence_dto;
using namespace rots::world_codecs;
namespace filesystem = std::filesystem;

// The seven families in the public corpus and optional operator snapshot.
struct Family {
    WorldFormat format; // Codec under test.
    const char* extension; // Index directory and file suffix.
};
constexpr Family families[] = { { WorldFormat::Rooms, "wld" }, { WorldFormat::Mobiles, "mob" },
    { WorldFormat::Objects, "obj" }, { WorldFormat::Zones, "zon" }, { WorldFormat::Shops, "shp" },
    { WorldFormat::Scripts, "scr" }, { WorldFormat::Mudlle, "mdl" } };

std::string read_bytes(const filesystem::path& path)
{
    std::ifstream stream(path, std::ios::binary);
    EXPECT_TRUE(stream);
    return { std::istreambuf_iterator<char>(stream), { } };
}

template <class Definition, class Edit>
void verify_edit(Family family, std::string_view before, std::string_view after, Edit edit)
{
    const auto root = filesystem::path(__FILE__).parent_path().parent_path().parent_path().parent_path();
    const auto path = root / "tests/fixtures/persistence/world" / family.extension / (std::string("11.") + family.extension);
    auto expected = read_bytes(path);
    const auto parsed = parse(family.format, expected);
    ASSERT_TRUE(parsed) << parsed.error()->reason;
    auto document = *parsed.value();
    const auto original = serialize(document);
    ASSERT_TRUE(original);
    EXPECT_EQ(expected, *original.value());
    auto* file = std::get_if<WorldFileDocument<Definition>>(&document);
    ASSERT_NE(nullptr, file);
    ASSERT_FALSE(file->records.empty());
    if constexpr (std::is_same_v<Definition, WorldZoneDef>) {
        ASSERT_GT(file->records.front().record.commands.size(), 2u);
    }
    edit(file->records.front().record);
    const auto start = expected.find(before);
    ASSERT_NE(expected.npos, start);
    expected.replace(start, before.size(), after);
    const auto edited = serialize(document);
    ASSERT_TRUE(edited) << edited.error()->reason;
    EXPECT_EQ(expected, *edited.value());
    EXPECT_NE(expected, file->source);
    const auto reparsed = parse(family.format, *edited.value());
    ASSERT_TRUE(reparsed);
    file->records.front().source.offset++;
    EXPECT_FALSE(serialize(document));
}

TEST(WorldCodecs, ChangesOnlyTheSelectedFieldAcrossAllSevenFiles)
{
    verify_edit<WorldRoomDef>(families[0], "The quay cafe", "The old inn", [](auto& room) -> void { room.name = "The old inn"; });
    verify_edit<WorldMobDef>(families[1], "5 10 0 0", "15 10 0 0", [](auto& mob) -> void { mob.level = 15; });
    verify_edit<WorldObjDef>(families[2], "5 10 -1", "5 258 -1", [](auto& item) -> void { item.cost = 258; });
    verify_edit<WorldZoneDef>(families[3], "M 0 1105", "M 0 1115", [](auto& zone) -> void { zone.commands[2].args[0] = 1115; });
    verify_edit<WorldShopDef>(families[4], "120 80", "120 75", [](auto& shop) -> void { shop.sell = 75; });
    verify_edit<WorldScriptDef>(families[5], "quay stub", "check", [](auto& script) -> void { script.name = "check"; });
    verify_edit<WorldMudlleDef>(families[6], "stub\n#99999", "stub\n@abc Mabc\n#99999", [](auto& program) -> void { program.source = "@abc Mabc\n"; });
}

TEST(WorldCodecs, RejectsTruncatedRecordsAndUnrepresentableEdits)
{
    for (const auto& family : families) {
        EXPECT_FALSE(parse(family.format, "#1\nunfinished\n"));
        EXPECT_FALSE(parse(family.format, std::string(2, '\0')));
    }
    EXPECT_FALSE(parse(WorldFormat::Mudlle, "#1\n" + std::string(8192, 'x') + "\n#99999\n"));
    const auto parsed = parse(WorldFormat::Rooms, "#7\nQuay~\n~\n1 2 3 4\nS\n#99999\n$~\n");
    ASSERT_TRUE(parsed);
    auto document = *parsed.value();
    auto& room = std::get<RoomFileDocument>(document).records.front().record;
    room.name = "misleading~\nheader";
    EXPECT_FALSE(serialize(document));
    room.name = std::string(1, '\0');
    EXPECT_FALSE(serialize(document));
}

TEST(WorldCodecs, RejectsEditsThatWouldStopTheServerBeforeTheLastRecord)
{
    EXPECT_FALSE(parse(WorldFormat::Rooms, "#99999\n"));
    const auto root = filesystem::path(__FILE__).parent_path().parent_path().parent_path().parent_path();
    for (const auto& family : families) {
        const auto path = root / "tests/fixtures/persistence/world" / family.extension / (std::string("11.") + family.extension);
        const auto parsed = parse(family.format, read_bytes(path));
        ASSERT_TRUE(parsed);
        auto document = *parsed.value();
        switch (family.format) {
        case WorldFormat::Rooms:
            std::get<RoomFileDocument>(document).records.front().record.name = "$Quay";
            break;
        case WorldFormat::Scripts:
            std::get<WorldFileDocument<WorldScriptDef>>(document).records.front().record.name = "$stub";
            break;
        case WorldFormat::Mobiles:
            std::get<WorldFileDocument<WorldMobDef>>(document).records.front().record.number = rots::domain_ids::MobVnum { 100000 };
            break;
        case WorldFormat::Objects:
            std::get<WorldFileDocument<WorldObjDef>>(document).records.front().record.number = rots::domain_ids::ObjVnum { 100000 };
            break;
        default:
            continue;
        }
        EXPECT_FALSE(serialize(document)) << family.extension;
    }
}

TEST(WorldCodecs, RefusesIncompleteProgramOperandsAndExcessLabelsOnReplacement)
{
    const auto parsed = parse(WorldFormat::Mudlle, "#1\nstay\n#99999\n");
    ASSERT_TRUE(parsed);
    auto document = *parsed.value();
    auto& body = std::get<WorldFileDocument<WorldMudlleDef>>(document).records.front().record.source;
    for (const auto* truncated : { "MZ\n", "@Z\n", "$01\n" }) {
        body = truncated;
        EXPECT_FALSE(serialize(document));
    }
    body = "\140@M$\140\\ $01\n";
    EXPECT_TRUE(serialize(document));
    for (int count = 0; count < 1000; ++count) {
        body += "@abc\n";
    }
    EXPECT_TRUE(serialize(document));
    body += "@abc\n";
    EXPECT_FALSE(serialize(document));
}

TEST(WorldCodecs, EnforcesEditorLimitsOnlyWhenChangingMobileOptions)
{
    const auto root = filesystem::path(__FILE__).parent_path().parent_path().parent_path().parent_path();
    auto bytes = read_bytes(root / "tests/fixtures/persistence/world/mob/11.mob");
    const auto stop = bytes.find("#99999");
    ASSERT_NE(bytes.npos, stop);
    bytes.insert(stop, "store=1#old~\n");
    const auto loaded = parse(WorldFormat::Mobiles, bytes);
    ASSERT_TRUE(loaded);
    auto document = *loaded.value();
    ASSERT_TRUE(serialize(document));
    auto& mobile = std::get<WorldFileDocument<WorldMobDef>>(document).records.front().record;
    for (const auto* invalid : { "a#b", "a~b", "$gone", " $gone" }) {
        mobile.options = invalid;
        EXPECT_FALSE(serialize(document));
    }
    mobile.options.assign(4001, 'a');
    EXPECT_FALSE(serialize(document));
    mobile.options.resize(4000);
    EXPECT_TRUE(serialize(document));
}

TEST(WorldCodecs, KeepsAnOmittedClosingHourDistinctFromMidnight)
{
    const auto root = filesystem::path(__FILE__).parent_path().parent_path().parent_path().parent_path();
    auto bytes = read_bytes(root / "tests/fixtures/persistence/world/shp/11.shp");
    const auto closing = bytes.find("13 18");
    ASSERT_NE(bytes.npos, closing);
    for (const auto expected : { std::optional<int> { 18 }, std::optional<int> { 0 }, std::optional<int> { } }) {
        bytes.replace(closing + 2, bytes.find('\n', closing) - closing - 2, expected ? " " + std::to_string(*expected) : "");
        const auto loaded = parse(WorldFormat::Shops, bytes);
        ASSERT_TRUE(loaded);
        const auto& records = std::get<WorldFileDocument<WorldShopDef>>(*loaded.value()).records;
        ASSERT_EQ(1u, records.size());
        EXPECT_EQ(expected, records.front().record.second_close);
        const auto encoded = serialize(*loaded.value());
        ASSERT_TRUE(encoded);
        EXPECT_EQ(bytes, *encoded.value());
    }
}

TEST(WorldCodecs, AllowsNoUnapprovedRoundTripDepartures)
{
    const auto directory = filesystem::path(__FILE__).parent_path();
    EXPECT_TRUE(read_bytes(directory / "roundtrip_departures.txt").empty());
}

// The operator first verifies the manifest. Include unindexed records and
// report only counts and fixed categories, never paths or document bytes.
TEST(WorldCodecs, OfflineFiles)
{
    const auto* root = std::getenv("ROTS_WORLD_SNAPSHOT");
    if (!root) {
        GTEST_SKIP() << "Requires a verified read-only lib root";
    }
    int archive_count = 0;
    for (const auto& family : families) {
        std::error_code error;
        const auto folder = filesystem::path(root) / "world" / family.extension;
        filesystem::directory_iterator entry(folder, error);
        std::ifstream index(folder / "index");
        ASSERT_TRUE(index);
        std::set<std::string> indexed;
        std::string token;
        while (index >> token && token != "$") {
            indexed.insert(token);
        }
        ASSERT_TRUE(token == "$");
        int checked = 0;
        int archived = 0;
        for (; !error && entry != filesystem::directory_iterator(); entry.increment(error)) {
            const auto path = entry->path();
            if (path.extension() != std::string(".") + family.extension) {
                continue;
            }
            ASSERT_TRUE(entry->is_regular_file(error));
            ASSERT_FALSE(entry->is_symlink(error));
            const auto bytes = read_bytes(path);
            const auto parsed = parse(family.format, bytes);
            // Only a separately reviewed, byte-identical archive entry may
            // represent a non-definition. Never downgrade an indexed failure.
            const auto archive = filesystem::path(root) / "archive" / family.extension / path.filename();
            if (filesystem::exists(archive, error)) {
                ASSERT_FALSE(filesystem::is_symlink(archive, error));
                ASSERT_TRUE(filesystem::is_regular_file(archive, error));
                ASSERT_TRUE(indexed.count(path.filename().string()) == 0);
                ASSERT_TRUE(bytes == read_bytes(archive));
                ASSERT_FALSE(parsed);
                ASSERT_LE(++archive_count, 4);
                ++archived;
                continue;
            }
            ASSERT_FALSE(error);
            indexed.erase(path.filename().string());
            if (!parsed) {
                ADD_FAILURE() << family.extension << " parse " << parsed.error()->reason;
                continue;
            }
            const auto written = serialize(*parsed.value());
            if (!written || *written.value() != bytes) {
                ADD_FAILURE() << family.extension << " serialization mismatch";
                continue;
            }
            ++checked;
        }
        ASSERT_FALSE(error);
        EXPECT_TRUE(indexed.empty());
        EXPECT_GT(checked, 0);
        std::printf("%s verified %d archived %d\n", family.extension, checked, archived);
    }
}
} // namespace
