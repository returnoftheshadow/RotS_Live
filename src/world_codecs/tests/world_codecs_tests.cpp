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

TEST(WorldCodecs, RejectsCommentsOutsideTheZoneCommandList)
{
    const auto root = filesystem::path(__FILE__).parent_path().parent_path().parent_path().parent_path();
    for (const auto& family : families) {
        const auto path = root / "tests/fixtures/persistence/world" / family.extension / (std::string("11.") + family.extension);
        const auto bytes = read_bytes(path);
        for (const auto* comment : { "* comment\n", "= heading\r\n" }) {
            const auto parsed = parse(family.format, comment + bytes);
            ASSERT_FALSE(parsed) << family.extension;
            EXPECT_EQ(0u, parsed.error()->offset);
        }
    }
    EXPECT_FALSE(parse(WorldFormat::Rooms, "#1\nOne~\n~\n1 0 0\nS\n* stray\n#2\nTwo~\n~\n1 0 0\nS\n#99999\n$~\n"));
}

TEST(WorldCodecs, RequiresRoomNumbersOnTheLineFollowingTheDescription)
{
    const std::string start = "#1\nOne~\n~\n";
    const std::string end = "\nS\n#99999\n$~\n";
    for (const auto* numbers : { "\n1 8 2 3", " \t\r\n1 8 2 3", "1 8\n2 3", "1\n8 2 3" }) {
        EXPECT_FALSE(parse(WorldFormat::Rooms, start + numbers + end));
    }
    EXPECT_TRUE(parse(WorldFormat::Rooms, start + "  1 8 2" + end));
    EXPECT_TRUE(parse(WorldFormat::Rooms, start + "\r1 8 2 3" + end));
}

TEST(WorldCodecs, KeepsRoomNumbersInsideTheLegacyReadBufferEvenAfterAnEdit)
{
    const auto start = "#1\nOne~\n~\n" + std::string(247, ' ');
    const std::string end = "\nS\n#99999\n$~\n";
    const auto parsed = parse(WorldFormat::Rooms, start + "1 8 2 3" + end);
    ASSERT_TRUE(parsed);
    auto document = *parsed.value();
    std::get<RoomFileDocument>(document).records.front().record.level = 30;
    EXPECT_FALSE(serialize(document));
    EXPECT_FALSE(parse(WorldFormat::Rooms, start + "1 8 2 30" + end));
}

TEST(WorldCodecs, RejectsRoomSectionsHiddenByAnOverlongHeaderAndSplitEffectRows)
{
    const std::string header = "#1\nOne~\n~\n1 8 2 3";
    const std::string end = "\nS\n#99999\n$~\n";
    EXPECT_FALSE(parse(WorldFormat::Rooms, header + std::string(247, ' ') + "F" + end));
    EXPECT_TRUE(parse(WorldFormat::Rooms, header + std::string(247, ' ') + end));
    EXPECT_FALSE(parse(WorldFormat::Rooms, header + "\nF\n1 2\n3 4" + end));
    EXPECT_FALSE(parse(WorldFormat::Rooms, header + "\nF\n1 2 3" + std::string(249, ' ') + "4" + end));
    EXPECT_TRUE(parse(WorldFormat::Rooms, header + "\nF\n  1 2 3 4" + end));
}

TEST(WorldCodecs, RejectsResetRowsThatWouldConsumeTheNextCommandOrStop)
{
    const std::string start = "#11 Dock~\n~\n~\n0\nx 0 0 0\n1199\n10\n2\n";
    for (const auto* row : { "M 0 1105 1101 1", "E 0 1 2 3 4 5 6", "P 0 1 2 3 4 5", "O 0 1 2 3 4", "* 0 1 2 3 4" }) {
        EXPECT_FALSE(parse(WorldFormat::Zones, start + row + "\nS\n")) << row;
        EXPECT_FALSE(parse(WorldFormat::Zones, start + row + " \t\r\nE 0 1 2 3 4 5 6 7\nS\n")) << row;
        EXPECT_TRUE(parse(WorldFormat::Zones, start + row + " comment\nS\n")) << row;
    }
}

TEST(WorldCodecs, RejectsSignsThatLetTheSecondResetScanReadPastAComment)
{
    const std::string start = "#11 Dock~\n~\n~\n0\nx 0 0 0\n1199\n10\n2\n";
    for (const auto* row : { "M 0 1105 1101 -", "P 0 1 2 3 4 +", "E 0 - 5 6" }) {
        EXPECT_FALSE(parse(WorldFormat::Zones, start + row + "\nE 0 1 2 3 4 5 6 7\nS\n")) << row;
    }
}

TEST(WorldCodecs, PreservesSignAndLongNumberCommentsWhenEditingALaterReset)
{
    const std::string prefix = "#11 Dock~\n~\n~\n0\nx 0 0 0\n1199\n10\n2\n"
                               "* - old keeper\n* 999999999999999999999999 closed\n= 1 new section\nM 0 ";
    const std::string suffix = " 1101 0 100 100 1 1\nS\n";
    const auto parsed = parse(WorldFormat::Zones, prefix + "1105" + suffix);
    ASSERT_TRUE(parsed);
    auto document = *parsed.value();
    auto& commands = std::get<WorldFileDocument<WorldZoneDef>>(document).records.front().record.commands;
    ASSERT_EQ(4u, commands.size());
    commands.back().args[0] = 1111;
    const auto written = serialize(document);
    ASSERT_TRUE(written);
    EXPECT_EQ(prefix + "1111" + suffix, *written.value());
}

TEST(WorldCodecs, EditsOneWordWithoutInsertingServerCarriageReturnsOnDisk)
{
    verify_edit<WorldRoomDef>(families[0], "Two chairs", "Three chairs", [](auto& room) -> void {
        const auto position = room.description.find("Two chairs");
        ASSERT_NE(room.description.npos, position);
        room.description.replace(position, 3, "Three");
    });
    const std::string start = "#1\nOne~\n";
    const std::string end = "~\n1 8 2 3\nS\n#99999\n$~\n";
    const auto parsed = parse(WorldFormat::Rooms, start + "First\nSecond" + end);
    ASSERT_TRUE(parsed);
    auto document = *parsed.value();
    auto& room = std::get<RoomFileDocument>(document).records.front().record;
    for (const auto* description : { "First\nThird", "First\n\rThird" }) {
        room.description = description;
        const auto written = serialize(document);
        ASSERT_TRUE(written);
        EXPECT_EQ(start + "First\nThird" + end, *written.value());
        const auto reread = parse(WorldFormat::Rooms, *written.value());
        ASSERT_TRUE(reread);
        EXPECT_EQ("First\n\rThird", std::get<RoomFileDocument>(*reread.value()).records.front().record.description);
    }
}

TEST(WorldCodecs, RetainsBlankParagraphsWhenEditingDecodedOrPlainText)
{
    const std::string start = "#1\nOne~\n";
    const std::string end = "~\n1 8 2 3\nS\n#99999\n$~\n";
    for (const std::string separator : { "\n\n", "\r\n\r\n", "\n\t\n\n" }) {
        const auto parsed = parse(WorldFormat::Rooms, start + "First" + separator + "Second" + end);
        ASSERT_TRUE(parsed);
        auto document = *parsed.value();
        auto& description = std::get<RoomFileDocument>(document).records.front().record.description;
        const auto position = description.find("Second");
        ASSERT_NE(description.npos, position);
        description.replace(position, 6, "Third");
        const auto written = serialize(document);
        ASSERT_TRUE(written);
        EXPECT_EQ(start + "First" + separator + "Third" + end, *written.value());
        const auto reread = parse(WorldFormat::Rooms, *written.value());
        ASSERT_TRUE(reread);
        EXPECT_EQ(description, std::get<RoomFileDocument>(*reread.value()).records.front().record.description);
        for (const auto* replacement : { "New\n\nParagraph", "New\n\r\n\rParagraph", "New\n\r\rParagraph" }) {
            description = replacement;
            const auto plain = serialize(document);
            ASSERT_TRUE(plain);
            const auto normalized = parse(WorldFormat::Rooms, *plain.value());
            ASSERT_TRUE(normalized);
            EXPECT_EQ("New\n\r\rParagraph", std::get<RoomFileDocument>(*normalized.value()).records.front().record.description);
        }
    }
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

// Check every file, including unindexed definitions. Keep private paths
// and record bytes out of assertion output.
void check_corpus(const filesystem::path& root, int archive_limit)
{
    int archive_count = 0;
    for (const auto& family : families) {
        std::error_code error;
        const auto folder = filesystem::path(root) / "world" / family.extension;
        filesystem::directory_iterator entry(folder, error);
        std::ifstream index(folder / "index");
        ASSERT_TRUE(index);
        std::set<std::string> indexed;
        std::string token;
        while (index >> token && token.front() != '$') {
            indexed.insert(token);
        }
        ASSERT_TRUE(!token.empty() && token.front() == '$');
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
            if (archive_limit && filesystem::exists(archive, error)) {
                ASSERT_FALSE(filesystem::is_symlink(archive, error));
                ASSERT_TRUE(filesystem::is_regular_file(archive, error));
                ASSERT_TRUE(indexed.count(path.filename().string()) == 0);
                ASSERT_TRUE(bytes == read_bytes(archive));
                ASSERT_FALSE(parsed);
                ++archive_count;
                ASSERT_LE(archive_count, archive_limit);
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

TEST(WorldCodecs, RoundTripsEveryPublicFileWithoutDepartures)
{
    const auto directory = filesystem::path(__FILE__).parent_path();
    ASSERT_TRUE(read_bytes(directory / "roundtrip_departures.txt").empty());
    check_corpus(directory.parent_path().parent_path().parent_path() / "tests/fixtures/persistence", 0);
}

TEST(WorldCodecs, OfflineFiles)
{
    const auto* root = std::getenv("ROTS_WORLD_SNAPSHOT");
    if (!root) {
        GTEST_SKIP() << "Requires a verified read-only lib root";
    }
    check_corpus(root, 4);
}
} // namespace
