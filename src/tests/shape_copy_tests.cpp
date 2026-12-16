/* shape copy and shape reset (docs/superpowers/specs/2026-12-15-shape-copy-reset-design.md).
 *
 * Each command writes exactly one record, the one it is aimed at, through the
 * editors' own load, save and implement.  These tests run the commands
 * against small world files in a temporary directory.
 */
#include "../db.h"
#include "../protos.h"
#include "../script.h"
#include "../structs.h"
#include "../utils.h"

#include <gtest/gtest.h>

#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

extern struct script_head* script_table;
extern int top_of_script_table;

namespace {

/* A fresh directory that is the working directory for the test's lifetime. */
class ScratchWorld {
public:
    ScratchWorld()
    {
        char path_template[] = "/tmp/shape_copy_testXXXXXX";
        char* created = mkdtemp(path_template);
        EXPECT_NE(created, nullptr);
        m_path = created ? created : "";
        char original[4096];
        EXPECT_NE(getcwd(original, sizeof(original)), nullptr);
        m_original = original;
        EXPECT_EQ(chdir(m_path.c_str()), 0);
        for (const char* dir : { "world", "world/obj", "world/obj/oldobjs", "world/mob", "world/mob/oldmobs",
                 "world/wld", "world/wld/oldroms", "world/scr", "world/scr/oldscrs" })
            EXPECT_EQ(mkdir(dir, 0755), 0) << dir;
    }
    ~ScratchWorld()
    {
        EXPECT_EQ(chdir(m_original.c_str()), 0);
        std::string command = "rm -rf '" + m_path + "'";
        EXPECT_EQ(std::system(command.c_str()), 0);
    }
    ScratchWorld(const ScratchWorld&) = delete;
    ScratchWorld& operator=(const ScratchWorld&) = delete;

    static void write(const std::string& path, const std::string& text)
    {
        std::ofstream file(path, std::ios::binary);
        file << text;
    }
    static std::string read(const std::string& path)
    {
        std::ifstream file(path, std::ios::binary);
        std::stringstream text;
        text << file.rdbuf();
        return text.str();
    }

private:
    std::string m_path;
    std::string m_original;
};

/* Swaps in a script table for the test's lifetime; empty means no scripts loaded. */
class ScopedScriptTable {
public:
    explicit ScopedScriptTable(std::vector<script_head> heads)
        : m_heads(std::move(heads))
        , m_saved_table(script_table)
        , m_saved_top(top_of_script_table)
    {
        script_table = m_heads.empty() ? nullptr : m_heads.data();
        top_of_script_table = static_cast<int>(m_heads.size()) - 1;
    }
    ~ScopedScriptTable()
    {
        script_table = m_saved_table;
        top_of_script_table = m_saved_top;
    }
    ScopedScriptTable(const ScopedScriptTable&) = delete;
    ScopedScriptTable& operator=(const ScopedScriptTable&) = delete;

private:
    std::vector<script_head> m_heads;
    script_head* m_saved_table;
    int m_saved_top;
};

/* ---- the version bump ---- */

TEST(ShapeCopyVersion, BumpGoesOnePastTheNumberOnOrOff)
{
    EXPECT_EQ(4, bumped_object_version(3));
    EXPECT_EQ(4, bumped_object_version(-3));
    EXPECT_EQ(1, bumped_object_version(0));
}

/* ---- does a record exist ---- */

TEST(ShapeCopyExists, FindsRecordsInTheirFiles)
{
    ScratchWorld world;
    const std::string records = "#1350\nfirst~\n#1352\nsecond~\n#99999\n$~\n";
    ScratchWorld::write("world/obj/13.obj", records);
    ScratchWorld::write("world/mob/13.mob", records);
    ScratchWorld::write("world/wld/13.wld", records);

    for (int act : { SHAPE_OBJECTS, SHAPE_PROTOS, SHAPE_ROOMS }) {
        EXPECT_TRUE(shape_record_exists(act, 1350)) << act;
        EXPECT_TRUE(shape_record_exists(act, 1352)) << act;
        EXPECT_FALSE(shape_record_exists(act, 1351)) << act;
        EXPECT_FALSE(shape_record_exists(act, 1399)) << act;
        EXPECT_FALSE(shape_record_exists(act, 1450)) << "no file for zone 14: " << act;
        EXPECT_TRUE(shape_record_file_exists(act, 1399)) << act;
        EXPECT_FALSE(shape_record_file_exists(act, 1450)) << act;
    }
}

TEST(ShapeCopyExists, ScriptsAreLookedUpInTheRunningGame)
{
    ScratchWorld world;
    ScratchWorld::write("world/scr/13.scr", "#1350\n#99999\n");

    {
        ScopedScriptTable none({});
        EXPECT_FALSE(shape_record_exists(SHAPE_SCRIPTS, 1350)) << "in the file, not in the game";
    }
    script_head running {};
    running.number = 1352;
    ScopedScriptTable one({ running });
    EXPECT_TRUE(shape_record_exists(SHAPE_SCRIPTS, 1352)) << "in the game, not in the file";
    EXPECT_FALSE(shape_record_exists(SHAPE_SCRIPTS, 1350));
    EXPECT_TRUE(shape_record_file_exists(SHAPE_SCRIPTS, 1350));
    EXPECT_FALSE(shape_record_file_exists(SHAPE_SCRIPTS, 1450));
}

} // namespace

/* ================================================================ the commands */

#include "../comm.h"
#include "../interpre.h"
#include "../zone.h"
#include "test_cleanup.h"

extern struct zone_data* zone_table;
extern int top_of_zone_table;
void free_room(struct char_data* ch);
extern struct room_data world;

namespace {

/* A character's output, captured in its descriptor's small buffer. */
class CapturedDescriptor {
public:
    CapturedDescriptor()
    {
        m_descriptor.output = m_descriptor.small_outbuf;
        m_descriptor.small_outbuf[0] = '\0';
        m_descriptor.bufptr = 0;
        m_descriptor.bufspace = SMALL_BUFSIZE - 1;
        m_descriptor.connected = CON_PLYNG;
    }
    ~CapturedDescriptor() { release_test_descriptor(&m_descriptor); }
    CapturedDescriptor(const CapturedDescriptor&) = delete;
    CapturedDescriptor& operator=(const CapturedDescriptor&) = delete;

    descriptor_data* get() { return &m_descriptor; }
    std::string take()
    {
        std::string text(m_descriptor.output);
        m_descriptor.output[0] = '\0';
        m_descriptor.bufptr = 0;
        return text;
    }

private:
    descriptor_data m_descriptor {};
};

/* Zone 13 has no owners; zone 14 is owned by idnum 999 only. */
class ScopedZones {
public:
    ScopedZones()
        : m_saved_table(zone_table)
        , m_saved_top(top_of_zone_table)
    {
        m_end13 = owner_list { 0, nullptr };
        m_end14 = owner_list { 0, nullptr };
        m_owner14 = owner_list { 999, &m_end14 };
        m_zones[0] = zone_data {};
        m_zones[0].number = 13;
        m_zones[0].owners = &m_end13;
        m_zones[1] = zone_data {};
        m_zones[1].number = 14;
        m_zones[1].owners = &m_owner14;
        zone_table = m_zones;
        top_of_zone_table = 1;
    }
    ~ScopedZones()
    {
        zone_table = m_saved_table;
        top_of_zone_table = m_saved_top;
    }
    ScopedZones(const ScopedZones&) = delete;
    ScopedZones& operator=(const ScopedZones&) = delete;

private:
    zone_data m_zones[2];
    owner_list m_end13, m_end14, m_owner14;
    zone_data* m_saved_table;
    int m_saved_top;
};

/* A builder in room 0, at `level`, typing shape commands. */
class Builder {
public:
    explicit Builder(int level, int idnum = 42)
        : m_release(&ch)
    {
        if (room_data::BASE_WORLD == nullptr)
            world.create_bulk(1);
        clear_char(&ch, MOB_VOID);
        ch.player.name = m_name;
        ch.player.level = level;
        ch.specials2.idnum = idnum;
        ch.specials.position = POSITION_STANDING;
        ch.in_room = 0;
        ch.desc = m_descriptor.get();
        m_descriptor.get()->character = &ch;
    }
    ~Builder()
    {
        if (ch.temp)
            ADD_FAILURE() << "the builder was left shaping";
    }
    Builder(const Builder&) = delete;
    Builder& operator=(const Builder&) = delete;

    /* Types `shape <text>` and returns what the builder was sent. */
    std::string shape(const char* text)
    {
        std::string argument = std::string(" ") + text;
        do_shape(&ch, &argument[0], nullptr, 0, 0);
        return m_descriptor.take();
    }

    char_data ch {};

private:
    char m_name[16] = "Builder";
    CapturedDescriptor m_descriptor;
    ClearedCharacterRelease m_release;
};

bool has(const std::string& text, const char* line) { return text.find(line) != std::string::npos; }

/* One record of each kind in zone 13's files, numbered 1350. */
void write_zone_13_records()
{
    const std::string records = "#1350\nfirst~\n#99999\n$~\n";
    ScratchWorld::write("world/obj/13.obj", records);
    ScratchWorld::write("world/mob/13.mob", records);
    /* a whole room, as write_room writes one: the room editor loads it */
    ScratchWorld::write("world/wld/13.wld", "#1350\nA test room~\nIt is empty.\n~\n0 0 0 0\nS\n#99999\n$~\n");
    ScratchWorld::write("world/scr/13.scr", "#99999\n");
}

/* ---- refusals: each leaves the builder not shaping ---- */

TEST(ShapeCopyRefuse, RefusesWhileShaping)
{
    Builder builder(LEVEL_GOD);
    shape_object busy {};
    busy.act = SHAPE_OBJECTS;
    builder.ch.temp = &busy;
    EXPECT_TRUE(has(builder.shape("copy obj 1350 1351"), "You are already shaping something. Free it first.\n\r"));
    EXPECT_TRUE(has(builder.shape("reset obj 1350"), "You are already shaping something. Free it first.\n\r"));
    builder.ch.temp = nullptr;
}

TEST(ShapeCopyRefuse, RefusesBadUsage)
{
    Builder builder(LEVEL_GOD);
    for (const char* text : { "copy", "copy obj", "copy obj 1350", "copy obj 1350 x", "copy obj a 1351" })
        EXPECT_TRUE(has(builder.shape(text), "Usage: shape copy <obj|mob|room|script> <from> <to>\n\r")) << text;
    for (const char* text : { "reset", "reset obj", "reset obj x" })
        EXPECT_TRUE(has(builder.shape(text), "Usage: shape reset <obj|mob|room|script> <number>\n\r")) << text;
}

TEST(ShapeCopyRefuse, RefusesZoneAndProgram)
{
    Builder builder(LEVEL_GRGOD);
    for (const char* text : { "copy zone 13 14", "copy program 1 2", "c z 13 14", "reset zone 13", "re prog 1" })
        EXPECT_TRUE(has(builder.shape(text), "Copy and reset work on obj, mob, room or script.\n\r")) << text;
}

TEST(ShapeCopyRefuse, MortalBuilderRoomsOnly)
{
    Builder builder(LEVEL_IMMORT);
    EXPECT_TRUE(has(builder.shape("copy obj 1350 1351"), "You are permitted to shape rooms only.\n\r"));
    EXPECT_TRUE(has(builder.shape("reset mob 1350"), "You are permitted to shape rooms only.\n\r"));
}

TEST(ShapeCopyRefuse, RefusesSameNumber)
{
    Builder builder(LEVEL_GOD);
    EXPECT_TRUE(has(builder.shape("copy obj 1350 1350"), "Source and target are the same.\n\r"));
}

TEST(ShapeCopyRefuse, RefusesMissingSource)
{
    ScratchWorld world;
    write_zone_13_records();
    ScopedZones zones;
    ScopedScriptTable no_scripts({});
    Builder builder(LEVEL_GOD);
    EXPECT_TRUE(has(builder.shape("copy obj 1351 1352"), "There is no obj 1351.\n\r"));
    EXPECT_TRUE(has(builder.shape("copy mob 1351 1352"), "There is no mob 1351.\n\r"));
    EXPECT_TRUE(has(builder.shape("copy room 1351 1352"), "There is no room 1351.\n\r"));
    EXPECT_TRUE(has(builder.shape("copy script 1351 1352"), "There is no script 1351.\n\r"));
    EXPECT_TRUE(has(builder.shape("copy obj 1451 1352"), "There is no obj 1451.\n\r")) << "no file";
}

TEST(ShapeCopyRefuse, ResetRefusesMissingNumber)
{
    ScratchWorld world;
    write_zone_13_records();
    ScopedZones zones;
    ScopedScriptTable no_scripts({});
    Builder builder(LEVEL_GOD);
    EXPECT_TRUE(has(builder.shape("reset obj 1351"), "There is no obj 1351 to reset.\n\r"));
    EXPECT_TRUE(has(builder.shape("reset script 1350"), "There is no script 1350 to reset.\n\r"));
}

TEST(ShapeCopyRefuse, RefusesMissingTargetFile)
{
    ScratchWorld world;
    write_zone_13_records();
    ScopedZones zones;
    Builder builder(LEVEL_GOD);
    EXPECT_TRUE(has(builder.shape("copy obj 1350 1550"), "There is no file for obj 1550.\n\r"));
}

TEST(ShapeCopyRefuse, RefusesTargetWithoutRights)
{
    ScratchWorld world;
    write_zone_13_records();
    ScratchWorld::write("world/obj/14.obj", "#1450\nsecond~\n#99999\n$~\n");
    ScopedZones zones;
    Builder builder(LEVEL_GOD);
    const std::string out = builder.shape("copy obj 1350 1450");
    EXPECT_TRUE(has(out, "You're not authorized to do this.\n\r")) << out;
    EXPECT_TRUE(has(builder.shape("reset obj 1450"), "You're not authorized to do this.\n\r"));
}

TEST(ShapeCopyRefuse, RoomShorthandStillMeansRoom)
{
    ScratchWorld world;
    write_zone_13_records();
    ScopedZones zones;
    Builder builder(LEVEL_GOD);
    for (const char* text : { "r 1350", "ro 1350" }) {
        builder.shape(text);
        ASSERT_NE(builder.ch.temp, nullptr) << text;
        EXPECT_EQ(*static_cast<sh_int*>(builder.ch.temp), SHAPE_ROOMS) << text;
        free_room(&builder.ch);
    }
    EXPECT_TRUE(has(builder.shape("re obj 1351"), "There is no obj 1351 to reset.\n\r"));
}

} // namespace
