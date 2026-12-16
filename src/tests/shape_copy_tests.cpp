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
