/* load_zones (zone.cpp) reading a zone file's command list.
 *
 * Each command line ends in a free-text comment.  load_zones used to read it
 * with a single fgets(buf, 80), so a longer comment left its tail unread and
 * the next pass took the tail as a command: a phantom command when the tail
 * began with text, or -- when the tail was only the line end -- a blank
 * command that swallowed the next real line whole.  Live world files had four
 * lines lost this way (58, 107, 200, 242.zon).
 *
 * The files are written with CRLF line ends, as the live world files are:
 * the swallowed-line case depends on the '\r' filling the buffer exactly.
 */
#include "../db.h"
#include "../structs.h"
#include "../zone.h"
#include "world_fixture.h"

#include <gtest/gtest.h>

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>

namespace {

/* A one-zone file: header, then the given command lines, then S. */
std::string zone_file(const std::string& commands)
{
    return "#9001 Test zone~\r\n"
           "A zone for tests.\r\n~\r\n"
           "~\r\n"
           "0\r\n"
           "x 1 2 3\r\n"
           "9099\r\n"
           "10\r\n"
           "2\r\n"
        + commands + "S\r\n";
}

/* Loads one zone from text into a scratch zone_table and exposes it.
 * load_zones keeps its own static zone index, so the table is sized for
 * several loads and the loaded zone is found through top_of_zone_table. */
class LoadedZone {
public:
    explicit LoadedZone(const std::string& text)
        : m_saved_table(zone_table)
        , m_saved_top(top_of_zone_table)
    {
        zone_table = m_table;
        FILE* f = std::tmpfile();
        EXPECT_NE(f, nullptr);
        std::fputs(text.c_str(), f);
        std::rewind(f);
        load_zones(f);
        std::fclose(f);
        // load_zones keeps its own static zone index, which only grows; the
        // table must stay larger than the number of loads in one test run.
        EXPECT_LT(top_of_zone_table, kZones);
        m_zone = &zone_table[top_of_zone_table];
    }

    ~LoadedZone()
    {
        std::free(m_zone->cmd);
        std::free(m_zone->name);
        std::free(m_zone->description);
        std::free(m_zone->map);
        for (owner_list* o = m_zone->owners; o;) {
            owner_list* next = o->next;
            std::free(o);
            o = next;
        }
        zone_table = m_saved_table;
        top_of_zone_table = m_saved_top;
        delete[] m_table;
    }

    const zone_data& zone() const { return *m_zone; }

private:
    static constexpr int kZones = 1024;
    zone_data* m_table = new zone_data[kZones] {};
    zone_data* m_zone;
    zone_data* m_saved_table;
    int m_saved_top;
};

const std::string kNextLine = "O 0 200 9001 0 100 1 next line\r\n";

TEST(LoadZones, KeepsOwnerOrderAndVariableWidthCommandsUntilTheFirstStop)
{
    std::string contents = zone_file("P 1 101 102 3 4 5 6 comment\r\n"
                                     "M 0 201 202 3 4 5 7 8 comment\r\n");
    const std::size_t owners = contents.find("\r\n0\r\n");
    ASSERT_NE(std::string::npos, owners);
    contents.insert(owners + 2, "41 27 ");
    LoadedZone loaded(contents + kNextLine);
    const zone_data& zone = loaded.zone();
    ASSERT_NE(nullptr, zone.owners);
    EXPECT_EQ(41, zone.owners->owner);
    ASSERT_NE(nullptr, zone.owners->next);
    EXPECT_EQ(27, zone.owners->next->owner);
    ASSERT_NE(nullptr, zone.owners->next->next);
    EXPECT_EQ(0, zone.owners->next->next->owner);
    ASSERT_EQ(2, zone.cmdno);
    EXPECT_EQ('P', zone.cmd[0].command);
    EXPECT_EQ(1, zone.cmd[0].if_flag);
    EXPECT_EQ(6, zone.cmd[0].arg6);
    EXPECT_EQ('M', zone.cmd[1].command);
    EXPECT_EQ(201, zone.cmd[1].arg1);
    EXPECT_EQ(7, zone.cmd[1].arg6);
    EXPECT_EQ(8, zone.cmd[1].arg7);
}

void check_zone_fixture()
{
    const std::filesystem::path path = rots_tests::world_fixture("zon/11.zon");
    std::ifstream stream(path, std::ios::binary);
    ASSERT_TRUE(stream) << path;
    const std::string contents(std::istreambuf_iterator<char>(stream), {});
    ASSERT_NE(std::string::npos, contents.find("\nS\n"));
    LoadedZone loaded(contents);
    const zone_data& zone = loaded.zone();
    ASSERT_EQ(3, zone.cmdno);
    EXPECT_EQ('=', zone.cmd[0].command);
    EXPECT_EQ('*', zone.cmd[1].command);
    EXPECT_EQ('M', zone.cmd[2].command);
    EXPECT_EQ(1105, zone.cmd[2].arg1);
    EXPECT_EQ(1101, zone.cmd[2].arg2);
}

TEST(LoadZones, PreservesSectionAndDisabledRowsBeforeTheFixtureKeeper)
{
    rots_tests::expect_world_fixture(check_zone_fixture);
}

TEST(LoadZones, ReadsEveryCommandWhenCommentsAreShort)
{
    LoadedZone z(zone_file("M 0 100 9001 0 100 100 1 1 a mob\r\n" + kNextLine));
    ASSERT_EQ(2, z.zone().cmdno);
    EXPECT_EQ('M', z.zone().cmd[0].command);
    EXPECT_EQ('O', z.zone().cmd[1].command);
    EXPECT_EQ(200, z.zone().cmd[1].arg1);
}

TEST(LoadZones, ACommentThatExactlyFillsTheBufferDoesNotSwallowTheNextLine)
{
    // After the last number, " " + comment + "\r" is 79 characters -- all a
    // single 80-byte fgets reads -- leaving only the '\n' behind.
    std::string comment(77, 'c');
    LoadedZone z(zone_file("M 0 100 9001 0 100 100 1 1 " + comment + "\r\n" + kNextLine));
    ASSERT_EQ(2, z.zone().cmdno);
    EXPECT_EQ('M', z.zone().cmd[0].command);
    EXPECT_EQ('O', z.zone().cmd[1].command);
    EXPECT_EQ(200, z.zone().cmd[1].arg1);
}

TEST(LoadZones, ALongCommentDoesNotBecomeAPhantomCommand)
{
    std::string comment = "give the blacksmith his hammer " + std::string(150, 'x');
    LoadedZone z(zone_file("M 0 100 9001 0 100 100 1 1 " + comment + "\r\n" + kNextLine));
    ASSERT_EQ(2, z.zone().cmdno);
    EXPECT_EQ('M', z.zone().cmd[0].command);
    EXPECT_EQ('O', z.zone().cmd[1].command);
    EXPECT_EQ(200, z.zone().cmd[1].arg1);
}

/* A section row: '=' and then text, no numbers.  It loads as a command of
 * its own with every number zero, whatever its title starts with. */
TEST(LoadZones, ASectionRowIsACommandWithNoNumbers)
{
    LoadedZone z(zone_file("M 0 100 9001 0 100 100 1 1 a mob\r\n"
                           "= 3 goblins and 4 wargs | the camp\r\n"
        + kNextLine));
    ASSERT_EQ(3, z.zone().cmdno);
    EXPECT_EQ('M', z.zone().cmd[0].command);
    EXPECT_EQ('=', z.zone().cmd[1].command);
    EXPECT_EQ(0, z.zone().cmd[1].if_flag);
    EXPECT_EQ(0, z.zone().cmd[1].arg1);
    EXPECT_EQ(0, z.zone().cmd[1].arg7);
    EXPECT_EQ('O', z.zone().cmd[2].command);
    EXPECT_EQ(200, z.zone().cmd[2].arg1);
}

} // namespace
