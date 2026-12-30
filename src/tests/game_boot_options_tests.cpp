#include "../game_boot_options.h"
#include "../structs.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>
#include <string>
#include <system_error>
#include <unistd.h>

namespace {
std::string temp_file()
{
    char path[] = "/tmp/bootopts_XXXXXX";
    int fd = mkstemp(path);
    EXPECT_GE(fd, 0);
    close(fd);
    std::remove(path); /* tests start with the file missing */
    return path;
}

/* A lib directory with one object file, removed afterwards. */
class TempLib {
public:
    TempLib()
    {
        char path[] = "/tmp/bootopts_lib_XXXXXX";
        EXPECT_NE(mkdtemp(path), nullptr);
        m_path = path;
        std::filesystem::create_directories(objects());
        std::ofstream(objects() + "/1.obj") << "#99999\n";
    }
    ~TempLib()
    {
        std::error_code ignored;
        std::filesystem::remove_all(m_path, ignored);
    }
    const std::string& path() const { return m_path; }
    std::string objects() const { return m_path + "/world/obj"; }

private:
    std::string m_path;
};

/* The running values are one table for the whole test program: each test
 * leaves the defaults behind, whatever it loaded or set and in any order. */
class BootOptions : public ::testing::Test {
protected:
    void TearDown() override { boot_options_load(temp_file().c_str()); /* a missing file: all defaults */ }
};
} // namespace

TEST_F(BootOptions, DefaultsWhenTextIsEmpty)
{
    std::vector<std::string> warnings;
    boot_options_values v = boot_options_parse("", &warnings);
    EXPECT_EQ(v.v[BOOT_BANK_SLOTS], 10);
    EXPECT_EQ(v.v[BOOT_BANK_COIN_LIMIT_GOLD], 1000);
    EXPECT_EQ(v.v[BOOT_DAILY_REBOOT_HOUR_UTC], 10);
    EXPECT_TRUE(warnings.empty());
}

TEST_F(BootOptions, MissingKeyKeepsItsDefault)
{
    std::vector<std::string> warnings;
    boot_options_values v = boot_options_parse("{\"bank_slots\": 20}", &warnings);
    EXPECT_EQ(v.v[BOOT_BANK_SLOTS], 20);
    EXPECT_EQ(v.v[BOOT_BANK_COIN_LIMIT_GOLD], 1000);
    EXPECT_TRUE(warnings.empty());
}

TEST_F(BootOptions, OutOfRangeValueUsesDefaultAndWarns)
{
    std::vector<std::string> warnings;
    boot_options_values v = boot_options_parse(
        "{\"bank_slots\": 0, \"daily_reboot_hour_utc\": 24, \"bank_coin_limit_gold\": 500}", &warnings);
    EXPECT_EQ(v.v[BOOT_BANK_SLOTS], 10);
    EXPECT_EQ(v.v[BOOT_DAILY_REBOOT_HOUR_UTC], 10);
    EXPECT_EQ(v.v[BOOT_BANK_COIN_LIMIT_GOLD], 500);
    ASSERT_EQ(warnings.size(), 2u);
    EXPECT_EQ(warnings[0], "BOOT OPTIONS: bank_slots: 0 out of range 1-100 - default 10 used");
}

TEST_F(BootOptions, UnknownKeyWarnsAndIsSkipped)
{
    std::vector<std::string> warnings;
    boot_options_values v = boot_options_parse("{\"bogus\": 3, \"bank_slots\": 12}", &warnings);
    EXPECT_EQ(v.v[BOOT_BANK_SLOTS], 12);
    ASSERT_EQ(warnings.size(), 1u);
    EXPECT_EQ(warnings[0], "BOOT OPTIONS: bogus: unknown setting - ignored");
}

TEST_F(BootOptions, BrokenFileUsesAllDefaultsAndWarnsOnce)
{
    const char* broken[] = { "{", "not json", "{\"bank_slots\": \"ten\"}", "[1,2]" };
    for (const char* text : broken) {
        std::vector<std::string> warnings;
        boot_options_values v = boot_options_parse(text, &warnings);
        EXPECT_EQ(v.v[BOOT_BANK_SLOTS], 10) << text;
        EXPECT_EQ(v.v[BOOT_BANK_COIN_LIMIT_GOLD], 1000) << text;
        ASSERT_EQ(warnings.size(), 1u) << text;
        EXPECT_EQ(warnings[0].compare(0, 37, "BOOT OPTIONS: file unreadable - defau"), 0) << warnings[0];
    }
}

TEST_F(BootOptions, SerializeRoundTrips)
{
    boot_options_values v = boot_options_defaults();
    v.v[BOOT_BANK_SLOTS] = 25;
    std::vector<std::string> warnings;
    boot_options_values back = boot_options_parse(boot_options_serialize(v), &warnings);
    EXPECT_TRUE(warnings.empty());
    EXPECT_EQ(back.v[BOOT_BANK_SLOTS], 25);
}

TEST_F(BootOptions, IndexByName)
{
    EXPECT_EQ(boot_option_index("bank_slots"), BOOT_BANK_SLOTS);
    EXPECT_EQ(boot_option_index("BANK_SLOTS"), -1);
    EXPECT_EQ(boot_option_index(""), -1);
}

TEST_F(BootOptions, MissingFileLoadsDefaults)
{
    std::string path = temp_file();
    boot_options_load(path.c_str());
    EXPECT_EQ(boot_option(BOOT_BANK_SLOTS), 10);
    EXPECT_EQ(boot_option_pending(BOOT_BANK_SLOTS), 10);
}

TEST_F(BootOptions, ARebootSettingWritesTheFileButNotTheRunningValue)
{
    std::string path = temp_file();
    boot_options_load(path.c_str());
    std::string error;
    ASSERT_TRUE(BOOT_OPTION_DEFS[BOOT_DAILY_REBOOT_HOUR_UTC].reboot);
    ASSERT_TRUE(boot_option_set(BOOT_DAILY_REBOOT_HOUR_UTC, 7, &error, path.c_str())) << error;
    EXPECT_EQ(boot_option(BOOT_DAILY_REBOOT_HOUR_UTC), 10);
    EXPECT_EQ(boot_option_pending(BOOT_DAILY_REBOOT_HOUR_UTC), 7);
    boot_options_load(path.c_str()); /* "reboot" */
    EXPECT_EQ(boot_option(BOOT_DAILY_REBOOT_HOUR_UTC), 7);
    std::remove(path.c_str());
}

TEST_F(BootOptions, EveryOtherSettingTakesEffectWhenSet)
{
    std::string path = temp_file();
    boot_options_load(path.c_str());
    std::string error;
    const int values[] = { 30, 2000, 0, 1, 0, 0 };
    for (int index = 0; index < BOOT_OPTION_COUNT; ++index) {
        if (index == BOOT_DAILY_REBOOT_HOUR_UTC || index == BOOT_BACKGROUND_LOG)
            continue;
        EXPECT_FALSE(BOOT_OPTION_DEFS[index].reboot) << BOOT_OPTION_DEFS[index].name;
        ASSERT_TRUE(boot_option_set(index, values[index], &error, path.c_str())) << error;
        EXPECT_EQ(boot_option(index), values[index]) << BOOT_OPTION_DEFS[index].name;
        EXPECT_EQ(boot_option_pending(index), values[index]) << BOOT_OPTION_DEFS[index].name;
    }
    boot_options_load(path.c_str()); /* and it is in the file */
    EXPECT_EQ(boot_option(BOOT_BANK_SLOTS), 30);
    EXPECT_EQ(boot_option(BOOT_SHAPE_COPY), 1);
    std::remove(path.c_str());
}

TEST_F(BootOptions, SetRefusesOutOfRangeAndLeavesTheFileAlone)
{
    std::string path = temp_file();
    boot_options_load(path.c_str());
    std::string error;
    EXPECT_FALSE(boot_option_set(BOOT_BANK_SLOTS, 101, &error, path.c_str()));
    EXPECT_EQ(error, "bank_slots must be 1-100.");
    EXPECT_EQ(boot_option_pending(BOOT_BANK_SLOTS), 10);
    EXPECT_FALSE(std::ifstream(path).good());
}

TEST_F(BootOptions, SetIsRefusedWhileTheFileOnDiskWasUnreadableAtBoot)
{
    std::string path = temp_file();
    {
        std::ofstream out(path);
        out << "{ \"bank_slots\": 20, \"daily_reboot_hour_utc\": \"5\" }";
    }
    boot_options_load(path.c_str());
    EXPECT_TRUE(boot_options_file_unreadable());
    EXPECT_EQ(boot_option(BOOT_BANK_SLOTS), 10) << "boot behaviour unchanged: all defaults";
    std::string error;
    EXPECT_FALSE(boot_option_set(BOOT_BANK_COIN_LIMIT_GOLD, 2000, &error, path.c_str()));
    EXPECT_EQ(error, "The settings file was unreadable at boot. Fix or remove it first.");
    std::ifstream in(path);
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    EXPECT_NE(text.find("\"bank_slots\": 20"), std::string::npos) << "the hand-edited file is left alone";
    std::remove(path.c_str());

    boot_options_load(path.c_str()); /* missing file: fine again */
    EXPECT_FALSE(boot_options_file_unreadable());
    EXPECT_TRUE(boot_option_set(BOOT_BANK_COIN_LIMIT_GOLD, 2000, &error, path.c_str())) << error;
    std::remove(path.c_str());
    boot_options_load(path.c_str());
}

/* ---- text settings (live_lib) ---- */

TEST_F(BootOptions, TextSettingDefaultsEmptyAndRoundTrips)
{
    EXPECT_EQ(boot_options_defaults().text[BOOT_TEXT_LIVE_LIB], "");
    EXPECT_EQ(boot_text_option_index("live_lib"), BOOT_TEXT_LIVE_LIB);
    EXPECT_EQ(boot_option_index("live_lib"), -1);
    boot_options_values v = boot_options_defaults();
    v.v[BOOT_BANK_SLOTS] = 25;
    v.text[BOOT_TEXT_LIVE_LIB] = "/rots/live \"x\"\\lib";
    std::vector<std::string> warnings;
    boot_options_values back = boot_options_parse(boot_options_serialize(v), &warnings);
    EXPECT_TRUE(warnings.empty());
    EXPECT_EQ(back.v[BOOT_BANK_SLOTS], 25);
    EXPECT_EQ(back.text[BOOT_TEXT_LIVE_LIB], "/rots/live \"x\"\\lib");
}

/* Files written before the text setting existed still load, and keep their numbers. */
TEST_F(BootOptions, OldFileWithoutTextSettingLoads)
{
    std::vector<std::string> warnings;
    boot_options_values v = boot_options_parse("{\"bank_slots\": 20}", &warnings);
    EXPECT_TRUE(warnings.empty());
    EXPECT_EQ(v.v[BOOT_BANK_SLOTS], 20);
    EXPECT_EQ(v.text[BOOT_TEXT_LIVE_LIB], "");
}

TEST_F(BootOptions, TextWithAControlCharacterIsLeftEmptyAndWarns)
{
    std::vector<std::string> warnings;
    boot_options_values v = boot_options_parse("{\"bank_slots\": 20, \"live_lib\": \"a\\nb\"}", &warnings);
    ASSERT_EQ(warnings.size(), 1u);
    EXPECT_EQ(warnings[0], "BOOT OPTIONS: live_lib: value has a control character - left empty");
    EXPECT_EQ(v.text[BOOT_TEXT_LIVE_LIB], "");
    EXPECT_EQ(v.v[BOOT_BANK_SLOTS], 20);
}

TEST_F(BootOptions, TextSetTakesEffectAndWritesTheFile)
{
    const TempLib live;
    std::string path = temp_file();
    boot_options_load(path.c_str());
    std::string error;
    ASSERT_TRUE(boot_option_set(BOOT_BANK_SLOTS, 30, &error, path.c_str())) << error;
    ASSERT_TRUE(boot_text_option_set(BOOT_TEXT_LIVE_LIB, live.path(), &error, path.c_str()))
        << error;
    EXPECT_EQ(boot_text_option(BOOT_TEXT_LIVE_LIB), live.path()) << "takes effect when set";
    EXPECT_EQ(boot_text_option_pending(BOOT_TEXT_LIVE_LIB), live.path());
    boot_options_load(path.c_str()); /* "reboot" */
    EXPECT_EQ(boot_text_option(BOOT_TEXT_LIVE_LIB), live.path());
    EXPECT_EQ(boot_option(BOOT_BANK_SLOTS), 30) << "setting text keeps the numbers";

    ASSERT_TRUE(boot_text_option_set(BOOT_TEXT_LIVE_LIB, "", &error, path.c_str())) << error;
    boot_options_load(path.c_str());
    EXPECT_EQ(boot_text_option(BOOT_TEXT_LIVE_LIB), "");
    std::remove(path.c_str());
}

TEST_F(BootOptions, TextSetRefusesBadValuesAndAnUnreadableFile)
{
    const TempLib live;
    std::string path = temp_file();
    boot_options_load(path.c_str());
    std::string error;
    EXPECT_FALSE(boot_text_option_set(BOOT_TEXT_LIVE_LIB, "a\tb", &error, path.c_str()));
    EXPECT_EQ(error, "live_lib: the value has a control character.");
    EXPECT_FALSE(boot_text_option_set(BOOT_TEXT_LIVE_LIB, std::string(BOOT_TEXT_OPTION_MAX + 1, 'a'), &error,
        path.c_str()));
    /* Extra slashes make a real path as long as a value may be. */
    const std::string longest = live.path() + std::string(BOOT_TEXT_OPTION_MAX - live.path().size(), '/');
    EXPECT_TRUE(boot_text_option_set(BOOT_TEXT_LIVE_LIB, longest, &error,
        path.c_str()))
        << error;
    std::remove(path.c_str());

    {
        std::ofstream out(path);
        out << "{ \"live_lib\": 5 }";
    }
    boot_options_load(path.c_str());
    EXPECT_TRUE(boot_options_file_unreadable());
    EXPECT_FALSE(boot_text_option_set(BOOT_TEXT_LIVE_LIB, "/x", &error, path.c_str()));
    EXPECT_EQ(error, "The settings file was unreadable at boot. Fix or remove it first.");
    std::remove(path.c_str());
}

TEST_F(BootOptions, LiveLibRefusesAFolderWithoutObjectFiles)
{
    const TempLib live;
    const std::string path = temp_file();
    boot_options_load(path.c_str());
    std::string error;
    ASSERT_TRUE(boot_text_option_set(BOOT_TEXT_LIVE_LIB, live.path(), &error, path.c_str())) << error;

    EXPECT_FALSE(boot_text_option_set(BOOT_TEXT_LIVE_LIB, "/no/such/lib", &error, path.c_str()));
    EXPECT_EQ(error, "live_lib: no object files can be read in\n\r  /no/such/lib/world/obj");

    const TempLib empty;
    std::filesystem::remove(empty.objects() + "/1.obj");
    EXPECT_FALSE(boot_text_option_set(BOOT_TEXT_LIVE_LIB, empty.path(), &error, path.c_str())) << "an empty folder";
    std::filesystem::create_directory(empty.objects() + "/2.obj");
    std::ofstream(empty.objects() + "/index") << "1.obj\n";
    EXPECT_FALSE(boot_text_option_set(BOOT_TEXT_LIVE_LIB, empty.path(), &error, path.c_str()))
        << "a folder named like an object file, and another kind of file";

    EXPECT_EQ(boot_text_option(BOOT_TEXT_LIVE_LIB), live.path()) << "a refused value changes nothing";
    boot_options_load(path.c_str());
    EXPECT_EQ(boot_text_option(BOOT_TEXT_LIVE_LIB), live.path()) << "nor the file";
    std::remove(path.c_str());
}

TEST_F(BootOptions, LiveLibRefusesThisPortsOwnLib)
{
    const TempLib own;
    const TempLib live;
    const std::string path = temp_file();
    boot_options_load(path.c_str());
    const std::filesystem::path before = std::filesystem::current_path();
    std::filesystem::current_path(own.path()); /* the game runs inside its lib */
    std::string own_error, link_error, live_error;
    const bool own_set = boot_text_option_set(BOOT_TEXT_LIVE_LIB, own.path(), &own_error, path.c_str());
    std::filesystem::create_directory_symlink(own.path(), live.path() + "/link");
    const bool link_set = boot_text_option_set(BOOT_TEXT_LIVE_LIB, live.path() + "/link", &link_error, path.c_str());
    const bool live_set = boot_text_option_set(BOOT_TEXT_LIVE_LIB, live.path(), &live_error, path.c_str());
    std::filesystem::current_path(before);
    std::remove(path.c_str());

    EXPECT_FALSE(own_set);
    EXPECT_EQ(own_error, "live_lib: that is this port's own lib, not live's.");
    EXPECT_FALSE(link_set) << "the same folder by another name";
    EXPECT_TRUE(live_set) << live_error;
}

/* The reboot hour used to be written into limits.cpp as 10. */
namespace {
/* What an implementor reads after typing `gameoptions`, without the carriage returns. */
std::string gameoptions_screen()
{
    char_data character {};
    descriptor_data connection {};
    character.desc = &connection;
    connection.character = &character;
    connection.output = connection.small_outbuf;
    connection.bufspace = SMALL_BUFSIZE - 1;
    char no_argument[] = "";
    do_gameoptions(&character, no_argument, nullptr, 0, 0);
    std::string screen = connection.output;
    screen.erase(std::remove(screen.begin(), screen.end(), '\r'), screen.end());
    return screen;
}
} // namespace

TEST_F(BootOptions, ListShowsEachSettingOnOneLine)
{
    boot_options_load(temp_file().c_str());
    EXPECT_EQ(gameoptions_screen(),
        "Setting                  Now  Default  Range     What it does\n"
        "-----------------------------------------------------------------------------\n"
        "bank_slots                10       10  1-100     Item slots in each vault\n"
        "bank_coin_limit_gold    1000     1000  0-100000  Most gold a vault holds\n"
        "daily_reboot_hour_utc     10       10  0-23      Reboot/fee hour (at reboot)\n"
        "shape_copy                 0        0  0-1       1 = shape copy/reset allowed\n"
        "perf_timer                 1        1  0-1       1 = time pulses (see perf)\n"
        "background_log             0        0  0-1       1 = threaded log (at reboot)\n"
        "\n"
        "live_lib: (empty)\n"
        "  Live's lib directory, for object versions in shape copy and reset\n");
}

TEST_F(BootOptions, ListShowsAWaitingChangeUnderItsSettingOnly)
{
    const TempLib live;
    std::string path = temp_file();
    boot_options_load(path.c_str());
    std::string error;
    ASSERT_TRUE(boot_option_set(BOOT_DAILY_REBOOT_HOUR_UTC, 11, &error, path.c_str())) << error;
    ASSERT_TRUE(boot_option_set(BOOT_BANK_SLOTS, 12, &error, path.c_str())) << error;
    ASSERT_TRUE(boot_text_option_set(BOOT_TEXT_LIVE_LIB, live.path(), &error, path.c_str()))
        << error;
    const std::string screen = gameoptions_screen();
    std::remove(path.c_str());

    EXPECT_NE(screen.find("Reboot/fee hour (at reboot)\n  After reboot: 11\nshape_copy "), std::string::npos) << screen;
    EXPECT_EQ(screen.find("After reboot"), screen.rfind("After reboot")) << screen;
    EXPECT_NE(screen.find("\nbank_slots                12       10  1-100 "), std::string::npos) << screen;
    EXPECT_NE(screen.find("\nlive_lib: " + live.path() + "\n"), std::string::npos) << screen;
}

TEST_F(BootOptions, ListFitsTheScreenWithTheWidestValues)
{
    std::string path = temp_file();
    boot_options_load(path.c_str());
    std::string error;
    for (int i = 0; i < BOOT_OPTION_COUNT; ++i)
        ASSERT_TRUE(boot_option_set(i, BOOT_OPTION_DEFS[i].max, &error, path.c_str())) << error;
    std::istringstream lines(gameoptions_screen());
    std::remove(path.c_str());
    for (std::string line; std::getline(lines, line);)
        EXPECT_LE(line.size(), 78u) << line;
}

TEST(DailyReboot, NoticesAndTheRebootFollowTheSetHourInUtc)
{
    const time_t day = 1790812800; /* 2026-10-01 00:00:00 UTC */
    auto at = [day](int hour, int minute) { return day + hour * 3600 + minute * 60 + 7; };
    EXPECT_EQ(daily_reboot_minutes_left(at(9, 30), 10), 30);
    EXPECT_EQ(daily_reboot_minutes_left(at(9, 55), 10), 5);
    EXPECT_EQ(daily_reboot_minutes_left(at(9, 56), 10), 4);
    EXPECT_EQ(daily_reboot_minutes_left(at(9, 59), 10), 1);
    EXPECT_EQ(daily_reboot_minutes_left(at(10, 0), 10), 0);
    EXPECT_EQ(daily_reboot_minutes_left(at(10, 1), 10), 0);
    EXPECT_EQ(daily_reboot_minutes_left(at(10, 2), 10), -1);
    EXPECT_EQ(daily_reboot_minutes_left(at(9, 31), 10), -1);
    EXPECT_EQ(daily_reboot_minutes_left(at(8, 30), 10), -1);
    EXPECT_EQ(daily_reboot_minutes_left(at(22, 0), 10), -1) << "not twice a day";

    EXPECT_EQ(daily_reboot_minutes_left(at(23, 30), 0), 30) << "an hour of 0 warns the evening before";
    EXPECT_EQ(daily_reboot_minutes_left(at(0, 0), 0), 0);
    EXPECT_EQ(daily_reboot_minutes_left(at(14, 59), 15), 1);
    EXPECT_EQ(daily_reboot_minutes_left(at(15, 1), 15), 0);
}

namespace {

// Portable C++17 temporary folder for new boot-options tests (never calls POSIX mkstemp/close).
class ScopedBootOptionsTempDir {
public:
    ScopedBootOptionsTempDir()
    {
        std::error_code error;
        const std::filesystem::path temporary_root = std::filesystem::temp_directory_path(error);
        if (error) {
            ADD_FAILURE() << "cannot resolve temp_directory_path: " << error.message();
            return;
        }
        std::random_device random_source;
        for (int attempt = 0; attempt < 16; ++attempt) {
            const std::string directory_name = "rots-boot-options-"
                + std::to_string(random_source()) + "-" + std::to_string(random_source());
            const std::filesystem::path candidate = temporary_root / directory_name;
            error.clear();
            if (std::filesystem::create_directory(candidate, error) && !error) {
                m_folder = candidate;
                return;
            }
        }
        ADD_FAILURE() << "cannot create unique temporary directory under " << temporary_root
                      << (error ? (": " + error.message()) : "");
    }

    ~ScopedBootOptionsTempDir()
    {
        if (!m_folder.empty()) {
            std::error_code error;
            std::filesystem::remove_all(m_folder, error);
        }
    }

    ScopedBootOptionsTempDir(const ScopedBootOptionsTempDir&) = delete;
    ScopedBootOptionsTempDir& operator=(const ScopedBootOptionsTempDir&) = delete;
    ScopedBootOptionsTempDir(ScopedBootOptionsTempDir&&) = delete;
    ScopedBootOptionsTempDir& operator=(ScopedBootOptionsTempDir&&) = delete;

    bool empty() const { return m_folder.empty(); }
    std::filesystem::path file_path(const std::string& filename) const { return m_folder / filename; }

private:
    std::filesystem::path m_folder;
};

// Portable fixture that resets global boot-option state after each test without POSIX helpers.
class BootOptionsPortableTest : public ::testing::Test {
protected:
    void SetUp() override { ASSERT_FALSE(m_temp_dir.empty()); }

    void TearDown() override
    {
        if (!m_temp_dir.empty()) {
            const std::string missing_path = m_temp_dir.file_path("missing.json").string();
            boot_options_load(missing_path.c_str());
        }
    }

    ScopedBootOptionsTempDir m_temp_dir;
};

} // namespace

// Legacy negative pin: prior to width-independent int64_t parsing, 32-bit (-m32) builds
// overflowed JsonReader::parse_long() on 2147483648 and -2147483649, aborting the whole parse
// with the unreadable warning, dropping sibling keys, and blocking boot_option_set(). That
// 32-bit-only failure no longer occurs.
TEST_F(BootOptionsPortableTest, Int32OverflowIsNoLongerUnreadableOn32Bit)
{
    const char* inputs[] = {
        "{\"bank_slots\": 2147483648, \"daily_reboot_hour_utc\": 7}",
        "{\"bank_slots\": -2147483649, \"daily_reboot_hour_utc\": 7}",
    };

    for (size_t i = 0; i < 2; ++i) {
        std::vector<std::string> warnings;
        const boot_options_values parsed = boot_options_parse(inputs[i], &warnings);
        EXPECT_EQ(parsed.v[BOOT_BANK_SLOTS], 10) << inputs[i];
        EXPECT_EQ(parsed.v[BOOT_DAILY_REBOOT_HOUR_UTC], 7)
            << "valid sibling key must no longer be discarded: " << inputs[i];
        ASSERT_EQ(warnings.size(), 1u) << inputs[i];
        EXPECT_NE(warnings[0], "BOOT OPTIONS: file unreadable - defaults used")
            << "int32 overflow must no longer mark the file unreadable: " << inputs[i];

        const std::string path
            = m_temp_dir.file_path("legacy_negative_pin_" + std::to_string(i) + ".json").string();
        {
            std::ofstream out(path, std::ios::binary);
            ASSERT_TRUE(out.good());
            out << inputs[i];
        }
        boot_options_load(path.c_str());
        EXPECT_FALSE(boot_options_file_unreadable())
            << "int32 overflow must no longer trip the unreadable-file write guard: " << inputs[i];
    }
}

// New-behaviour pin: values outside 32-bit int range that fit in int64_t — including values whose
// low 32 bits fall inside a valid option range (catching any narrowing regression in in_range()) —
// produce the same recoverable per-key out-of-range warning and preserve sibling keys on both
// 32-bit and 64-bit builds.
TEST_F(BootOptionsPortableTest, Int32OverflowValuesUseDefaultWarnAndPreserveOtherKeys)
{
    const char* bank_slots_values[] = {
        "2147483647",
        "-2147483648",
        "2147483648",
        "-2147483649",
        "4294967321",
        "-4294967271",
        "9223372036854775807",
        "-9223372036854775808",
    };

    for (const char* value_text : bank_slots_values) {
        const std::string input = std::string("{\"bank_slots\": ") + value_text
            + ", \"daily_reboot_hour_utc\": 7}";
        std::vector<std::string> warnings;
        const boot_options_values parsed = boot_options_parse(input, &warnings);
        EXPECT_EQ(parsed.v[BOOT_BANK_SLOTS], 10) << input;
        EXPECT_EQ(parsed.v[BOOT_DAILY_REBOOT_HOUR_UTC], 7) << input;
        ASSERT_EQ(warnings.size(), 1u) << input;
        EXPECT_EQ(warnings[0],
            std::string("BOOT OPTIONS: bank_slots: ") + value_text
                + " out of range 1-100 - default 10 used")
            << input;
    }

    // 4294967303 (2^32 + 7) narrows modulo 2^32 to 7 and -9223372036854775808 narrows to 0;
    // both would falsely appear valid for daily_reboot_hour_utc (0-23) if narrowed to 32 bits.
    const char* reboot_hour_narrowing_traps[] = {
        "4294967303",
        "-9223372036854775808",
    };
    for (const char* value_text : reboot_hour_narrowing_traps) {
        const std::string input = std::string("{\"daily_reboot_hour_utc\": ") + value_text
            + ", \"bank_slots\": 25}";
        std::vector<std::string> warnings;
        const boot_options_values parsed = boot_options_parse(input, &warnings);
        EXPECT_EQ(parsed.v[BOOT_DAILY_REBOOT_HOUR_UTC], 10) << input;
        EXPECT_EQ(parsed.v[BOOT_BANK_SLOTS], 25) << input;
        ASSERT_EQ(warnings.size(), 1u) << input;
        EXPECT_EQ(warnings[0],
            std::string("BOOT OPTIONS: daily_reboot_hour_utc: ") + value_text
                + " out of range 0-23 - default 10 used")
            << input;
    }
}

// New-behaviour pin: host boot_options_load() keeps the file usable, allows edits, and persists
// cleanly on reload when an option exceeds 32-bit int range (positive or negative) but fits in
// int64_t, identically on 32-bit and 64-bit builds.
TEST_F(BootOptionsPortableTest, HostLoadWithInt32OverflowKeepsFileUsableAndAllowsEdits)
{
    const char* inputs[] = {
        "{\"bank_slots\": 2147483648, \"daily_reboot_hour_utc\": 7}",
        "{\"bank_slots\": -2147483649, \"daily_reboot_hour_utc\": 7}",
    };

    for (size_t i = 0; i < 2; ++i) {
        const std::string path
            = m_temp_dir.file_path("usable_overflow_" + std::to_string(i) + ".json").string();
        {
            std::ofstream out(path, std::ios::binary);
            ASSERT_TRUE(out.good());
            out << inputs[i];
        }

        boot_options_load(path.c_str());
        EXPECT_FALSE(boot_options_file_unreadable()) << inputs[i];
        EXPECT_EQ(boot_option(BOOT_BANK_SLOTS), 10) << inputs[i];
        EXPECT_EQ(boot_option(BOOT_BANK_COIN_LIMIT_GOLD), 1000) << inputs[i];
        EXPECT_EQ(boot_option(BOOT_DAILY_REBOOT_HOUR_UTC), 7) << inputs[i];

        std::string error;
        ASSERT_TRUE(boot_option_set(BOOT_BANK_COIN_LIMIT_GOLD, 2000, &error, path.c_str()))
            << inputs[i] << ": " << error;
        EXPECT_EQ(boot_option(BOOT_BANK_COIN_LIMIT_GOLD), 2000) << inputs[i];
        EXPECT_EQ(boot_option_pending(BOOT_BANK_COIN_LIMIT_GOLD), 2000) << inputs[i];
        EXPECT_EQ(boot_option_pending(BOOT_DAILY_REBOOT_HOUR_UTC), 7) << inputs[i];

        // Reload the rewritten file to prove persisted values round-trip cleanly.
        boot_options_load(path.c_str());
        EXPECT_FALSE(boot_options_file_unreadable()) << inputs[i];
        EXPECT_EQ(boot_option(BOOT_BANK_SLOTS), 10) << inputs[i];
        EXPECT_EQ(boot_option(BOOT_BANK_COIN_LIMIT_GOLD), 2000) << inputs[i];
        EXPECT_EQ(boot_option(BOOT_DAILY_REBOOT_HOUR_UTC), 7) << inputs[i];
    }
}

// Width-independent boundary: values outside signed 64-bit range fail parsing, restore all
// defaults, leave the on-disk file untouched, and trip the unreadable-file write guard on both
// 32-bit and 64-bit builds.
TEST_F(BootOptionsPortableTest, Int64OverflowValuesAreUnreadableOnAllWidths)
{
    const char* inputs[] = {
        "{\"bank_slots\": 9223372036854775808, \"daily_reboot_hour_utc\": 7}",
        "{\"bank_slots\": -9223372036854775809, \"daily_reboot_hour_utc\": 7}",
    };

    for (size_t i = 0; i < 2; ++i) {
        std::vector<std::string> warnings;
        const boot_options_values parsed = boot_options_parse(inputs[i], &warnings);
        EXPECT_EQ(parsed.v[BOOT_BANK_SLOTS], 10) << inputs[i];
        EXPECT_EQ(parsed.v[BOOT_DAILY_REBOOT_HOUR_UTC], 10) << inputs[i];
        ASSERT_EQ(warnings.size(), 1u) << inputs[i];
        EXPECT_EQ(warnings[0], "BOOT OPTIONS: file unreadable - defaults used") << inputs[i];

        const std::string path
            = m_temp_dir.file_path("int64_overflow_" + std::to_string(i) + ".json").string();
        {
            std::ofstream out(path, std::ios::binary);
            ASSERT_TRUE(out.good());
            out << inputs[i];
        }
        boot_options_load(path.c_str());
        EXPECT_TRUE(boot_options_file_unreadable()) << inputs[i];
        EXPECT_EQ(boot_option(BOOT_BANK_SLOTS), 10) << inputs[i];
        EXPECT_EQ(boot_option(BOOT_DAILY_REBOOT_HOUR_UTC), 10) << inputs[i];

        std::string error;
        EXPECT_FALSE(boot_option_set(BOOT_BANK_COIN_LIMIT_GOLD, 2000, &error, path.c_str()))
            << inputs[i];
        EXPECT_EQ(error, "The settings file was unreadable at boot. Fix or remove it first.")
            << inputs[i];
        EXPECT_EQ(boot_option_pending(BOOT_BANK_COIN_LIMIT_GOLD), 1000) << inputs[i];

        std::ifstream in(path, std::ios::binary);
        const std::string on_disk(
            (std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        EXPECT_EQ(on_disk, inputs[i]) << "hand-edited file must remain untouched";
        std::error_code fs_error;
        EXPECT_FALSE(std::filesystem::exists(path + ".tmp", fs_error))
            << "refused write must not leave a temp file behind";
    }
}

// Skipping unknown settings with signed 64-bit integer values behaves identically across 32-bit
// and 64-bit builds, while int64 overflow on an unknown setting aborts the parse and rolls back
// prior warnings.
TEST_F(BootOptionsPortableTest, UnknownKeyWithInt64ValuesAndOverflow)
{
    const char* skippable_values[] = {
        "2147483648",
        "-2147483649",
        "9223372036854775807",
        "-9223372036854775808",
    };
    for (const char* value_text : skippable_values) {
        const std::string input = std::string("{\"bogus\": ") + value_text
            + ", \"daily_reboot_hour_utc\": 7}";
        std::vector<std::string> warnings;
        const boot_options_values parsed = boot_options_parse(input, &warnings);
        EXPECT_EQ(parsed.v[BOOT_DAILY_REBOOT_HOUR_UTC], 7) << input;
        ASSERT_EQ(warnings.size(), 1u) << input;
        EXPECT_EQ(warnings[0], "BOOT OPTIONS: bogus: unknown setting - ignored") << input;
    }

    const char* overflow_inputs[] = {
        "{\"bogus\": 9223372036854775808, \"daily_reboot_hour_utc\": 7}",
        "{\"bogus\": -9223372036854775809, \"daily_reboot_hour_utc\": 7}",
    };
    for (const char* input : overflow_inputs) {
        std::vector<std::string> warnings;
        const boot_options_values parsed = boot_options_parse(input, &warnings);
        EXPECT_EQ(parsed.v[BOOT_DAILY_REBOOT_HOUR_UTC], 10) << input;
        ASSERT_EQ(warnings.size(), 1u) << input;
        EXPECT_EQ(warnings[0], "BOOT OPTIONS: file unreadable - defaults used") << input;
    }
}

// Fatal errors later in the document (int64 overflow or non-integer tokens like floats) roll back
// earlier recoverable out-of-range warnings; passing nullptr for warnings is safe on all paths.
TEST_F(BootOptionsPortableTest, FatalErrorRollsBackEarlierWarningsAndSupportsNullWarnings)
{
    const char* fatal_after_recoverable[] = {
        "{\"bank_slots\": 2147483648, \"daily_reboot_hour_utc\": 9223372036854775808}",
        "{\"bank_slots\": 2147483648, \"daily_reboot_hour_utc\": 7.5}",
    };
    for (const char* input : fatal_after_recoverable) {
        std::vector<std::string> warnings;
        const boot_options_values parsed = boot_options_parse(input, &warnings);
        EXPECT_EQ(parsed.v[BOOT_BANK_SLOTS], 10) << input;
        EXPECT_EQ(parsed.v[BOOT_DAILY_REBOOT_HOUR_UTC], 10) << input;
        ASSERT_EQ(warnings.size(), 1u) << input;
        EXPECT_EQ(warnings[0], "BOOT OPTIONS: file unreadable - defaults used") << input;

        const boot_options_values parsed_no_warnings = boot_options_parse(input, nullptr);
        EXPECT_EQ(parsed_no_warnings.v[BOOT_DAILY_REBOOT_HOUR_UTC], 10) << input;
    }

    const boot_options_values recoverable_no_warnings = boot_options_parse(
        "{\"bank_slots\": 2147483648, \"daily_reboot_hour_utc\": 7}", nullptr);
    EXPECT_EQ(recoverable_no_warnings.v[BOOT_BANK_SLOTS], 10);
    EXPECT_EQ(recoverable_no_warnings.v[BOOT_DAILY_REBOOT_HOUR_UTC], 7);
}
