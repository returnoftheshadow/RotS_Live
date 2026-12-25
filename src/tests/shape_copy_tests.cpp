/* shape copy and shape reset (docs/superpowers/specs/2026-12-15-shape-copy-reset-design.md).
 *
 * Each command writes exactly one record, the one it is aimed at, through the
 * editors' own load, save and implement.  These tests run the commands
 * against small world files in a temporary directory.
 */
#include "../db.h"
#include "../game_boot_options.h"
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

using rots::boot_options::OptionId;
using rots::boot_options::TextOptionId;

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
        m_descriptor.bufspace = SMALL_BUFSIZE - 1;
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
        game_boot_options.set_running_for_tests(OptionId::SHAPE_COPY, 1); /* turned on, as on the test port */
        ch.desc = m_descriptor.get();
        m_descriptor.get()->character = &ch;
    }
    ~Builder()
    {
        game_boot_options.set_running_for_tests(OptionId::SHAPE_COPY, spec_for(OptionId::SHAPE_COPY).default_value);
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

    /* What the builder was sent since the last command. */
    std::string shape_output() { return m_descriptor.take(); }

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

TEST(ShapeCopyRefuse, RefusesEverythingUntilTurnedOn)
{
    Builder builder(LEVEL_IMPL);
    game_boot_options.set_running_for_tests(OptionId::SHAPE_COPY, 0);
    for (const char* text : { "copy obj 1350 1351", "reset obj 1350", "copy", "reset zone 13" })
        EXPECT_EQ(builder.shape(text), "Copy and reset are off on this port (gameoptions shape_copy).\n\r") << text;
    EXPECT_EQ(builder.ch.temp, nullptr);
    EXPECT_EQ(spec_for(OptionId::SHAPE_COPY).default_value, 0) << "off unless a port turns it on";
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
    EXPECT_EQ(out, "You're not authorized to do this.\n\r") << "no limited-permission line: copy has no limited mode";
    EXPECT_EQ(builder.shape("reset obj 1450"), "You're not authorized to do this.\n\r");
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

/* ================================================================ copy */

#include "../object_text.h"

int replace_object(struct char_data* ch, char* arg);
void free_object(struct char_data* ch);
int replace_proto(struct char_data* ch, char* arg);
void free_proto(struct char_data* ch);
int replace_room(const struct char_data* ch, const char* arg);
void free_script(struct char_data* ch);
extern struct index_data* obj_index;
extern struct obj_data* obj_proto;
extern int top_of_objt;
extern int top_of_world;
extern struct index_data* mob_index;
extern int top_of_mobt;
extern struct char_data* mob_proto;
extern int* mobile_program_zone;
extern int num_of_programs;

namespace {

/* Every kind's files for zones 13 and 14, holding no records yet. */
void write_empty_zones()
{
    for (const char* path : { "world/obj/13.obj", "world/obj/14.obj", "world/mob/13.mob", "world/mob/14.mob",
             "world/wld/13.wld", "world/wld/14.wld", "world/scr/13.scr", "world/scr/14.scr" })
        ScratchWorld::write(path, "#99999\n$~\n");
}

/* Saves a record through the editor itself, so the files hold what the game writes. */
void save_object(Builder& builder, int vnum, const char* short_description, int version, int type = -1)
{
    builder.shape(("obj " + std::to_string(vnum)).c_str());
    ASSERT_NE(builder.ch.temp, nullptr);
    obj_data* object = SHAPE_OBJECT(&builder.ch)->object;
    RELEASE(object->short_description);
    object->short_description = str_dup(short_description);
    object->obj_flags.version = version;
    if (type >= 0)
        object->obj_flags.type_flag = type;
    char nothing[] = "";
    ASSERT_GE(replace_object(&builder.ch, nothing), 0);
    free_object(&builder.ch);
}

void save_mob(Builder& builder, int vnum, const char* short_description)
{
    builder.shape(("mob " + std::to_string(vnum)).c_str());
    ASSERT_NE(builder.ch.temp, nullptr);
    char_data* mob = SHAPE_PROTO(&builder.ch)->proto;
    RELEASE(mob->player.short_descr);
    mob->player.short_descr = str_dup(short_description);
    char nothing[] = "";
    ASSERT_GE(replace_proto(&builder.ch, nothing), 0);
    free_proto(&builder.ch);
}

void save_room(Builder& builder, int vnum, const char* name)
{
    builder.shape(("room " + std::to_string(vnum)).c_str());
    ASSERT_NE(builder.ch.temp, nullptr);
    room_data* room = SHAPE_ROOM(&builder.ch)->room;
    RELEASE(room->name);
    room->name = str_dup(name);
    ASSERT_GE(replace_room(&builder.ch, ""), 0);
    free_room(&builder.ch);
}

/* What the object editor reads back for `vnum`: its short description and version. */
std::pair<std::string, int> read_object(Builder& builder, int vnum)
{
    builder.shape(("obj " + std::to_string(vnum)).c_str());
    if (!builder.ch.temp)
        return { "", 0 };
    const obj_data* object = SHAPE_OBJECT(&builder.ch)->object;
    std::pair<std::string, int> found { object->short_description, object->obj_flags.version };
    free_object(&builder.ch);
    return found;
}

std::string read_mob(Builder& builder, int vnum)
{
    builder.shape(("mob " + std::to_string(vnum)).c_str());
    if (!builder.ch.temp)
        return "";
    std::string found = SHAPE_PROTO(&builder.ch)->proto->player.short_descr;
    free_proto(&builder.ch);
    return found;
}

std::string read_room(Builder& builder, int vnum)
{
    builder.shape(("room " + std::to_string(vnum)).c_str());
    if (!builder.ch.temp)
        return "";
    std::string found = SHAPE_ROOM(&builder.ch)->room->name;
    free_room(&builder.ch);
    return found;
}

/* Types the builder's answer to a confirm prompt, the way the interpreter hands it over. */
std::string answer(Builder& builder, const char* typed)
{
    std::string line = typed;
    shape_center(&builder.ch, &line[0]);
    return builder.shape_output();
}

/* Every line of `text` fits a 79-column screen. */
void expect_lines_fit(const std::string& text)
{
    size_t start = 0;
    while (start < text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string::npos)
            end = text.size();
        std::string line = text.substr(start, end - start);
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (!line.empty() && line.front() == '\r')
            line.erase(0, 1);
        EXPECT_LE(line.size(), 78u) << line;
        start = end + 1;
    }
}

/* Captures what the game writes to its log (stderr) while it lives. */
class CapturedLog {
public:
    CapturedLog()
    {
        fflush(stderr);
        m_saved = dup(fileno(stderr));
        m_file = tmpfile();
        dup2(fileno(m_file), fileno(stderr));
    }
    ~CapturedLog()
    {
        fflush(stderr);
        dup2(m_saved, fileno(stderr));
        close(m_saved);
        fclose(m_file);
    }
    CapturedLog(const CapturedLog&) = delete;
    CapturedLog& operator=(const CapturedLog&) = delete;
    std::string text()
    {
        fflush(stderr);
        std::string all;
        rewind(m_file);
        char chunk[512];
        size_t got;
        while ((got = fread(chunk, 1, sizeof(chunk), m_file)) > 0)
            all.append(chunk, got);
        return all;
    }

private:
    int m_saved;
    FILE* m_file;
};

/* A running game with nothing numbered in it: the game's lookups read the first entry of each
 * table, so each holds one entry numbered 0. */
class ScopedEmptyGame {
public:
    ScopedEmptyGame()
        : m_obj_index(obj_index)
        , m_top_objt(top_of_objt)
        , m_mob_index(mob_index)
        , m_top_mobt(top_of_mobt)
        , m_top_world(top_of_world)
        , m_room_number(::world[0].number)
        , m_programs(mobile_program_zone)
        , m_num_programs(num_of_programs)
    {
        obj_index = &m_obj_entry;
        top_of_objt = 0;
        mob_index = &m_mob_entry;
        top_of_mobt = 0;
        top_of_world = 0;
        ::world[0].number = 0;
        mobile_program_zone = &m_program_zone;
        num_of_programs = 0;
    }
    ~ScopedEmptyGame()
    {
        obj_index = m_obj_index;
        top_of_objt = m_top_objt;
        mob_index = m_mob_index;
        top_of_mobt = m_top_mobt;
        top_of_world = m_top_world;
        ::world[0].number = m_room_number;
        mobile_program_zone = m_programs;
        num_of_programs = m_num_programs;
    }
    ScopedEmptyGame(const ScopedEmptyGame&) = delete;
    ScopedEmptyGame& operator=(const ScopedEmptyGame&) = delete;

private:
    index_data m_obj_entry {};
    index_data m_mob_entry {};
    index_data* m_obj_index;
    int m_top_objt;
    index_data* m_mob_index;
    int m_top_mobt;
    int m_top_world;
    int m_room_number;
    int m_program_zone = -1; /* no mudlle program numbered anything */
    int* m_programs;
    int m_num_programs;
};

/* The live_lib game option is one value for the whole test program: empty on both sides. */
struct ScopedLiveLib {
    ScopedLiveLib() { game_boot_options.set_running_for_tests(TextOptionId::LIVE_LIB, ""); }
    ~ScopedLiveLib() { game_boot_options.set_running_for_tests(TextOptionId::LIVE_LIB, ""); }
};

/* A world with empty zone 13 and 14 files, a builder allowed everywhere, and no scripts. */
struct CopyWorld {
    ScopedLiveLib live_lib;
    ScratchWorld files;
    ScopedEmptyGame game;
    ScopedZones zones;
    ScopedScriptTable scripts { {} };
    Builder builder { LEVEL_GRGOD };
    CopyWorld() { write_empty_zones(); }
};

/* ---- objects ---- */

TEST(ShapeCopyObject, ToNewNumberWritesTheTargetAtVersionZero)
{
    CopyWorld world;
    save_object(world.builder, 1350, "a long sword", 3);

    const std::string prompt = world.builder.shape("copy obj 1350 1452");
    EXPECT_TRUE(has(prompt, "Copy object 1350 (a long sword) to new object 1452?")) << prompt;
    EXPECT_TRUE(has(prompt, "after the next reboot")) << prompt;
    EXPECT_FALSE(has(prompt, "WARNING")) << prompt;
    expect_lines_fit(prompt);
    ASSERT_TRUE(shape_copy_pending(&world.builder.ch));

    const std::string done = answer(world.builder, "yes");
    EXPECT_TRUE(has(done, "Copied obj 1350 to 1452.")) << done;
    EXPECT_EQ(world.builder.ch.temp, nullptr);
    EXPECT_EQ(read_object(world.builder, 1452), std::make_pair(std::string("a long sword"), 0));
    EXPECT_EQ(read_object(world.builder, 1350), std::make_pair(std::string("a long sword"), 3)) << "source untouched";
}

TEST(ShapeCopyObject, OverAnExistingObjectBumpsTheTargetsVersion)
{
    CopyWorld world;
    save_object(world.builder, 1350, "a long sword", 7);
    save_object(world.builder, 1360, "a rusty dagger", 3);
    save_object(world.builder, 1361, "a bent nail", -3);

    const std::string prompt = world.builder.shape("copy obj 1350 1360");
    EXPECT_TRUE(has(prompt, "Copy object 1350 (a long sword) over object 1360 (a rusty dagger)?")) << prompt;
    EXPECT_TRUE(has(prompt, "WARNING: every copy players own")) << prompt;
    EXPECT_TRUE(has(prompt, "becomes the copied")) << prompt;
    expect_lines_fit(prompt);
    answer(world.builder, "yes");
    EXPECT_EQ(read_object(world.builder, 1360), std::make_pair(std::string("a long sword"), 4));

    world.builder.shape("copy obj 1350 1361");
    answer(world.builder, "yes");
    EXPECT_EQ(read_object(world.builder, 1361), std::make_pair(std::string("a long sword"), 4)) << "off -3 bumps to 4";
}

TEST(ShapeCopyObject, AcrossZonesWritesTheTargetFileOnly)
{
    CopyWorld world;
    save_object(world.builder, 1350, "a long sword", 0);
    const std::string source_before = ScratchWorld::read("world/obj/13.obj");

    world.builder.shape("copy obj 1350 1452");
    answer(world.builder, "yes");

    EXPECT_EQ(ScratchWorld::read("world/obj/13.obj"), source_before);
    EXPECT_TRUE(has(ScratchWorld::read("world/obj/14.obj"), "#1452"));
    EXPECT_TRUE(has(ScratchWorld::read("world/obj/oldobjs/14.obj"), "#99999")) << "the backup of the target file";
}

TEST(ShapeCopyObject, AnyAnswerButYesCancelsAndFrees)
{
    CopyWorld world;
    save_object(world.builder, 1350, "a long sword", 0);
    const std::string before = ScratchWorld::read("world/obj/14.obj");
    const sh_int position = world.builder.ch.specials.position;
    CapturedLog log;

    for (const char* typed : { "no", "y", "", "yes please", "look" }) {
        world.builder.shape("copy obj 1350 1452");
        const std::string out = answer(world.builder, typed);
        EXPECT_TRUE(has(out, "Copy cancelled.")) << typed << ": " << out;
        EXPECT_EQ(world.builder.ch.temp, nullptr) << typed;
        EXPECT_EQ(world.builder.ch.specials.position, position) << typed;
    }
    EXPECT_EQ(ScratchWorld::read("world/obj/14.obj"), before);
    EXPECT_FALSE(has(log.text(), "(GC)"));

    for (const char* typed : { "YES", " yes " }) {
        world.builder.shape("copy obj 1350 1452");
        EXPECT_TRUE(has(answer(world.builder, typed), "Copied obj 1350 to 1452.")) << typed;
    }
}

TEST(ShapeCopyObject, AFailedSaveStillFrees)
{
    CopyWorld world;
    save_object(world.builder, 1350, "a long sword", 0);
    CapturedLog log;

    world.builder.shape("copy obj 1350 1452");
    ASSERT_EQ(rename("world/obj/oldobjs", "world/obj/gone"), 0); /* the backup cannot be written */
    const std::string out = answer(world.builder, "yes");

    EXPECT_TRUE(has(out, "Not copied.")) << out;
    EXPECT_EQ(world.builder.ch.temp, nullptr);
    EXPECT_FALSE(has(log.text(), "(GC)"));
}

TEST(ShapeCopyObject, LogsAGCLineOnYesOnly)
{
    CopyWorld world;
    save_object(world.builder, 1350, "a long sword", 0);
    CapturedLog log;

    world.builder.shape("copy obj 1350 1452");
    answer(world.builder, "no");
    EXPECT_FALSE(has(log.text(), "(GC)"));
    world.builder.shape("copy obj 1350 1452");
    answer(world.builder, "yes");
    EXPECT_TRUE(has(log.text(), "(GC) shape copy: obj 1350 -> 1452 by Builder")) << log.text();
}

/* ---- mobs, rooms, scripts: the file ---- */

TEST(ShapeCopyMob, CopiesIntoTheTargetFileWithTheShortWarning)
{
    CopyWorld world;
    save_mob(world.builder, 1350, "a cave troll");
    save_mob(world.builder, 1460, "a goblin");

    const std::string prompt = world.builder.shape("copy mob 1350 1460");
    EXPECT_TRUE(has(prompt, "Copy mob 1350 (a cave troll) over mob 1460 (a goblin)?")) << prompt;
    EXPECT_FALSE(has(prompt, "WARNING")) << prompt;
    expect_lines_fit(prompt);
    answer(world.builder, "yes");

    EXPECT_EQ(read_mob(world.builder, 1460), "a cave troll");
    EXPECT_EQ(read_mob(world.builder, 1350), "a cave troll");
}

TEST(ShapeCopyRoom, CopiesIntoTheTargetFile)
{
    CopyWorld world;
    save_room(world.builder, 1350, "A dark cave");

    world.builder.shape("copy room 1350 1452");
    answer(world.builder, "yes");

    EXPECT_EQ(read_room(world.builder, 1452), "A dark cave");
}

/* A running script of one say command. */
script_head running_script(int number, const char* name, const char* said)
{
    script_data* command = nullptr;
    CREATE1(command, script_data);
    command->number = 1;
    command->command_type = SCRIPT_DO_SAY;
    command->text = str_dup(said);
    script_head head {};
    head.number = number;
    head.name = str_dup(name);
    head.description = str_dup("");
    head.script = command;
    return head;
}

TEST(ShapeCopyScript, CopiesTheRunningScriptIntoTheGameAndTheFile)
{
    CopyWorld world;
    ScopedScriptTable scripts({ running_script(1350, "greeter", "Hello."), running_script(1360, "broken", "Oops.") });

    const std::string prompt = world.builder.shape("copy script 1350 1360");
    EXPECT_TRUE(has(prompt, "Copy script 1350 (greeter) over script 1360 (broken)?")) << prompt;
    answer(world.builder, "yes");

    ASSERT_NE(script_table[1].script, nullptr);
    EXPECT_STREQ(script_table[1].script->text, "Hello.") << "the running target now runs the copy";
    EXPECT_STREQ(script_table[0].script->text, "Hello.") << "source untouched";
    EXPECT_TRUE(has(ScratchWorld::read("world/scr/13.scr"), "Hello.")) << ScratchWorld::read("world/scr/13.scr");
}

TEST(ShapeCopyScript, AScriptSavedButNotInTheGameIsNotCalledNew)
{
    CopyWorld world;
    ScopedScriptTable scripts({ running_script(1350, "greeter", "Hello.") });
    world.builder.shape("copy script 1350 1360");
    answer(world.builder, "yes");

    const std::string waiting = world.builder.shape("copy script 1350 1360");
    EXPECT_TRUE(has(waiting, "over script 1360 (saved, but not in the game yet)?")) << waiting;
    EXPECT_TRUE(has(waiting, "It appears in game after the next reboot.")) << waiting;
    EXPECT_FALSE(has(waiting, "new script")) << waiting;
    expect_lines_fit(waiting);
    answer(world.builder, "no");

    const std::string fresh = world.builder.shape("copy script 1350 1361");
    EXPECT_TRUE(has(fresh, "to new script 1361?")) << fresh;
    answer(world.builder, "no");
}

TEST(ShapeCopyScript, AScriptSavedButNotInTheGameCanBeReset)
{
    CopyWorld world;
    ScopedScriptTable scripts({ running_script(1350, "greeter", "Hello.") });
    world.builder.shape("copy script 1350 1360");
    answer(world.builder, "yes");
    ASSERT_TRUE(has(ScratchWorld::read("world/scr/13.scr"), "Hello.")) << "only 1350 is running, from memory";

    const std::string prompt = world.builder.shape("reset script 1360");
    EXPECT_TRUE(has(prompt, "Reset script 1360 (saved, but not in the game yet) to a blank script?")) << prompt;
    EXPECT_TRUE(has(prompt, "It appears in game after the next reboot.")) << prompt;
    const std::string done = answer(world.builder, "yes");
    EXPECT_TRUE(has(done, "Reset script 1360. It appears in game after the next reboot.")) << done;
    EXPECT_FALSE(has(ScratchWorld::read("world/scr/13.scr"), "Hello.")) << ScratchWorld::read("world/scr/13.scr");

    EXPECT_TRUE(has(world.builder.shape("reset script 1361"), "There is no script 1361 to reset.")) << "in neither";
}

/* ---- the running game ---- */

/* Objects 1350 and 1360 in the game, as boot leaves them. */
class ScopedObjects {
public:
    ScopedObjects()
        : m_index(obj_index)
        , m_proto(obj_proto)
        , m_top(top_of_objt)
    {
        obj_index = new index_data[2] {};
        obj_proto = new obj_data[2] {};
        top_of_objt = 1;
        init(0, 1350, "a long sword");
        init(1, 1360, "a rusty dagger");
    }
    ~ScopedObjects()
    {
        delete[] obj_proto;
        delete[] obj_index;
        obj_index = m_index;
        obj_proto = m_proto;
        top_of_objt = m_top;
    }
    ScopedObjects(const ScopedObjects&) = delete;
    ScopedObjects& operator=(const ScopedObjects&) = delete;

private:
    static void init(int index, int virt, const char* short_description)
    {
        obj_index[index].virt = virt;
        clear_object(&obj_proto[index]);
        object_text::fields text;
        text.name = "thing";
        text.short_description = short_description;
        text.description = short_description;
        text.action_description = "";
        obj_proto[index].set_text(create_object_text(std::move(text)));
        obj_proto[index].item_number = index;
    }
    index_data* m_index;
    obj_data* m_proto;
    int m_top;
};

TEST(ShapeCopyObject, OverAnObjectInTheGameUpdatesThatPrototypeOnly)
{
    CopyWorld world;
    save_object(world.builder, 1350, "a long sword", 0);
    save_object(world.builder, 1360, "a rusty dagger", 2);
    ScopedObjects objects;

    world.builder.shape("copy obj 1350 1360");
    answer(world.builder, "yes");

    EXPECT_STREQ(obj_proto[1].short_description, "a long sword");
    EXPECT_EQ(obj_proto[1].obj_flags.version, 3);
    EXPECT_STREQ(obj_proto[0].short_description, "a long sword") << "source prototype untouched";
}

TEST(ShapeCopyRoom, OverARoomInTheGameUpdatesThatRoom)
{
    CopyWorld world;
    save_room(world.builder, 1350, "A dark cave");
    save_room(world.builder, 1360, "A meadow");
    const room_data saved_room = ::world[0];
    const int saved_top = top_of_world;
    top_of_world = 0;
    room_data& live = ::world[0];
    live.number = 1360;
    live.name = str_dup("A meadow");
    live.description = str_dup("Grass.\n\r");
    live.ex_description = nullptr;
    live.affected = nullptr;
    for (int direction = 0; direction < NUM_OF_DIRS; direction++)
        live.dir_option[direction] = nullptr;

    const std::string prompt = world.builder.shape("copy room 1350 1360");
    EXPECT_TRUE(has(prompt, "The room in the game changes at once.")) << prompt;
    answer(world.builder, "yes");

    EXPECT_STREQ(live.name, "A dark cave");
    top_of_world = saved_top;
    ::world[0] = saved_room;
}

/* Mobs 1350 and 1460 in the game, as boot leaves them. */
class ScopedMobs {
public:
    ScopedMobs()
        : m_index(mob_index)
        , m_proto(mob_proto)
        , m_top(top_of_mobt)
    {
        mob_index = new index_data[2] {};
        mob_proto = new char_data[2] {};
        top_of_mobt = 1;
        init(0, 1350, "a cave troll");
        init(1, 1460, "a goblin");
    }
    ~ScopedMobs()
    {
        delete[] mob_proto;
        delete[] mob_index;
        mob_index = m_index;
        mob_proto = m_proto;
        top_of_mobt = m_top;
    }
    ScopedMobs(const ScopedMobs&) = delete;
    ScopedMobs& operator=(const ScopedMobs&) = delete;

private:
    static void init(int index, int virt, const char* short_description)
    {
        mob_index[index].virt = virt;
        mob_proto[index].nr = index;
        mob_proto[index].player.short_descr = str_dup(short_description);
    }
    index_data* m_index;
    char_data* m_proto;
    int m_top;
};

TEST(ShapeCopyMob, OverAMobInTheGameUpdatesThatPrototypeOnly)
{
    CopyWorld world;
    save_mob(world.builder, 1350, "a cave troll");
    save_mob(world.builder, 1460, "a goblin");
    ScopedMobs mobs;

    const std::string prompt = world.builder.shape("copy mob 1350 1460");
    EXPECT_TRUE(has(prompt, "Mobs already in the world keep the old version until they load again.")) << prompt;
    answer(world.builder, "yes");

    EXPECT_STREQ(mob_proto[1].player.short_descr, "a cave troll");
    EXPECT_STREQ(mob_proto[0].player.short_descr, "a cave troll") << "source prototype untouched";
    EXPECT_EQ(mob_proto[1].nr, 1);
}

/* The save reports the mob's option problems; the in-game update must not repeat them (as /done). */
TEST(ShapeCopyMob, OptionProblemsAreReportedOnce)
{
    CopyWorld world;
    save_mob(world.builder, 1350, "a cave troll");
    save_mob(world.builder, 1460, "a goblin");
    world.builder.shape("mob 1350");
    ASSERT_NE(world.builder.ch.temp, nullptr);
    SHAPE_PROTO(&world.builder.ch)->proto->specials.mob_options = str_dup("walkr_type=path\n\r");
    char nothing[] = "";
    ASSERT_GE(replace_proto(&world.builder.ch, nothing), 0);
    free_proto(&world.builder.ch);
    world.builder.shape_output();
    ScopedMobs mobs;

    world.builder.shape("copy mob 1350 1460");
    const std::string done = answer(world.builder, "yes");
    const size_t first = done.find("unknown setting");
    ASSERT_NE(first, std::string::npos) << done;
    EXPECT_EQ(done.find("unknown setting", first + 1), std::string::npos) << done;
}

/* The game keeps its own death cries: the copy's session frees its own when it ends. */
TEST(ShapeCopyMob, TheGameKeepsItsOwnDeathCries)
{
    CopyWorld world;
    save_mob(world.builder, 1350, "a cave troll");
    save_mob(world.builder, 1460, "a goblin");
    world.builder.shape("mob 1350");
    ASSERT_NE(world.builder.ch.temp, nullptr);
    char_data* edited = SHAPE_PROTO(&world.builder.ch)->proto;
    RELEASE(edited->player.death_cry);
    RELEASE(edited->player.death_cry2);
    edited->player.death_cry = str_dup("$n falls with a roar.");
    edited->player.death_cry2 = str_dup("You hear a roar.");
    char nothing[] = "";
    ASSERT_GE(replace_proto(&world.builder.ch, nothing), 0);
    free_proto(&world.builder.ch);
    ScopedMobs mobs;

    world.builder.shape("copy mob 1350 1460");
    answer(world.builder, "yes");

    ASSERT_NE(mob_proto[1].player.death_cry, nullptr);
    EXPECT_STREQ(mob_proto[1].player.death_cry, "$n falls with a roar.");
    EXPECT_STREQ(mob_proto[1].player.death_cry2, "You hear a roar.");
}

/* ================================================================ reset */

TEST(ShapeReset, AnObjectBecomesAGizmoAndItsVersionBumps)
{
    CopyWorld world;
    save_object(world.builder, 1350, "a long sword", 3);

    const std::string prompt = world.builder.shape("reset obj 1350");
    EXPECT_TRUE(has(prompt, "Reset object 1350 (a long sword) to a blank gizmo?")) << prompt;
    EXPECT_TRUE(has(prompt, "WARNING: every copy players own")) << prompt;
    EXPECT_TRUE(has(prompt, "becomes this blank")) << prompt;
    expect_lines_fit(prompt);
    const std::string done = answer(world.builder, "yes");

    EXPECT_TRUE(has(done, "Reset obj 1350.")) << done;
    EXPECT_EQ(world.builder.ch.temp, nullptr);
    EXPECT_EQ(read_object(world.builder, 1350), std::make_pair(std::string("gizmo"), 4));
}

TEST(ShapeReset, AMobBecomesAGolem)
{
    CopyWorld world;
    save_mob(world.builder, 1350, "a cave troll");

    const std::string prompt = world.builder.shape("reset mob 1350");
    EXPECT_TRUE(has(prompt, "Reset mob 1350 (a cave troll) to a blank golem?")) << prompt;
    answer(world.builder, "yes");

    EXPECT_EQ(read_mob(world.builder, 1350), "golem");
}

TEST(ShapeReset, ARoomBecomesBlank)
{
    CopyWorld world;
    save_room(world.builder, 1350, "A dark cave");

    const std::string prompt = world.builder.shape("reset room 1350");
    EXPECT_TRUE(has(prompt, "Reset room 1350 (A dark cave) to a blank room?")) << prompt;
    answer(world.builder, "yes");

    const std::string file = ScratchWorld::read("world/wld/13.wld");
    EXPECT_TRUE(has(file, "#1350")) << file;
    EXPECT_FALSE(has(file, "A dark cave")) << file;
}

TEST(ShapeReset, AScriptBecomesBlankInTheGame)
{
    CopyWorld world;
    ScopedScriptTable scripts({ running_script(1350, "greeter", "Hello.") });

    const std::string prompt = world.builder.shape("reset script 1350");
    EXPECT_TRUE(has(prompt, "Reset script 1350 (greeter) to a blank script?")) << prompt;
    answer(world.builder, "yes");

    ASSERT_NE(script_table[0].script, nullptr);
    EXPECT_EQ(script_table[0].script->command_type, SCRIPT_COMMAND_NONE);
    EXPECT_EQ(script_table[0].script->next, nullptr);
    EXPECT_FALSE(has(ScratchWorld::read("world/scr/13.scr"), "Hello.")) << ScratchWorld::read("world/scr/13.scr");
}

TEST(ShapeReset, UpdatesTheObjectInTheGame)
{
    CopyWorld world;
    save_object(world.builder, 1350, "a long sword", 3);
    ScopedObjects objects;

    world.builder.shape("reset obj 1350");
    answer(world.builder, "yes");

    EXPECT_STREQ(obj_proto[0].short_description, "gizmo");
    EXPECT_EQ(obj_proto[0].obj_flags.version, 4);
}

TEST(ShapeReset, CancelLeavesTheFileUnchanged)
{
    CopyWorld world;
    save_object(world.builder, 1350, "a long sword", 3);
    const std::string before = ScratchWorld::read("world/obj/13.obj");
    CapturedLog log;

    world.builder.shape("reset obj 1350");
    EXPECT_TRUE(has(answer(world.builder, "no"), "Reset cancelled."));

    EXPECT_EQ(world.builder.ch.temp, nullptr);
    EXPECT_EQ(ScratchWorld::read("world/obj/13.obj"), before);
    EXPECT_FALSE(has(log.text(), "(GC)"));
}

TEST(ShapeReset, LogsAGCLineOnYes)
{
    CopyWorld world;
    save_mob(world.builder, 1350, "a cave troll");
    CapturedLog log;

    world.builder.shape("reset mob 1350");
    answer(world.builder, "yes");

    EXPECT_TRUE(has(log.text(), "(GC) shape reset: mob 1350 by Builder")) << log.text();
}

/* load_script's blank script for a number the game does not run, which reset builds too. */
TEST(ShapeReset, LoadingAScriptTheGameDoesNotRunStillBuildsABlankOne)
{
    CopyWorld world;

    world.builder.shape("script 1399");
    ASSERT_NE(world.builder.ch.temp, nullptr);
    const shape_script* session = SHAPE_SCRIPT(&world.builder.ch);
    EXPECT_EQ(session->number, 1399);
    EXPECT_EQ(session->index_pos, -1);
    EXPECT_EQ(session->name, nullptr);
    ASSERT_NE(session->root, nullptr);
    EXPECT_EQ(session->root->command_type, SCRIPT_COMMAND_NONE);
    EXPECT_EQ(session->root->number, 1);
    free_script(&world.builder.ch);
}

/* ================================================================ review fixes */

/* The game drops a script's name and description only when the editor sends new ones. */
TEST(ShapeReset, AScriptsNameAndDescriptionGoInTheGameToo)
{
    CopyWorld world;
    ScopedScriptTable scripts({ running_script(1350, "greeter", "Hello.") });

    world.builder.shape("reset script 1350");
    answer(world.builder, "yes");

    ASSERT_NE(script_table[0].name, nullptr);
    EXPECT_STREQ(script_table[0].name, "");
    ASSERT_NE(script_table[0].description, nullptr);
    EXPECT_STREQ(script_table[0].description, "");
}

/* A builder who was resting is resting again after answering, whatever the answer. */
TEST(ShapeCopyObject, TheBuildersPositionComesBackAfterTheAnswer)
{
    CopyWorld world;
    save_object(world.builder, 1350, "a long sword", 0);
    save_room(world.builder, 1350, "A dark cave");

    for (const char* command : { "copy obj 1350 1452", "reset obj 1350", "copy room 1350 1452", "reset room 1350" })
        for (const char* typed : { "yes", "no" }) {
            world.builder.ch.specials.position = POSITION_RESTING;
            world.builder.shape(command);
            EXPECT_EQ(world.builder.ch.specials.position, POSITION_SHAPING) << command;
            answer(world.builder, typed);
            EXPECT_EQ(world.builder.ch.specials.position, POSITION_RESTING) << command << " / " << typed;
        }
    world.builder.ch.specials.position = POSITION_STANDING;
}

/* ================================================================ second review round */

/* "Copied" only when the game took the copy too: a key cannot go over a base that has skins. */
TEST(ShapeCopyObject, ARefusedGameUpdateSaysItWaitsForTheReboot)
{
    CopyWorld world;
    save_object(world.builder, 1350, "a brass key", 0, ITEM_KEY);
    save_object(world.builder, 1360, "a rusty dagger", 2);
    ScopedObjects objects;

    world.builder.shape("copy obj 1350 1360");
    obj_proto[0].obj_flags.skin_base = 1360; /* 1360 gets a skin before the answer */
    const std::string done = answer(world.builder, "yes");

    EXPECT_TRUE(has(done, "Not implemented.")) << done;
    EXPECT_TRUE(has(done, "Copied obj 1350 to 1360. It appears in game after the next reboot.")) << done;
    EXPECT_STREQ(obj_proto[1].short_description, "a rusty dagger") << "the game kept the old object";
    obj_proto[0].obj_flags.skin_base = 0;
}

/* Records only in the file: the prompt says when they reach the game, not that they change now. */
TEST(ShapeCopyRoom, ARoomNotInTheGameWaitsForTheReboot)
{
    CopyWorld world;
    save_room(world.builder, 1350, "A dark cave");
    save_room(world.builder, 1360, "A meadow");

    for (const char* command : { "copy room 1350 1360", "reset room 1360" }) {
        const std::string prompt = world.builder.shape(command);
        EXPECT_FALSE(has(prompt, "changes at once")) << prompt;
        EXPECT_TRUE(has(prompt, "It appears in game after the next reboot.")) << prompt;
        answer(world.builder, "no");
    }
}

TEST(ShapeCopyMob, AMobNotInTheGameWaitsForTheReboot)
{
    CopyWorld world;
    save_mob(world.builder, 1350, "a cave troll");
    save_mob(world.builder, 1360, "a goblin");

    for (const char* command : { "copy mob 1350 1360", "reset mob 1360" }) {
        const std::string prompt = world.builder.shape(command);
        EXPECT_FALSE(has(prompt, "keep the old version")) << prompt;
        EXPECT_TRUE(has(prompt, "It appears in game after the next reboot.")) << prompt;
        answer(world.builder, "no");
    }
}

/* ---- versions against live's files ---- */

/* Points the live_lib option at a live tree inside the scratch world, holding a copy of
 * the scratch world's zone 13 and 14 object files as they are now. */
void copy_objects_to_live()
{
    for (const char* dir : { "live", "live/world", "live/world/obj" })
        mkdir(dir, 0755);
    game_boot_options.set_running_for_tests(TextOptionId::LIVE_LIB, "live");
    ScratchWorld::write("live/world/obj/13.obj", ScratchWorld::read("world/obj/13.obj"));
    ScratchWorld::write("live/world/obj/14.obj", ScratchWorld::read("world/obj/14.obj"));
}

TEST(ShapeCopyLive, TheSameVersionAsLiveBumps)
{
    CopyWorld world;
    save_object(world.builder, 1350, "a long sword", 0);
    save_object(world.builder, 1360, "a rusty dagger", 3);
    copy_objects_to_live();

    const std::string prompt = world.builder.shape("copy obj 1350 1360");
    EXPECT_TRUE(has(prompt, "Live has version 3; bumped to 4.")) << prompt;
    expect_lines_fit(prompt);
    answer(world.builder, "yes");
    EXPECT_EQ(read_object(world.builder, 1360).second, 4);
}

TEST(ShapeCopyLive, AlwaysOnePastLiveNeverMore)
{
    CopyWorld world;
    save_object(world.builder, 1350, "a long sword", 0);
    save_object(world.builder, 1360, "a rusty dagger", 3);
    copy_objects_to_live();
    save_object(world.builder, 1360, "a rusty dagger", 4);

    const std::string prompt = world.builder.shape("copy obj 1350 1360");
    EXPECT_TRUE(has(prompt, "Live has version 3, this has 4; no bump needed.")) << prompt;
    answer(world.builder, "yes");
    EXPECT_EQ(read_object(world.builder, 1360).second, 4);

    save_object(world.builder, 1360, "a rusty dagger", -4);
    const std::string off = world.builder.shape("copy obj 1350 1360");
    EXPECT_TRUE(has(off, "Live has version 3, this has 4 (off); set to 4.")) << off;
    answer(world.builder, "yes");
    EXPECT_EQ(read_object(world.builder, 1360).second, 4) << "turned back on, not bumped";

    save_object(world.builder, 1360, "a rusty dagger", 7); /* bumped on this port many times */
    const std::string over = world.builder.shape("copy obj 1350 1360");
    EXPECT_TRUE(has(over, "Live has version 3, this has 7; set to 4.")) << over;
    answer(world.builder, "yes");
    EXPECT_EQ(read_object(world.builder, 1360).second, 4) << "live needs 4, never more";
}

TEST(ShapeCopyLive, AheadOfAnOffVersionOnLiveCountsItsNumber)
{
    CopyWorld world;
    save_object(world.builder, 1350, "a long sword", 0);
    save_object(world.builder, 1360, "a rusty dagger", -3);
    copy_objects_to_live();

    const std::string prompt = world.builder.shape("copy obj 1350 1360");
    EXPECT_TRUE(has(prompt, "Live has version 3 (off); bumped to 4.")) << prompt;
    answer(world.builder, "yes");
    EXPECT_EQ(read_object(world.builder, 1360).second, 4);
}

TEST(ShapeCopyLive, NotOnLiveGoesToZero)
{
    CopyWorld world;
    save_object(world.builder, 1350, "a long sword", 0);
    copy_objects_to_live(); /* live has 1350 only */
    save_object(world.builder, 1360, "a rusty dagger", 5);

    const std::string prompt = world.builder.shape("copy obj 1350 1360");
    EXPECT_TRUE(has(prompt, "Not on live yet; no bump needed, version 0.")) << prompt;
    EXPECT_FALSE(has(prompt, "players' copies of")) << "live has no copies to refresh: " << prompt;
    expect_lines_fit(prompt);
    answer(world.builder, "yes");
    EXPECT_EQ(read_object(world.builder, 1360).second, 0);

    std::remove("live/world/obj/13.obj"); /* a zone live does not have yet */
    const std::string again = world.builder.shape("reset obj 1360");
    EXPECT_TRUE(has(again, "Not on live yet; no bump needed, version 0.")) << again;
    answer(world.builder, "no");

    const std::string fresh = world.builder.shape("copy obj 1350 1361");
    EXPECT_TRUE(has(fresh, "Not on live yet; no bump needed, version 0.")) << fresh;
    answer(world.builder, "no");
}

TEST(ShapeCopyLive, ANewNumberLiveHasBumpsPastLive)
{
    CopyWorld world;
    save_object(world.builder, 1350, "a long sword", 0);
    save_object(world.builder, 1452, "an old shield", 2);
    copy_objects_to_live();
    ScratchWorld::write("world/obj/14.obj", "#99999\n$~\n"); /* gone from builder's file */

    const std::string prompt = world.builder.shape("copy obj 1350 1452");
    EXPECT_TRUE(has(prompt, "to new object 1452?")) << prompt;
    EXPECT_TRUE(has(prompt, "Live has version 2; bumped to 3.")) << prompt;
    answer(world.builder, "yes");
    EXPECT_EQ(read_object(world.builder, 1452).second, 3);
}

TEST(ShapeCopyLive, ResetComparesWithLiveToo)
{
    CopyWorld world;
    save_object(world.builder, 1350, "a long sword", 3);
    copy_objects_to_live();

    const std::string same = world.builder.shape("reset obj 1350");
    EXPECT_TRUE(has(same, "Live has version 3; bumped to 4.")) << same;
    answer(world.builder, "yes");
    EXPECT_EQ(read_object(world.builder, 1350), std::make_pair(std::string("gizmo"), 4));

    const std::string ahead = world.builder.shape("reset obj 1350");
    EXPECT_TRUE(has(ahead, "Live has version 3, this has 4; no bump needed.")) << ahead;
    answer(world.builder, "yes");
    EXPECT_EQ(read_object(world.builder, 1350).second, 4);
}

/* The path is text, never a print format. */
TEST(ShapeCopyLive, APercentSignInLivesPathIsPlainText)
{
    CopyWorld world;
    save_object(world.builder, 1350, "a long sword", 0);
    save_object(world.builder, 1360, "a rusty dagger", 3);
    copy_objects_to_live();
    ASSERT_EQ(rename("live", "live%d%%"), 0);
    game_boot_options.set_running_for_tests(TextOptionId::LIVE_LIB, "live%d%%");

    const std::string prompt = world.builder.shape("copy obj 1350 1360");
    EXPECT_TRUE(has(prompt, "Live has version 3; bumped to 4.")) << prompt;
    answer(world.builder, "no");
}

TEST(ShapeCopyLive, UnsetOrUnreadableLiveBumpsAsBefore)
{
    CopyWorld world;
    save_object(world.builder, 1350, "a long sword", 0);
    save_object(world.builder, 1360, "a rusty dagger", 3);

    const std::string no_setting = world.builder.shape("copy obj 1350 1360");
    EXPECT_TRUE(has(no_setting, "Live was not checked (gameoptions live_lib is empty); bumped to 4.")) << no_setting;
    expect_lines_fit(no_setting);
    answer(world.builder, "yes");
    EXPECT_EQ(read_object(world.builder, 1360).second, 4);

    game_boot_options.set_running_for_tests(TextOptionId::LIVE_LIB, "no/such/dir");
    const std::string bad_path = world.builder.shape("copy obj 1350 1360");
    EXPECT_TRUE(has(bad_path, "Live's files could not be read; bumped to 5.")) << bad_path;
    answer(world.builder, "yes");
    EXPECT_EQ(read_object(world.builder, 1360).second, 5);

    const std::string fresh = world.builder.shape("copy obj 1350 1453");
    EXPECT_TRUE(has(fresh, "Live's files could not be read; version 0.")) << fresh;
    answer(world.builder, "no");
}

/* An upload can leave live's file short for a moment.  Wherever it stops, the prompt either
 * knows the version or says it could not read it: never "not on live", and the game stays up. */
TEST(ShapeCopyLive, AFileCutOffAnywhereIsNeverTakenForNotOnLive)
{
    CopyWorld world;
    save_object(world.builder, 1350, "a long sword", 0);
    save_object(world.builder, 1360, "a rusty dagger", 3);
    copy_objects_to_live();
    const std::string whole = ScratchWorld::read("live/world/obj/13.obj");
    ASSERT_GT(whole.size(), 50u);

    int known = 0, unreadable = 0;
    for (size_t length = 0; length <= whole.size(); length++) {
        ScratchWorld::write("live/world/obj/13.obj", whole.substr(0, length));
        const std::string prompt = world.builder.shape("copy obj 1350 1360");
        known += has(prompt, "Live has version 3; bumped to 4.");
        unreadable += has(prompt, "Live's files could not be read; bumped to 4.");
        EXPECT_EQ(static_cast<size_t>(known + unreadable), length + 1) << length << ": " << prompt;
        answer(world.builder, "no");
    }
    EXPECT_GT(known, 0);
    EXPECT_GT(unreadable, 50);
}

TEST(ShapeCopyLive, AFileThatWillNotOpenOrReadIsUnreadable)
{
    CopyWorld world;
    save_object(world.builder, 1350, "a long sword", 0);
    save_object(world.builder, 1360, "a rusty dagger", 3);
    copy_objects_to_live();

    std::remove("live/world/obj/13.obj");
    ASSERT_EQ(symlink("13.obj", "live/world/obj/13.obj"), 0); /* a link to itself: there, won't open */
    const std::string closed = world.builder.shape("copy obj 1350 1360");
    EXPECT_TRUE(has(closed, "Live's files could not be read; bumped to 4.")) << closed;
    answer(world.builder, "no");

    std::remove("live/world/obj/13.obj");
    ASSERT_EQ(mkdir("live/world/obj/13.obj", 0755), 0); /* opens, won't read */
    const std::string directory = world.builder.shape("copy obj 1350 1360");
    EXPECT_TRUE(has(directory, "Live's files could not be read; bumped to 4.")) << directory;
    answer(world.builder, "no");
}

/* A text line starting with '#' looks like a record; one that is not the zone's next number makes the
 * file unreadable rather than hiding the object from the lookup. */
TEST(ShapeCopyLive, ALineThatIsNotTheZonesNextRecordIsUnreadable)
{
    CopyWorld world;
    save_object(world.builder, 1340, "a long sword", 0);
    save_object(world.builder, 1350, "a rusty dagger", 3);
    copy_objects_to_live();
    const std::string whole = ScratchWorld::read("live/world/obj/13.obj");
    const size_t line = whole.find('\n', whole.find("#1340")) + 1;

    const std::string clean = world.builder.shape("copy obj 1340 1350");
    EXPECT_TRUE(has(clean, "Live has version 3; bumped to 4.")) << clean;
    answer(world.builder, "no");
    for (const char* stray :
        { "#2000 gold pieces\n\r", "#1310 is the old one\n\r", "#1399 in order\n\r", "#99999 the end?\n\r" }) {
        ScratchWorld::write("live/world/obj/13.obj", whole.substr(0, line) + stray + whole.substr(line));
        const std::string prompt = world.builder.shape("copy obj 1340 1350");
        EXPECT_TRUE(has(prompt, "Live's files could not be read; bumped to 4.")) << stray << prompt;
        answer(world.builder, "no");
    }
}

/* ---- skins: the version is the base's ---- */

/* Saves `vnum` as a skin of `base`, with `own` as the version on its own line. */
void save_skin(Builder& builder, int vnum, int base, int own)
{
    save_object(builder, vnum, "a gilded sword", own);
    const std::string path = "world/obj/" + std::to_string(vnum / 100) + ".obj";
    std::string text = ScratchWorld::read(path);
    const std::string level_end = " " + std::to_string(own) + "\n\r";
    const size_t at = text.find(level_end, text.find("#" + std::to_string(vnum)));
    ASSERT_NE(at, std::string::npos);
    text.replace(at, level_end.size(), " " + std::to_string(own) + " " + std::to_string(base) + " 0\n\r");
    ScratchWorld::write(path, text);
}

TEST(ShapeCopySkin, ACopiedSkinShowsAndSavesItsBasesVersion)
{
    CopyWorld world;
    save_object(world.builder, 1350, "a long sword", 0);
    save_skin(world.builder, 1355, 1350, 17);
    save_object(world.builder, 1360, "a rusty dagger", 3);
    copy_objects_to_live();
    ScopedObjects objects; /* 1350, the base, and 1360 */
    /* live has 1360 at 3 */
    const std::string off = world.builder.shape("copy obj 1355 1360");
    EXPECT_TRUE(has(off, "A skin of 1350: its version is always 1350's, now 0.")) << off;
    EXPECT_TRUE(has(off, "1350 has no version; bump it (/22 b) so live copies refresh.")) << off;
    EXPECT_FALSE(has(off, "bumped to")) << off;
    expect_lines_fit(off);
    answer(world.builder, "no");

    obj_proto[0].obj_flags.version = 3; /* what live's players already hold */
    const std::string same = world.builder.shape("copy obj 1355 1360");
    EXPECT_TRUE(has(same, "now 3.")) << same;
    EXPECT_TRUE(has(same, "Live has version 3 too; bump 1350 (/22 b) so live copies refresh.")) << same;
    expect_lines_fit(same);
    answer(world.builder, "no");

    /* One bump of the base would land on live's number: it takes two. */
    obj_proto[0].obj_flags.version = -2;
    const std::string twice_off = world.builder.shape("copy obj 1355 1360");
    EXPECT_TRUE(has(twice_off, "Live's copies of 1360 hold version 3, so 1350 needs version 4:")) << twice_off;
    EXPECT_TRUE(has(twice_off, "bump it twice (/22 b, /22 b) so they refresh.")) << twice_off;
    expect_lines_fit(twice_off);
    answer(world.builder, "no");
    obj_proto[0].obj_flags.version = 0;
    save_object(world.builder, 1360, "a rusty dagger", 1);
    copy_objects_to_live();
    const std::string twice_none = world.builder.shape("copy obj 1355 1360");
    EXPECT_TRUE(has(twice_none, "Live's copies of 1360 hold version 1, so 1350 needs version 2:")) << twice_none;
    EXPECT_TRUE(has(twice_none, "bump it twice (/22 b, /22 b) so they refresh.")) << twice_none;
    expect_lines_fit(twice_none);
    answer(world.builder, "no");
    obj_proto[0].obj_flags.version = 3;

    save_object(world.builder, 1360, "a rusty dagger", -3); /* turned off on live: copies still hold 3 */
    copy_objects_to_live();
    const std::string off_on_live = world.builder.shape("copy obj 1355 1360");
    EXPECT_TRUE(has(off_on_live, "Live has version 3 (off) too; bump 1350 (/22 b) so live copies refresh."))
        << off_on_live;
    expect_lines_fit(off_on_live);
    answer(world.builder, "no");

    const std::string fresh = world.builder.shape("copy obj 1355 1361");
    EXPECT_FALSE(has(fresh, "bump 1350")) << "not on live, nothing to refresh: " << fresh;
    answer(world.builder, "no");

    game_boot_options.set_running_for_tests(TextOptionId::LIVE_LIB, "");
    const std::string unchecked = world.builder.shape("copy obj 1355 1360");
    EXPECT_FALSE(has(unchecked, "bump")) << "live not checked: " << unchecked;
    answer(world.builder, "no");
    game_boot_options.set_running_for_tests(TextOptionId::LIVE_LIB, "live");

    obj_proto[0].obj_flags.version = 7;
    const std::string refreshes = world.builder.shape("copy obj 1355 1360");
    EXPECT_TRUE(has(refreshes, "now 7.")) << refreshes;
    EXPECT_FALSE(has(refreshes, "bump")) << refreshes;
    answer(world.builder, "yes");
    EXPECT_EQ(obj_proto[1].obj_flags.version, 7);
    EXPECT_EQ(read_object(world.builder, 1360).second, 7);
}

/* A key, a note or a skin over an object with skins would make them all plain at the next boot. */
TEST(ShapeCopySkin, NothingASkinCantHaveAsItsBaseIsCopiedOverOne)
{
    CopyWorld world;
    save_object(world.builder, 1350, "a long sword", 0);
    save_object(world.builder, 1352, "a brass key", 0, ITEM_KEY);
    save_object(world.builder, 1353, "a short note", 0, ITEM_NOTE);
    save_object(world.builder, 1354, "a plain axe", 0);
    save_skin(world.builder, 1355, 1350, 17);
    save_skin(world.builder, 1356, 1359, 18);
    save_object(world.builder, 1360, "a gilded sword", 0);
    ScopedObjects objects;
    const std::string before = ScratchWorld::read("world/obj/13.obj");

    EXPECT_TRUE(has(world.builder.shape("copy obj 1355 1350"), "An object can't be its own base.\n\r"))
        << "1355 is only in the file";
    EXPECT_EQ(world.builder.ch.temp, nullptr);

    obj_proto[1].obj_flags.skin_base = 1350; /* 1360 is a skin of 1350 in the game */
    const struct {
        const char* command;
        const char* refusal;
    } cases[] = {
        { "copy obj 1352 1350", "Obj 1350 has skins (1360); it can't become a key.\n\r" },
        { "copy obj 1353 1350", "Obj 1350 has skins (1360); it can't become a note.\n\r" },
        { "copy obj 1355 1350", "Obj 1350 has skins (1360); it can't become a skin.\n\r" },
        { "copy obj 1356 1350", "Obj 1350 has skins (1360); it can't become a skin.\n\r" },
    };
    for (const auto& refused : cases) {
        const std::string said = world.builder.shape(refused.command);
        EXPECT_TRUE(has(said, refused.refusal)) << said;
        EXPECT_FALSE(has(said, "Type 'yes'")) << said;
        EXPECT_EQ(world.builder.ch.temp, nullptr) << refused.command;
    }
    EXPECT_EQ(ScratchWorld::read("world/obj/13.obj"), before);

    for (const char* command : { "copy obj 1354 1350", "copy obj 1352 1360", "reset obj 1350" }) {
        EXPECT_TRUE(has(world.builder.shape(command), "Type 'yes'")) << command;
        answer(world.builder, "no");
    }
    obj_proto[1].obj_flags.skin_base = 0;
}

/* The skins of an object take its new stats, so the prompt names them. */
TEST(ShapeCopySkin, ThePromptNamesTheSkinsThatChangeToo)
{
    CopyWorld world;
    save_object(world.builder, 1350, "a long sword", 0);
    save_object(world.builder, 1354, "a plain axe", 0);
    ScopedObjects objects;
    const char* const skins = "\rIts skins change with it, players' copies too: 1360\n\r";

    for (const char* command : { "copy obj 1354 1350", "reset obj 1350" }) {
        const std::string none = world.builder.shape(command);
        EXPECT_FALSE(has(none, "Its skins")) << none;
        answer(world.builder, "no");

        obj_proto[1].obj_flags.skin_base = 1350;
        const std::string named = world.builder.shape(command);
        EXPECT_TRUE(has(named, skins)) << named;
        expect_lines_fit(named);
        answer(world.builder, "no");
        obj_proto[1].obj_flags.skin_base = 0;
    }
}

TEST(ShapeCopySkin, ASkinOnLiveCountsItsBasesVersion)
{
    CopyWorld world;
    save_object(world.builder, 1350, "a long sword", 5);
    save_object(world.builder, 1352, "a plain axe", 0);
    save_skin(world.builder, 1360, 1350, 2);
    copy_objects_to_live();
    ScopedObjects objects;
    obj_proto[0].obj_flags.version = 5;

    for (const char* command : { "copy obj 1352 1360", "reset obj 1360" }) {
        const std::string prompt = world.builder.shape(command);
        EXPECT_TRUE(has(prompt, "Live has version 5; bumped to 6.")) << prompt;
        answer(world.builder, "no");
    }

    /* A base boot would refuse leaves the skin its own number. */
    save_object(world.builder, 1350, "a brass key", 5, ITEM_KEY);
    copy_objects_to_live();
    const std::string key = world.builder.shape("copy obj 1352 1360");
    EXPECT_TRUE(has(key, "Live has version 2")) << key;
    answer(world.builder, "no");
}

/* Mobs, rooms and scripts carry no version: their prompts say nothing about live. */
TEST(ShapeCopyLive, OnlyObjectsShowAVersion)
{
    CopyWorld world;
    save_mob(world.builder, 1350, "a cave troll");
    const std::string prompt = world.builder.shape("copy mob 1350 1360");
    EXPECT_FALSE(has(prompt, "Live")) << prompt;
    answer(world.builder, "no");
}

/* A level 10 mob with hand-set stats, open in the editor. */
char_data* open_hand_set_mob(Builder& builder, bool norecalc)
{
    save_mob(builder, 1350, "a cave troll");
    builder.shape("mob 1350");
    if (!builder.ch.temp)
        return nullptr;
    char_data* mob = SHAPE_PROTO(&builder.ch)->proto;
    mob->player.level = 10;
    mob->points.OB = 77;
    mob->abilities.hit = 2000;
    if (norecalc)
        SET_BIT(mob->specials2.act, MOB_NORECALC);
    else
        REMOVE_BIT(mob->specials2.act, MOB_NORECALC);
    builder.shape_output();
    return mob;
}

/* NORECALC keeps hand-set stats: /recalculate says so and changes nothing until it is cleared. */
TEST(ShapeMobRecalculate, NorecalcKeepsHandSetStats)
{
    CopyWorld world;
    char_data* mob = open_hand_set_mob(world.builder, true);
    ASSERT_NE(mob, nullptr);

    const std::string refused = answer(world.builder, "recalculate");
    EXPECT_TRUE(has(refused, "so its stats were not changed.")) << refused;
    EXPECT_FALSE(has(refused, "to standard")) << refused;
    expect_lines_fit(refused);
    EXPECT_EQ(mob->points.OB, 77);
    EXPECT_EQ(mob->abilities.hit, 2000);

    answer(world.builder, "5");
    answer(world.builder, "m19");
    const std::string done = answer(world.builder, "recalculate");
    EXPECT_TRUE(has(done, "to standard")) << done;
    EXPECT_EQ(mob->points.OB, 40);
    EXPECT_EQ(mob->abilities.hit, 150);
    free_proto(&world.builder.ch);
}

TEST(ShapeMobRecalculate, ResetsAMobWithoutNorecalc)
{
    CopyWorld world;
    char_data* mob = open_hand_set_mob(world.builder, false);
    ASSERT_NE(mob, nullptr);
    const std::string done = answer(world.builder, "recalc");
    EXPECT_TRUE(has(done, "to standard")) << done;
    EXPECT_EQ(mob->points.OB, 40);
    free_proto(&world.builder.ch);
}

/* The last step of the guided sequence (/49) resets the stats before it asks; not with NORECALC. */
TEST(ShapeMobRecalculate, TheGuidedSequenceKeepsThemToo)
{
    for (const bool norecalc : { true, false }) {
        CopyWorld world;
        char_data* mob = open_hand_set_mob(world.builder, norecalc);
        ASSERT_NE(mob, nullptr);
        /* Step 48 cannot be typed, only reached through /49. */
        SHAPE_PROTO(&world.builder.ch)->editflag = 48;
        SET_BIT(SHAPE_PROTO(&world.builder.ch)->flags, SHAPE_CHAIN);
        const std::string asked = answer(world.builder, "");
        EXPECT_EQ(has(asked, "its stats were kept. Edit them now?"), norecalc) << asked;
        EXPECT_EQ(has(asked, "Stats were reset from level. Edit them now?"), !norecalc) << asked;
        expect_lines_fit(asked);
        EXPECT_EQ(mob->points.OB, norecalc ? 77 : 40);
        answer(world.builder, "n");
        free_proto(&world.builder.ch);
    }
}

} // namespace
