#include "rots/world_codecs/world_codec.h"
#include <array>
#include <cstdio>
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

// One world file family: its format and how its files are named.
struct Family {
    WorldFormat format; // Codec under test.
    const char* extension; // Index directory and file suffix.
};

// Every family in the public corpus and the optional operator snapshot.
constexpr Family FAMILIES[] = { { WorldFormat::ROOMS, "wld" }, { WorldFormat::MOBILES, "mob" },
    { WorldFormat::OBJECTS, "obj" }, { WorldFormat::ZONES, "zon" }, { WorldFormat::SHOPS, "shp" },
    { WorldFormat::SCRIPTS, "scr" }, { WorldFormat::MUDLLE, "mdl" } };

// The repository's top folder, found from this file's location, not the current directory.
filesystem::path repository_root()
{
    return filesystem::path(__FILE__).parent_path().parent_path().parent_path().parent_path();
}

// The public fixture file of the family named by extension, for example mob/11.mob.
filesystem::path fixture_path(std::string_view extension)
{
    const filesystem::path world = repository_root() / "tests/fixtures/persistence/world";
    return world / extension / ("11." + std::string(extension));
}

// Reads all bytes from path, failing the test if the file cannot be opened.
std::string read_bytes(const filesystem::path& path)
{
    std::ifstream stream(path, std::ios::binary);
    EXPECT_TRUE(stream);
    return { std::istreambuf_iterator<char>(stream), { } };
}

// Loads the family's public file, checks that it round-trips unchanged, applies edit to the
// first record, and expects exactly before to become after. Also checks that a stale record
// position is refused.
template <class Definition, class Edit>
void verify_edit(Family family, std::string_view before, std::string_view after, Edit edit)
{
    const filesystem::path path = fixture_path(family.extension);
    std::string expected = read_bytes(path);
    const Result<WorldDocument> parsed = parse(family.format, expected);
    ASSERT_TRUE(parsed) << parsed.error()->reason;
    WorldDocument document = *parsed.value();
    const Result<std::string> original = serialize(document);
    ASSERT_TRUE(original);
    EXPECT_EQ(expected, *original.value());
    auto* file = std::get_if<WorldFileDocument<Definition>>(&document);
    ASSERT_NE(nullptr, file);
    ASSERT_FALSE(file->records.empty());
    if constexpr (std::is_same_v<Definition, WorldZoneDef>) {
        ASSERT_GT(file->records.front().record.commands.size(), 2u);
    }

    edit(file->records.front().record);
    const std::size_t start = expected.find(before);
    ASSERT_NE(expected.npos, start);
    expected.replace(start, before.size(), after);
    const Result<std::string> edited = serialize(document);
    ASSERT_TRUE(edited) << edited.error()->reason;
    EXPECT_EQ(expected, *edited.value());
    EXPECT_NE(expected, file->source);
    const Result<WorldDocument> reparsed = parse(family.format, *edited.value());
    ASSERT_TRUE(reparsed);
    file->records.front().source.offset++;
    EXPECT_FALSE(serialize(document));
}

// Expects parse to refuse bytes at offset for exactly this reason.
void expect_refused(
    WorldFormat format, std::string_view bytes, std::size_t offset, std::string_view reason)
{
    const Result<WorldDocument> parsed = parse(format, bytes);
    ASSERT_FALSE(parsed) << "accepted a file to refuse for: " << reason;
    EXPECT_EQ(reason, parsed.error()->reason);
    EXPECT_EQ(offset, parsed.error()->offset);
}

// Expects parse to accept bytes and serialize to return them unchanged.
void expect_round_trip(WorldFormat format, std::string_view bytes)
{
    const Result<WorldDocument> parsed = parse(format, bytes);
    ASSERT_TRUE(parsed) << parsed.error()->reason << " at " << parsed.error()->offset;
    const Result<std::string> written = serialize(*parsed.value());
    ASSERT_TRUE(written) << written.error()->reason;
    EXPECT_EQ(bytes, *written.value());
}

// A marker of exactly length bytes: letter, then number padded with leading zeros.
std::string padded_marker(char letter, std::string_view number, std::size_t length)
{
    return letter + std::string(length - 1 - number.size(), '0') + std::string(number);
}

// The reasons the tests below expect.
constexpr std::string_view WHITESPACE_REASON = "misplaced whitespace before record marker";
constexpr std::string_view LONG_MARKER_REASON = "marker exceeds read buffer";

TEST(WorldCodecs, ChangesOnlyTheSelectedFieldAcrossAllSevenFiles)
{
    verify_edit<WorldRoomDef>(FAMILIES[0], "The quay cafe", "The old inn",
        [](WorldRoomDef& room) -> void { room.name = "The old inn"; });
    verify_edit<WorldMobDef>(FAMILIES[1], "5 10 0 0", "15 10 0 0",
        [](WorldMobDef& mob) -> void { mob.level = 15; });
    verify_edit<WorldObjDef>(FAMILIES[2], "5 10 -1", "5 258 -1",
        [](WorldObjDef& item) -> void { item.cost = 258; });
    verify_edit<WorldZoneDef>(FAMILIES[3], "M 0 1105", "M 0 1115",
        [](WorldZoneDef& zone) -> void { zone.commands[2].args[0] = 1115; });
    verify_edit<WorldShopDef>(FAMILIES[4], "120 80", "120 75",
        [](WorldShopDef& shop) -> void { shop.sell = 75; });
    verify_edit<WorldScriptDef>(FAMILIES[5], "quay stub", "check",
        [](WorldScriptDef& script) -> void { script.name = "check"; });
    verify_edit<WorldMudlleDef>(FAMILIES[6], "stub\n#99999", "stub\n@abc Mabc\n#99999",
        [](WorldMudlleDef& program) -> void { program.source = "@abc Mabc\n"; });
}

TEST(WorldCodecs, RejectsCommentsOutsideTheZoneCommandList)
{
    for (const Family& family : FAMILIES) {
        const filesystem::path path = fixture_path(family.extension);
        const std::string bytes = read_bytes(path);
        for (const char* comment : { "* comment\n", "= heading\r\n" }) {
            const Result<WorldDocument> parsed = parse(family.format, comment + bytes);
            ASSERT_FALSE(parsed) << family.extension;
            EXPECT_EQ(0u, parsed.error()->offset);
        }
    }
    EXPECT_FALSE(parse(WorldFormat::ROOMS,
        "#1\nOne~\n~\n1 0 0\nS\n* stray\n#2\nTwo~\n~\n1 0 0\nS\n#99999\n$~\n"));
}

TEST(WorldCodecs, RequiresRoomNumbersOnTheLineFollowingTheDescription)
{
    const std::string start = "#1\nOne~\n~\n";
    const std::string end = "\nS\n#99999\n$~\n";
    for (const char* numbers : { "\n1 8 2 3", " \t\r\n1 8 2 3", "1 8\n2 3", "1\n8 2 3" }) {
        EXPECT_FALSE(parse(WorldFormat::ROOMS, start + numbers + end));
    }
    EXPECT_TRUE(parse(WorldFormat::ROOMS, start + "  1 8 2" + end));
    EXPECT_TRUE(parse(WorldFormat::ROOMS, start + "\r1 8 2 3" + end));
}

TEST(WorldCodecs, RejectsRoomNumbersBeyondTheLegacyReadBufferOnParseAndOnEdit)
{
    const std::string start = "#1\nOne~\n~\n" + std::string(247, ' ');
    const std::string end = "\nS\n#99999\n$~\n";
    const Result<WorldDocument> parsed = parse(WorldFormat::ROOMS, start + "1 8 2 3" + end);
    ASSERT_TRUE(parsed);
    WorldDocument document = *parsed.value();
    std::get<RoomFileDocument>(document).records.front().record.level = 30;
    EXPECT_FALSE(serialize(document));
    EXPECT_FALSE(parse(WorldFormat::ROOMS, start + "1 8 2 30" + end));
}

TEST(WorldCodecs, RejectsRoomSectionsHiddenByAnOverlongHeaderAndSplitEffectRows)
{
    const std::string header = "#1\nOne~\n~\n1 8 2 3";
    const std::string end = "\nS\n#99999\n$~\n";
    EXPECT_FALSE(parse(WorldFormat::ROOMS, header + std::string(247, ' ') + "F" + end));
    EXPECT_TRUE(parse(WorldFormat::ROOMS, header + std::string(247, ' ') + end));
    EXPECT_FALSE(parse(WorldFormat::ROOMS, header + "\nF\n1 2\n3 4" + end));
    EXPECT_FALSE(
        parse(WorldFormat::ROOMS, header + "\nF\n1 2 3" + std::string(249, ' ') + "4" + end));
    EXPECT_TRUE(parse(WorldFormat::ROOMS, header + "\nF\n  1 2 3 4" + end));
}

// The server reads a marker as one whole word: it finds no direction after "D " and drops text
// joined to a marker. WorldBootDeathTest.LegacyReadersTakeEachMarkerAsOneWholeWord shows both.
TEST(WorldCodecs, RejectsRoomMarkersTheServerWouldReadDifferently)
{
    const std::string start = "#1\nOne~\n~\n1 8 2 3\n";
    const std::string end = "\nS\n#99999\n$~\n";
    const std::string exit_body = "~\ndoor~\n0 -1 1 0";
    for (const char* marker : { "D 3\n", "D\n3\n", "D3East" }) {
        EXPECT_FALSE(parse(WorldFormat::ROOMS, start + marker + exit_body + end)) << marker;
    }

    for (const char* marker : { "D0\n", "D3\r\n", "D3\t", "D3 East", "D03\n", "D+3\n" }) {
        EXPECT_TRUE(parse(WorldFormat::ROOMS, start + marker + exit_body + end)) << marker;
    }
    EXPECT_FALSE(parse(WorldFormat::ROOMS, start + "Ekeyword~\nText~" + end));
    EXPECT_TRUE(parse(WorldFormat::ROOMS, start + "E keyword~\nText~" + end));
    EXPECT_TRUE(parse(WorldFormat::ROOMS, start + "E\nkeyword~\nText~" + end));
    EXPECT_FALSE(parse(WorldFormat::ROOMS, start + "S#2\nTwo~\n~\n1 0 0" + end));
}

TEST(WorldCodecs, RejectsObjectAndMobileMarkersTheServerWouldReadDifferently)
{
    const std::string body = "base~\nThe base~\na base~\n~\n5 8 1\n1 2 3 4 5\n6 7 -1\n2 3 4 0 0\n";
    const std::string end = "\n#99999\n";
    EXPECT_TRUE(parse(WorldFormat::OBJECTS, "#1106\n" + body + "E\nkey~\ntext~\nA 4 -2" + end));
    EXPECT_FALSE(parse(WorldFormat::OBJECTS, "#1106\n" + body + "Ekey~\ntext~\nA 4 -2" + end));
    EXPECT_FALSE(parse(WorldFormat::OBJECTS, "#1106\n" + body + "A4 -2" + end));
    EXPECT_FALSE(parse(WorldFormat::OBJECTS, "#1106" + body + "A 4 -2" + end));
    EXPECT_FALSE(parse(WorldFormat::OBJECTS, "# 1106\n" + body + "A 4 -2" + end));
    EXPECT_TRUE(parse(WorldFormat::OBJECTS, "#+01106\t\n" + body + "A\r\n4 -2" + end));

    const filesystem::path mobile_path = fixture_path("mob");
    const std::string mobile = read_bytes(mobile_path);
    const std::size_t header_end = mobile.find('\n');
    ASSERT_NE(mobile.npos, header_end);
    ASSERT_TRUE(parse(WorldFormat::MOBILES, mobile));
    const std::string header = mobile.substr(0, header_end);
    const std::string rest = mobile.substr(header_end + 1);
    EXPECT_FALSE(parse(WorldFormat::MOBILES, header + rest));
    EXPECT_FALSE(parse(WorldFormat::MOBILES, "# " + mobile.substr(1)));
}

// WorldBootDeathTest.RoomLoaderMissesANumberAfterLeadingWhitespace shows what the server does.
TEST(WorldCodecs, RejectsWhitespaceBeforeTheFirstRoomOrScript)
{
    for (const Family& family : { FAMILIES[0], FAMILIES[5] }) {
        const filesystem::path path = fixture_path(family.extension);
        const std::string bytes = read_bytes(path);
        for (const char* space : { " ", "\n", "\t", "\r\n", "\n\n" }) {
            expect_refused(family.format, space + bytes, 0, WHITESPACE_REASON);
        }
    }
    expect_refused(WorldFormat::ROOMS, " #99999\n$~\n", 0, WHITESPACE_REASON);
    expect_round_trip(WorldFormat::ROOMS, "#1\nOne~\n~\n1 0 0\nS \n\n #99999\n$~\n");
    expect_round_trip(WorldFormat::SCRIPTS, "#1\nOne~\n~\n999 0 0 0 0 0 0 0\n\n #99999\n");
}

TEST(WorldCodecs, AcceptsWhitespaceBeforeTheFirstMobileObjectOrZone)
{
    for (const Family& family : { FAMILIES[1], FAMILIES[2], FAMILIES[3] }) {
        const filesystem::path path = fixture_path(family.extension);
        const std::string bytes = read_bytes(path);
        for (const char* space : { " ", "\n", "\t", "\r\n", " \n\v\f \n" }) {
            expect_round_trip(family.format, space + bytes);
        }
    }
}

// The server looks for the first program's marker on the first line only, and skips control bytes
// but not spaces.
TEST(WorldCodecs, AcceptsOnlyControlBytesOnTheSameLineBeforeTheFirstProgram)
{
    const filesystem::path path = fixture_path("mdl");
    const std::string bytes = read_bytes(path);
    for (const char* space : { "\t", "\r", "\v\f\t" }) {
        expect_round_trip(WorldFormat::MUDLLE, space + bytes);
    }
    expect_refused(WorldFormat::MUDLLE, " " + bytes, 0, WHITESPACE_REASON);
    expect_refused(WorldFormat::MUDLLE, "\n" + bytes, 0, WHITESPACE_REASON);
    expect_refused(WorldFormat::MUDLLE, "\r\n" + bytes, 1, WHITESPACE_REASON);
    expect_refused(WorldFormat::MUDLLE, "\t " + bytes, 1, WHITESPACE_REASON);
}

// The server reads each shop marker as a string: it drops one blank line, then skips control bytes
// but not spaces.
TEST(WorldCodecs, RejectsSpacesBeforeAShopMarkerExceptOnOneBlankLine)
{
    const filesystem::path path = fixture_path("shp");
    const std::string bytes = read_bytes(path);
    const std::size_t stop = bytes.find("$~");
    ASSERT_NE(bytes.npos, stop);
    const std::string shops = bytes.substr(0, stop);
    const std::string end = bytes.substr(stop);
    for (const char* space : { "\n", " \t\n", "\n\n\t\n", "\t" }) {
        expect_round_trip(WorldFormat::SHOPS, space + bytes);
    }

    // The rest of the last line of numbers is the blank line here.
    for (const char* space : { "\n", "\t\n", "\t" }) {
        expect_round_trip(WorldFormat::SHOPS, shops + space + shops + space + end);
    }

    expect_refused(WorldFormat::SHOPS, " " + bytes, 0, WHITESPACE_REASON);
    expect_refused(WorldFormat::SHOPS, "\t " + bytes, 1, WHITESPACE_REASON);
    expect_refused(WorldFormat::SHOPS, "\n " + bytes, 1, WHITESPACE_REASON);
    expect_refused(WorldFormat::SHOPS, " \n \n" + bytes, 2, WHITESPACE_REASON);
    expect_refused(WorldFormat::SHOPS, shops + " " + bytes, stop, WHITESPACE_REASON);
    expect_refused(WorldFormat::SHOPS, shops + " " + end, stop, WHITESPACE_REASON);
}

// load_mobiles reads a marker into 10 bytes, and load_objects into 50, terminating zero included.
// WorldBootDeathTest.ReadsTheLongestMarkersAndLeadingWhitespaceLikeTheServer loads the longest.
TEST(WorldCodecs, RejectsMobileAndObjectMarkersLongerThanTheServersBuffer)
{
    // One family's fixture record number and longest marker.
    struct MarkerCase {
        Family family; // File to alter.
        std::string_view number; // The fixture's only record.
        std::size_t longest; // Marker bytes the server's buffer holds.
    };
    const std::array<MarkerCase, 2> marker_cases = {
        MarkerCase { FAMILIES[1], "1105", 9 },
        MarkerCase { FAMILIES[2], "1106", 49 }
    };
    for (const MarkerCase& marker_case : marker_cases) {
        const WorldFormat format = marker_case.family.format;
        const filesystem::path path = fixture_path(marker_case.family.extension);
        const std::string bytes = read_bytes(path);
        const std::size_t stop = bytes.find("#99999");
        ASSERT_NE(bytes.npos, stop);
        const std::string header = "#" + std::string(marker_case.number);
        ASSERT_EQ(0u, bytes.find(header));
        const std::string rest = bytes.substr(header.size());
        const std::string records = bytes.substr(0, stop);
        const std::size_t longest = marker_case.longest;

        expect_round_trip(format, padded_marker('#', marker_case.number, longest) + rest);
        expect_refused(format, padded_marker('#', marker_case.number, longest + 1) + rest, 0,
            LONG_MARKER_REASON);
        expect_round_trip(format, records + padded_marker('#', "99999", longest) + "\n");
        expect_round_trip(format, records + padded_marker('#', "99999", longest));
        expect_refused(format, records + padded_marker('#', "99999", longest + 1) + "\n", stop,
            LONG_MARKER_REASON);
        // Text joined to the stop number is part of the same word.
        expect_round_trip(format, records + "#99999" + std::string(longest - 6, '~') + "\n");
        expect_refused(format, records + "#99999" + std::string(longest - 5, '~') + "\n", stop,
            LONG_MARKER_REASON);
    }
}

TEST(WorldCodecs, RejectsRoomSectionMarkersLongerThanTheServersBuffer)
{
    const std::string start = "#1\nOne~\n~\n1 8 2 3\n";
    const std::string end = "\n~\ndoor~\n0 -1 1 0\nS\n#99999\n$~\n";
    expect_round_trip(WorldFormat::ROOMS, start + padded_marker('D', "3", 49) + end);
    expect_refused(WorldFormat::ROOMS, start + padded_marker('D', "3", 50) + end, start.size(),
        LONG_MARKER_REASON);
    for (const char letter : { 'S', 'E', 'F' }) {
        expect_refused(WorldFormat::ROOMS, start + std::string(50, letter) + end, start.size(),
            LONG_MARKER_REASON);
    }
}

// These loaders read the number straight from the file or from a whole line.
TEST(WorldCodecs, AcceptsLongMarkersInFormatsTheServerReadsWithoutAWordBuffer)
{
    for (const Family& family :
        { FAMILIES[0], FAMILIES[3], FAMILIES[4], FAMILIES[5], FAMILIES[6] }) {
        const filesystem::path path = fixture_path(family.extension);
        std::string bytes = read_bytes(path);
        ASSERT_EQ('#', bytes.front());
        bytes.insert(1, 60, '0');
        expect_round_trip(family.format, bytes);
    }
}

// The mobile editor repeats the file's last byte on every save, which leaves a long line of tildes.
// The server stops at #99999 and never reads it.
TEST(WorldCodecs, AcceptsAnythingAfterTheMobileOrObjectStopRecord)
{
    const std::array<std::string, 3> tails = {
        "$" + std::string(997, '~'),
        std::string("$~\n"),
        "\n " + std::string(60, '#') + "\n"
    };
    for (const Family& family : { FAMILIES[1], FAMILIES[2] }) {
        const filesystem::path path = fixture_path(family.extension);
        const std::string bytes = read_bytes(path);
        for (const std::string& tail : tails) {
            expect_round_trip(family.format, bytes + tail);
        }
    }
}

TEST(WorldCodecs, RejectsAnEditThatMakesAMobileMarkerTooLong)
{
    const filesystem::path path = fixture_path("mob");
    const std::string bytes = "\n" + read_bytes(path);
    const Result<WorldDocument> parsed = parse(WorldFormat::MOBILES, bytes);
    ASSERT_TRUE(parsed);
    WorldDocument document = *parsed.value();
    WorldMobDef& mobile = std::get<WorldFileDocument<WorldMobDef>>(document).records.front().record;
    mobile.number = rots::domain_ids::MobVnum { -1000000 };
    EXPECT_TRUE(serialize(document));
    mobile.number = rots::domain_ids::MobVnum { -10000000 };
    const Result<std::string> written = serialize(document);
    ASSERT_FALSE(written);
    EXPECT_EQ(LONG_MARKER_REASON, written.error()->reason);
    EXPECT_EQ(1u, written.error()->offset);
}

TEST(WorldCodecs, RejectsResetRowsThatWouldConsumeTheNextCommandOrStop)
{
    const std::string start = "#11 Dock~\n~\n~\n0\nx 0 0 0\n1199\n10\n2\n";
    for (const char* row : { "M 0 1105 1101 1", "E 0 1 2 3 4 5 6", "P 0 1 2 3 4 5",
             "O 0 1 2 3 4", "* 0 1 2 3 4" }) {
        EXPECT_FALSE(parse(WorldFormat::ZONES, start + row + "\nS\n")) << row;
        EXPECT_FALSE(
            parse(WorldFormat::ZONES, start + row + " \t\r\nE 0 1 2 3 4 5 6 7\nS\n"))
            << row;
        EXPECT_TRUE(parse(WorldFormat::ZONES, start + row + " comment\nS\n")) << row;
    }
}

TEST(WorldCodecs, RejectsLoneSignsInResetsThatAreScannedTwice)
{
    const std::string start = "#11 Dock~\n~\n~\n0\nx 0 0 0\n1199\n10\n2\n";
    for (const char* row : { "M 0 1105 1101 -", "P 0 1 2 3 4 +", "E 0 - 5 6" }) {
        EXPECT_FALSE(parse(WorldFormat::ZONES, start + row + "\nE 0 1 2 3 4 5 6 7\nS\n")) << row;
    }
}

TEST(WorldCodecs, PreservesSignAndLongNumberCommentsWhenEditingALaterReset)
{
    const std::string prefix = "#11 Dock~\n~\n~\n0\nx 0 0 0\n1199\n10\n2\n"
                               "* - old keeper\n* 999999999999999999999999 closed\n"
                               "= 1 new section\nM 0 ";
    const std::string suffix = " 1101 0 100 100 1 1\nS\n";
    const Result<WorldDocument> parsed = parse(WorldFormat::ZONES, prefix + "1105" + suffix);
    ASSERT_TRUE(parsed);
    WorldDocument document = *parsed.value();
    WorldZoneDef& zone = std::get<WorldFileDocument<WorldZoneDef>>(document).records.front().record;
    std::vector<WorldZoneDef::Command>& commands = zone.commands;
    ASSERT_EQ(4u, commands.size());
    commands.back().args[0] = 1111;
    const Result<std::string> written = serialize(document);
    ASSERT_TRUE(written);
    EXPECT_EQ(prefix + "1111" + suffix, *written.value());
}

TEST(WorldCodecs, EditsOneWordWithoutInsertingServerCarriageReturnsOnDisk)
{
    verify_edit<WorldRoomDef>(FAMILIES[0], "Two chairs", "Three chairs", [](WorldRoomDef& room) -> void {
        const std::size_t position = room.description.find("Two chairs");
        ASSERT_NE(room.description.npos, position);
        room.description.replace(position, 3, "Three");
    });
    const std::string start = "#1\nOne~\n";
    const std::string end = "~\n1 8 2 3\nS\n#99999\n$~\n";
    const Result<WorldDocument> parsed = parse(WorldFormat::ROOMS, start + "First\nSecond" + end);
    ASSERT_TRUE(parsed);
    WorldDocument document = *parsed.value();
    WorldRoomDef& room = std::get<RoomFileDocument>(document).records.front().record;
    for (const char* description : { "First\nThird", "First\n\rThird" }) {
        room.description = description;
        const Result<std::string> written = serialize(document);
        ASSERT_TRUE(written);
        EXPECT_EQ(start + "First\nThird" + end, *written.value());
        const Result<WorldDocument> reread = parse(WorldFormat::ROOMS, *written.value());
        ASSERT_TRUE(reread);
        const WorldRoomDef& reread_room
            = std::get<RoomFileDocument>(*reread.value()).records.front().record;
        EXPECT_EQ("First\n\rThird", reread_room.description);
    }
}

TEST(WorldCodecs, RetainsBlankParagraphsWhenEditingDecodedOrPlainText)
{
    const std::string start = "#1\nOne~\n";
    const std::string end = "~\n1 8 2 3\nS\n#99999\n$~\n";
    for (const char* separator : { "\n\n", "\r\n\r\n", "\n\t\n\n" }) {
        const Result<WorldDocument> parsed = parse(WorldFormat::ROOMS, start + "First" + separator + "Second" + end);
        ASSERT_TRUE(parsed);
        WorldDocument document = *parsed.value();
        WorldRoomDef& room = std::get<RoomFileDocument>(document).records.front().record;
        std::string& description = room.description;
        const std::size_t position = description.find("Second");
        ASSERT_NE(description.npos, position);
        description.replace(position, 6, "Third");
        const Result<std::string> written = serialize(document);
        ASSERT_TRUE(written);
        EXPECT_EQ(start + "First" + separator + "Third" + end, *written.value());
        const Result<WorldDocument> reread = parse(WorldFormat::ROOMS, *written.value());
        ASSERT_TRUE(reread);
        const WorldRoomDef& reread_room
            = std::get<RoomFileDocument>(*reread.value()).records.front().record;
        EXPECT_EQ(description, reread_room.description);
        for (const char* replacement :
            { "New\n\nParagraph", "New\n\r\n\rParagraph", "New\n\r\rParagraph" }) {
            description = replacement;
            const Result<std::string> plain = serialize(document);
            ASSERT_TRUE(plain);
            const Result<WorldDocument> normalized = parse(WorldFormat::ROOMS, *plain.value());
            ASSERT_TRUE(normalized);
            const WorldRoomDef& normalized_room
                = std::get<RoomFileDocument>(*normalized.value()).records.front().record;
            EXPECT_EQ("New\n\r\rParagraph", normalized_room.description);
        }
    }
}

TEST(WorldCodecs, RejectsUnreadableInputAndUnrepresentableEdits)
{
    for (const Family& family : FAMILIES) {
        EXPECT_FALSE(parse(family.format, "#1\nunfinished\n"));
        EXPECT_FALSE(parse(family.format, std::string(2, '\0')));
    }
    EXPECT_FALSE(parse(WorldFormat::ROOMS, "#99999\n"));
    EXPECT_FALSE(parse(WorldFormat::MUDLLE, "#1\n" + std::string(8192, 'x') + "\n#99999\n"));
    const Result<WorldDocument> parsed = parse(WorldFormat::ROOMS, "#7\nQuay~\n~\n1 2 3 4\nS\n#99999\n$~\n");
    ASSERT_TRUE(parsed);
    WorldDocument document = *parsed.value();
    WorldRoomDef& room = std::get<RoomFileDocument>(document).records.front().record;
    room.name = "misleading~\nheader";
    EXPECT_FALSE(serialize(document));
    room.name = std::string(1, '\0');
    EXPECT_FALSE(serialize(document));
}

TEST(WorldCodecs, RejectsEditsThatWouldStopTheServerBeforeTheLastRecord)
{
    for (const Family& family : FAMILIES) {
        const filesystem::path path = fixture_path(family.extension);
        const std::string bytes = read_bytes(path);
        const Result<WorldDocument> parsed = parse(family.format, bytes);
        ASSERT_TRUE(parsed);
        WorldDocument document = *parsed.value();
        switch (family.format) {
        case WorldFormat::ROOMS: {
            auto& rooms = std::get<RoomFileDocument>(document);
            rooms.records.front().record.name = "$Quay";
            break;
        }
        case WorldFormat::SCRIPTS: {
            auto& scripts = std::get<WorldFileDocument<WorldScriptDef>>(document);
            scripts.records.front().record.name = "$stub";
            break;
        }
        case WorldFormat::MOBILES: {
            auto& mobiles = std::get<WorldFileDocument<WorldMobDef>>(document);
            mobiles.records.front().record.number = rots::domain_ids::MobVnum { 100000 };
            break;
        }
        case WorldFormat::OBJECTS: {
            auto& objects = std::get<WorldFileDocument<WorldObjDef>>(document);
            objects.records.front().record.number = rots::domain_ids::ObjVnum { 100000 };
            break;
        }
        default:
            continue;
        }

        EXPECT_FALSE(serialize(document)) << family.extension;
    }
}

TEST(WorldCodecs, RefusesIncompleteProgramOperandsAndExcessLabelsOnReplacement)
{
    const Result<WorldDocument> parsed = parse(WorldFormat::MUDLLE, "#1\nstay\n#99999\n");
    ASSERT_TRUE(parsed);
    WorldDocument document = *parsed.value();
    WorldMudlleDef& program = std::get<WorldFileDocument<WorldMudlleDef>>(document).records.front().record;
    std::string& body = program.source;
    for (const char* truncated : { "MZ\n", "@Z\n", "$01\n" }) {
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
    const filesystem::path path = fixture_path("mob");
    std::string bytes = read_bytes(path);
    const std::size_t stop = bytes.find("#99999");
    ASSERT_NE(bytes.npos, stop);
    bytes.insert(stop, "store=1#old~\n");
    const Result<WorldDocument> loaded = parse(WorldFormat::MOBILES, bytes);
    ASSERT_TRUE(loaded);
    WorldDocument document = *loaded.value();
    ASSERT_TRUE(serialize(document));
    WorldMobDef& mobile = std::get<WorldFileDocument<WorldMobDef>>(document).records.front().record;
    for (const char* invalid : { "a#b", "a~b", "$gone", " $gone" }) {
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
    const filesystem::path path = fixture_path("shp");
    std::string bytes = read_bytes(path);
    const std::size_t closing = bytes.find("13 18");
    ASSERT_NE(bytes.npos, closing);
    const std::array<std::optional<int>, 3> closing_hours = {
        std::optional<int> { 18 },
        std::optional<int> { 0 },
        std::optional<int> { }
    };
    for (const std::optional<int> expected : closing_hours) {
        std::string closing_text;
        if (expected) {
            closing_text = " " + std::to_string(*expected);
        }

        const std::size_t line_end = bytes.find('\n', closing);
        bytes.replace(closing + 2, line_end - closing - 2, closing_text);
        const Result<WorldDocument> loaded = parse(WorldFormat::SHOPS, bytes);
        ASSERT_TRUE(loaded);
        const std::vector<WorldFileDocument<WorldShopDef>::AnnotatedRecord>& records = std::get<WorldFileDocument<WorldShopDef>>(*loaded.value()).records;
        ASSERT_EQ(1u, records.size());
        EXPECT_EQ(expected, records.front().record.second_close);
        const Result<std::string> encoded = serialize(*loaded.value());
        ASSERT_TRUE(encoded);
        EXPECT_EQ(bytes, *encoded.value());
    }
}

// Round-trips every file under root/world, indexed or not. Up to archive_limit unindexed files
// with an identical copy under root/archive must fail to parse instead. A limit of zero ignores
// the archive. Assertion output names no private path and quotes no record bytes.
void check_corpus(const filesystem::path& root, int archive_limit)
{
    int archive_count = 0;
    for (const Family& family : FAMILIES) {
        std::error_code error;
        const filesystem::path folder = root / "world" / family.extension;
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
            const filesystem::path path = entry->path();
            if (path.extension() != std::string(".") + family.extension) {
                continue;
            }

            ASSERT_TRUE(entry->is_regular_file(error));
            ASSERT_FALSE(entry->is_symlink(error));
            const std::string bytes = read_bytes(path);
            const Result<WorldDocument> parsed = parse(family.format, bytes);
            const filesystem::path archive = root / "archive" / family.extension / path.filename();
            const std::string filename = path.filename().string();
            if (archive_limit > 0 && filesystem::exists(archive, error)) {
                ASSERT_FALSE(filesystem::is_symlink(archive, error));
                ASSERT_TRUE(filesystem::is_regular_file(archive, error));
                ASSERT_EQ(0u, indexed.count(filename));
                const std::string archived_bytes = read_bytes(archive);
                ASSERT_TRUE(bytes == archived_bytes);
                ASSERT_FALSE(parsed);
                ++archive_count;
                ASSERT_LE(archive_count, archive_limit);
                ++archived;
                continue;
            }

            ASSERT_FALSE(error);
            indexed.erase(filename);
            if (!parsed) {
                ADD_FAILURE() << family.extension << " parse " << parsed.error()->reason;
                continue;
            }

            const Result<std::string> written = serialize(*parsed.value());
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
    const filesystem::path root = repository_root();
    const filesystem::path departures = root / "src/world_codecs/tests/roundtrip_departures.txt";
    const std::string departures_text = read_bytes(departures);
    ASSERT_TRUE(departures_text.empty());
    check_corpus(root / "tests/fixtures/persistence", 0);
}

TEST(WorldCodecs, RoundTripsEveryFileInTheOperatorSnapshot)
{
    const char* root = std::getenv("ROTS_WORLD_SNAPSHOT");
    if (root == nullptr) {
        GTEST_SKIP() << "Requires a verified read-only lib root";
    }

    check_corpus(root, 4);
}
} // namespace
