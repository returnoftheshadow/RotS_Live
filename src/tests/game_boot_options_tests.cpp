#include "../game_boot_options.h"
#include "rots/diagnostic_log/diagnostic_logger.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

#include "../structs.h"
#include "temporary_working_directory.h"
#include "test_cleanup.h"

using rots::boot_options::parse;

void clear_char(struct char_data* character, int mode);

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
    std::filesystem::path m_folder; // Private location for one test and its temporary files.
};

// Portable fixture that resets global boot-option state after each test without POSIX helpers.
class BootOptionsPortableTest : public ::testing::Test {
protected:
    void SetUp() override { ASSERT_FALSE(m_temp_dir.empty()); }

    void TearDown() override
    {
        if (!m_temp_dir.empty()) {
            const std::string missing_path = m_temp_dir.file_path("missing.json").string();
            game_boot_options.load(missing_path.c_str());
        }
    }

    ScopedBootOptionsTempDir m_temp_dir; // Removed after resetting the host state.
};

// A lib directory with one object file, removed afterwards.
class TempLib {
public:
    TempLib()
    {
        std::error_code error;
        std::filesystem::create_directories(objects(), error);
        EXPECT_FALSE(error) << error.message();
        std::ofstream(objects() / "1.obj") << "#99999\n";
    }

    std::string path() const { return m_folder.file_path("lib").string(); }
    std::filesystem::path objects() const { return m_folder.file_path("lib") / "world" / "obj"; }

private:
    ScopedBootOptionsTempDir m_folder; // Holds the lib directory.
};

// What an implementor reads after typing `gameoptions`, without the carriage returns.
std::string gameoptions_screen()
{
    char_data character { };
    descriptor_data connection { };
    character.desc = &connection;
    connection.character = &character;
    connection.output = connection.small_outbuf;
    connection.bufspace = SMALL_BUFSIZE - 1;
    TestDescriptorRelease cleanup(&connection);
    char no_argument[] = "";
    do_gameoptions(&character, no_argument, nullptr, 0, 0);
    std::string screen = connection.output;
    screen.erase(std::remove(screen.begin(), screen.end(), '\r'), screen.end());
    return screen;
}

} // namespace

using BootOptions = BootOptionsPortableTest;

TEST_F(BootOptions, MissingFileLoadsDefaults)
{
    const std::string path = m_temp_dir.file_path("options.json").string();
    game_boot_options.load(path.c_str());
    EXPECT_EQ(game_boot_options.running(rots::boot_options::OptionId::BANK_SLOTS), 10);
    EXPECT_EQ(game_boot_options.pending(rots::boot_options::OptionId::BANK_SLOTS), 10);
}

TEST_F(BootOptions, ARebootSettingWritesTheFileButNotTheRunningValue)
{
    using rots::boot_options::OptionId;
    const std::string path = m_temp_dir.file_path("options.json").string();
    game_boot_options.load(path.c_str());
    std::string error;
    ASSERT_TRUE(game_boot_options.set(OptionId::DAILY_REBOOT_HOUR_UTC, 7, &error, path.c_str())) << error;
    EXPECT_EQ(game_boot_options.running(OptionId::DAILY_REBOOT_HOUR_UTC), 10);
    EXPECT_EQ(game_boot_options.pending(OptionId::DAILY_REBOOT_HOUR_UTC), 7);
    game_boot_options.load(path.c_str()); /* "reboot" */
    EXPECT_EQ(game_boot_options.running(OptionId::DAILY_REBOOT_HOUR_UTC), 7);
}

TEST_F(BootOptions, EveryOtherSettingTakesEffectWhenSetAndIsInTheFile)
{
    using rots::boot_options::OptionId;
    const struct {
        OptionId option;
        int value;
    } changes[] = {
        { OptionId::BANK_SLOTS, 30 },
        { OptionId::BANK_COIN_LIMIT_GOLD, 2000 },
        { OptionId::SHAPE_COPY, 1 },
        { OptionId::PERF_TIMER, 0 },
    };
    constexpr std::size_t WAITING_FOR_REBOOT = 2; // The reboot hour and the background log.
    ASSERT_EQ(std::size(changes) + WAITING_FOR_REBOOT, static_cast<std::size_t>(OptionId::COUNT)) << "a new setting is not covered";
    const std::string path = m_temp_dir.file_path("options.json").string();
    game_boot_options.load(path.c_str());
    std::string error;
    for (const auto& change : changes) {
        ASSERT_TRUE(game_boot_options.set(change.option, change.value, &error, path.c_str())) << error;
        EXPECT_EQ(game_boot_options.running(change.option), change.value) << spec_for(change.option).name;
        EXPECT_EQ(game_boot_options.pending(change.option), change.value) << spec_for(change.option).name;
    }
    game_boot_options.load(path.c_str());
    for (const auto& change : changes) {
        EXPECT_EQ(game_boot_options.running(change.option), change.value) << spec_for(change.option).name;
    }
}

TEST_F(BootOptions, ATextSettingTakesEffectWhenSetAndKeepsTheNumbers)
{
    using rots::boot_options::OptionId;
    using rots::boot_options::TextOptionId;
    const TempLib live;
    const std::string path = m_temp_dir.file_path("options.json").string();
    game_boot_options.load(path.c_str());
    std::string error;
    ASSERT_TRUE(game_boot_options.set(OptionId::BANK_SLOTS, 30, &error, path.c_str())) << error;
    ASSERT_TRUE(game_boot_options.set(TextOptionId::LIVE_LIB, live.path(), &error, path.c_str())) << error;
    EXPECT_EQ(game_boot_options.running(TextOptionId::LIVE_LIB), live.path());
    EXPECT_EQ(game_boot_options.pending(TextOptionId::LIVE_LIB), live.path());
    game_boot_options.load(path.c_str());
    EXPECT_EQ(game_boot_options.running(TextOptionId::LIVE_LIB), live.path());
    EXPECT_EQ(game_boot_options.running(OptionId::BANK_SLOTS), 30);

    ASSERT_TRUE(game_boot_options.set(TextOptionId::LIVE_LIB, "", &error, path.c_str())) << error;
    game_boot_options.load(path.c_str());
    EXPECT_EQ(game_boot_options.running(TextOptionId::LIVE_LIB), "");
}

TEST_F(BootOptions, ATextSettingRefusesBadValuesAndAnUnreadableFile)
{
    using rots::boot_options::MAX_TEXT_VALUE_LENGTH;
    using rots::boot_options::TextOptionId;
    const TempLib live;
    const std::string path = m_temp_dir.file_path("options.json").string();
    game_boot_options.load(path.c_str());
    std::string error;
    EXPECT_FALSE(game_boot_options.set(TextOptionId::LIVE_LIB, "a\tb", &error, path.c_str()));
    EXPECT_EQ(error, "live_lib: the value has a control character.");
    // Extra slashes make a real path as long as a value may be.
    const std::string longest = live.path() + std::string(MAX_TEXT_VALUE_LENGTH - live.path().size(), '/');
    EXPECT_FALSE(game_boot_options.set(TextOptionId::LIVE_LIB, longest + "/", &error, path.c_str()));
    EXPECT_EQ(error, "live_lib: the value is longer than 200 characters.");
    EXPECT_FALSE(std::ifstream(path).good()) << "a refused value writes nothing";
    EXPECT_TRUE(game_boot_options.set(TextOptionId::LIVE_LIB, longest, &error, path.c_str())) << error;

    std::ofstream(path) << "{ \"live_lib\": 5 }";
    game_boot_options.load(path.c_str());
    EXPECT_TRUE(game_boot_options.file_unreadable());
    EXPECT_FALSE(game_boot_options.set(TextOptionId::LIVE_LIB, "/x", &error, path.c_str()));
    EXPECT_EQ(error, "The settings file was unreadable at boot. Fix or remove it first.");
}

TEST_F(BootOptions, LiveLibRefusesAFolderWithoutObjectFiles)
{
    using rots::boot_options::TextOptionId;
    const TempLib live;
    const std::string path = m_temp_dir.file_path("options.json").string();
    game_boot_options.load(path.c_str());
    std::string error;
    ASSERT_TRUE(game_boot_options.set(TextOptionId::LIVE_LIB, live.path(), &error, path.c_str())) << error;

    EXPECT_FALSE(game_boot_options.set(TextOptionId::LIVE_LIB, "/no/such/lib", &error, path.c_str()));
    EXPECT_EQ(error, "live_lib: no object files can be read in\n\r  /no/such/lib/world/obj");

    const TempLib empty;
    std::error_code file_error;
    std::filesystem::remove(empty.objects() / "1.obj", file_error);
    EXPECT_FALSE(game_boot_options.set(TextOptionId::LIVE_LIB, empty.path(), &error, path.c_str())) << "an empty folder";
    std::filesystem::create_directory(empty.objects() / "2.obj", file_error);
    std::ofstream(empty.objects() / "index") << "1.obj\n";
    EXPECT_FALSE(game_boot_options.set(TextOptionId::LIVE_LIB, empty.path(), &error, path.c_str()))
        << "a folder named like an object file, and another kind of file";

    EXPECT_EQ(game_boot_options.running(TextOptionId::LIVE_LIB), live.path()) << "a refused value changes nothing";
    game_boot_options.load(path.c_str());
    EXPECT_EQ(game_boot_options.running(TextOptionId::LIVE_LIB), live.path()) << "nor the file";
}

TEST_F(BootOptions, LiveLibRefusesThisPortsOwnLib)
{
    using rots::boot_options::TextOptionId;
    const TempLib own;
    const TempLib live;
    const std::string path = m_temp_dir.file_path("options.json").string();
    game_boot_options.load(path.c_str());
    std::error_code error;
    const std::filesystem::path before = std::filesystem::current_path(error);
    ASSERT_FALSE(error) << error.message();
    const std::string link = live.path() + "/link";
    std::filesystem::create_directory_symlink(own.path(), link, error);
    ASSERT_FALSE(error) << error.message();
    std::filesystem::current_path(own.path(), error); // The game runs inside its lib.
    ASSERT_FALSE(error) << error.message();
    std::string own_error;
    std::string link_error;
    std::string live_error;
    const bool own_set = game_boot_options.set(TextOptionId::LIVE_LIB, own.path(), &own_error, path.c_str());
    const bool link_set = game_boot_options.set(TextOptionId::LIVE_LIB, link, &link_error, path.c_str());
    const bool live_set = game_boot_options.set(TextOptionId::LIVE_LIB, live.path(), &live_error, path.c_str());
    std::filesystem::current_path(before, error);
    ASSERT_FALSE(error) << error.message();

    EXPECT_FALSE(own_set);
    EXPECT_EQ(own_error, "live_lib: that is this port's own lib, not live's.");
    EXPECT_FALSE(link_set) << "the same folder by another name";
    EXPECT_TRUE(live_set) << live_error;
}

TEST_F(BootOptions, ListShowsEachSettingOnOneLine)
{
    const std::string path = m_temp_dir.file_path("options.json").string();
    game_boot_options.load(path.c_str());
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
    using rots::boot_options::OptionId;
    using rots::boot_options::TextOptionId;
    const TempLib live;
    const std::string path = m_temp_dir.file_path("options.json").string();
    game_boot_options.load(path.c_str());
    std::string error;
    ASSERT_TRUE(game_boot_options.set(OptionId::DAILY_REBOOT_HOUR_UTC, 11, &error, path.c_str())) << error;
    ASSERT_TRUE(game_boot_options.set(OptionId::BANK_SLOTS, 12, &error, path.c_str())) << error;
    ASSERT_TRUE(game_boot_options.set(TextOptionId::LIVE_LIB, live.path(), &error, path.c_str())) << error;
    const std::string screen = gameoptions_screen();

    EXPECT_NE(screen.find("Reboot/fee hour (at reboot)\n  After reboot: 11\nshape_copy "), std::string::npos) << screen;
    EXPECT_EQ(screen.find("After reboot"), screen.rfind("After reboot")) << screen;
    EXPECT_NE(screen.find("\nbank_slots                12       10  1-100 "), std::string::npos) << screen;
    EXPECT_NE(screen.find("\nlive_lib: " + live.path() + "\n"), std::string::npos) << screen;
}

TEST_F(BootOptions, ListFitsTheScreenWithTheWidestValues)
{
    using rots::boot_options::OptionId;
    const std::string path = m_temp_dir.file_path("options.json").string();
    game_boot_options.load(path.c_str());
    std::string error;
    for (std::size_t index = 0; index < static_cast<std::size_t>(OptionId::COUNT); ++index) {
        const auto option = static_cast<OptionId>(index);
        ASSERT_TRUE(game_boot_options.set(option, spec_for(option).max_value, &error, path.c_str())) << error;
    }
    std::istringstream lines(gameoptions_screen());
    std::string line;
    while (std::getline(lines, line)) {
        EXPECT_LE(line.size(), 78u) << line;
    }
}

TEST_F(BootOptions, SetRefusesOutOfRangeAndLeavesTheFileAlone)
{
    const std::string path = m_temp_dir.file_path("options.json").string();
    game_boot_options.load(path.c_str());
    std::string error;
    EXPECT_FALSE(game_boot_options.set(rots::boot_options::OptionId::BANK_SLOTS, 101, &error, path.c_str()));
    EXPECT_EQ(error, "bank_slots must be 1-100.");
    EXPECT_EQ(game_boot_options.pending(rots::boot_options::OptionId::BANK_SLOTS), 10);
    EXPECT_FALSE(std::ifstream(path).good());
}

TEST_F(BootOptions, SetIsRefusedWhileTheFileOnDiskWasUnreadableAtBoot)
{
    const std::string path = m_temp_dir.file_path("options.json").string();
    {
        std::ofstream out(path);
        out << "{ \"bank_slots\": 20, \"daily_reboot_hour_utc\": \"5\" }";
    }
    game_boot_options.load(path.c_str());
    EXPECT_TRUE(game_boot_options.file_unreadable());
    EXPECT_EQ(game_boot_options.running(rots::boot_options::OptionId::BANK_SLOTS), 10) << "boot behaviour unchanged: all defaults";
    std::string error;
    EXPECT_FALSE(game_boot_options.set(rots::boot_options::OptionId::BANK_COIN_LIMIT_GOLD, 2000, &error, path.c_str()));
    EXPECT_EQ(error, "The settings file was unreadable at boot. Fix or remove it first.");
    std::ifstream in(path);
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    EXPECT_NE(text.find("\"bank_slots\": 20"), std::string::npos) << "the hand-edited file is left alone";
    std::remove(path.c_str());

    game_boot_options.load(path.c_str()); /* missing file: fine again */
    EXPECT_FALSE(game_boot_options.file_unreadable());
    EXPECT_TRUE(game_boot_options.set(rots::boot_options::OptionId::BANK_COIN_LIMIT_GOLD, 2000, &error, path.c_str())) << error;
    std::remove(path.c_str());
    game_boot_options.load(path.c_str());
}

// Legacy negative pin: prior to width-independent int64_t parsing, 32-bit (-m32) builds
// overflowed JsonReader::parse_long() on 2147483648 and -2147483649, aborting the whole parse
// with the unreadable warning, dropping sibling keys, and blocking game_boot_options.set(). That
// 32-bit-only failure no longer occurs.
TEST_F(BootOptionsPortableTest, Int32OverflowIsNoLongerUnreadableOn32Bit)
{
    const char* inputs[] = {
        "{\"bank_slots\": 2147483648, \"daily_reboot_hour_utc\": 7}",
        "{\"bank_slots\": -2147483649, \"daily_reboot_hour_utc\": 7}",
    };

    for (size_t i = 0; i < 2; ++i) {
        const rots::boot_options::ParseResult decoded = parse(inputs[i]);
        const rots::boot_options::Values& parsed = decoded.values;
        const std::vector<std::string>& warnings = decoded.warnings;
        EXPECT_EQ(parsed[rots::boot_options::OptionId::BANK_SLOTS], 10) << inputs[i];
        EXPECT_EQ(parsed[rots::boot_options::OptionId::DAILY_REBOOT_HOUR_UTC], 7)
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
        game_boot_options.load(path.c_str());
        EXPECT_FALSE(game_boot_options.file_unreadable())
            << "int32 overflow must no longer trip the unreadable-file write guard: " << inputs[i];
    }
}

// New-behaviour pin: host game_boot_options.load() keeps the file usable, allows edits, and persists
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

        game_boot_options.load(path.c_str());
        EXPECT_FALSE(game_boot_options.file_unreadable()) << inputs[i];
        EXPECT_EQ(game_boot_options.running(rots::boot_options::OptionId::BANK_SLOTS), 10) << inputs[i];
        EXPECT_EQ(game_boot_options.running(rots::boot_options::OptionId::BANK_COIN_LIMIT_GOLD), 1000) << inputs[i];
        EXPECT_EQ(game_boot_options.running(rots::boot_options::OptionId::DAILY_REBOOT_HOUR_UTC), 7) << inputs[i];

        std::string error;
        ASSERT_TRUE(game_boot_options.set(rots::boot_options::OptionId::BANK_COIN_LIMIT_GOLD, 2000, &error, path.c_str()))
            << inputs[i] << ": " << error;
        EXPECT_EQ(game_boot_options.running(rots::boot_options::OptionId::BANK_COIN_LIMIT_GOLD), 2000) << inputs[i];
        EXPECT_EQ(game_boot_options.pending(rots::boot_options::OptionId::BANK_COIN_LIMIT_GOLD), 2000) << inputs[i];
        EXPECT_EQ(game_boot_options.pending(rots::boot_options::OptionId::DAILY_REBOOT_HOUR_UTC), 7) << inputs[i];

        // Reload the rewritten file to prove persisted values round-trip cleanly.
        game_boot_options.load(path.c_str());
        EXPECT_FALSE(game_boot_options.file_unreadable()) << inputs[i];
        EXPECT_EQ(game_boot_options.running(rots::boot_options::OptionId::BANK_SLOTS), 10) << inputs[i];
        EXPECT_EQ(game_boot_options.running(rots::boot_options::OptionId::BANK_COIN_LIMIT_GOLD), 2000) << inputs[i];
        EXPECT_EQ(game_boot_options.running(rots::boot_options::OptionId::DAILY_REBOOT_HOUR_UTC), 7) << inputs[i];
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
        const rots::boot_options::ParseResult decoded = parse(inputs[i]);
        const rots::boot_options::Values& parsed = decoded.values;
        const std::vector<std::string>& warnings = decoded.warnings;
        EXPECT_EQ(parsed[rots::boot_options::OptionId::BANK_SLOTS], 10) << inputs[i];
        EXPECT_EQ(parsed[rots::boot_options::OptionId::DAILY_REBOOT_HOUR_UTC], 10) << inputs[i];
        ASSERT_EQ(warnings.size(), 1u) << inputs[i];
        EXPECT_EQ(warnings[0], "BOOT OPTIONS: file unreadable - defaults used") << inputs[i];

        const std::string path
            = m_temp_dir.file_path("int64_overflow_" + std::to_string(i) + ".json").string();
        {
            std::ofstream out(path, std::ios::binary);
            ASSERT_TRUE(out.good());
            out << inputs[i];
        }
        game_boot_options.load(path.c_str());
        EXPECT_TRUE(game_boot_options.file_unreadable()) << inputs[i];
        EXPECT_EQ(game_boot_options.running(rots::boot_options::OptionId::BANK_SLOTS), 10) << inputs[i];
        EXPECT_EQ(game_boot_options.running(rots::boot_options::OptionId::DAILY_REBOOT_HOUR_UTC), 10) << inputs[i];

        std::string error;
        EXPECT_FALSE(game_boot_options.set(rots::boot_options::OptionId::BANK_COIN_LIMIT_GOLD, 2000, &error, path.c_str()))
            << inputs[i];
        EXPECT_EQ(error, "The settings file was unreadable at boot. Fix or remove it first.")
            << inputs[i];
        EXPECT_EQ(game_boot_options.pending(rots::boot_options::OptionId::BANK_COIN_LIMIT_GOLD), 1000) << inputs[i];

        std::ifstream in(path, std::ios::binary);
        const std::string on_disk(
            (std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        EXPECT_EQ(on_disk, inputs[i]) << "hand-edited file must remain untouched";
        std::error_code fs_error;
        EXPECT_FALSE(std::filesystem::exists(path + ".tmp", fs_error))
            << "refused write must not leave a temp file behind";
    }
}

TEST_F(BootOptionsPortableTest, FailedOpenAndRenameKeepPriorPendingEdits)
{
    const std::filesystem::path file = m_temp_dir.file_path("options");
    const std::filesystem::path blocked = m_temp_dir.file_path("blocked");
    const std::filesystem::path temporary = m_temp_dir.file_path("blocked.tmp");
    const std::string filename = file.string();
    const std::string destination = blocked.string();
    game_boot_options.load(filename.c_str());
    std::string error;
    ASSERT_TRUE(game_boot_options.set(rots::boot_options::OptionId::BANK_SLOTS, 19, &error, filename.c_str()));
    ASSERT_TRUE(game_boot_options.set(rots::boot_options::OptionId::DAILY_REBOOT_HOUR_UTC, 3, &error, filename.c_str()));

    std::error_code status;
    ASSERT_TRUE(std::filesystem::create_directory(temporary, status));
    EXPECT_FALSE(game_boot_options.set(rots::boot_options::OptionId::BANK_SLOTS, 22, &error, destination.c_str()));
    EXPECT_EQ(0u, error.find("Can't write the settings file: "));
    EXPECT_NE("Can't write the settings file: Success", error);
    EXPECT_EQ(19, game_boot_options.pending(rots::boot_options::OptionId::BANK_SLOTS));
    ASSERT_TRUE(std::filesystem::remove(temporary, status));
    ASSERT_TRUE(std::filesystem::create_directory(blocked, status));
    EXPECT_FALSE(game_boot_options.set(rots::boot_options::OptionId::BANK_SLOTS, 22, &error, destination.c_str()));
    EXPECT_FALSE(std::filesystem::exists(temporary, status));
    EXPECT_FALSE(status);
    EXPECT_EQ(19, game_boot_options.pending(rots::boot_options::OptionId::BANK_SLOTS));
    EXPECT_EQ(19, game_boot_options.running(rots::boot_options::OptionId::BANK_SLOTS));
    game_boot_options.load(filename.c_str());
    EXPECT_EQ(19, game_boot_options.running(rots::boot_options::OptionId::BANK_SLOTS));
    EXPECT_EQ(3, game_boot_options.running(rots::boot_options::OptionId::DAILY_REBOOT_HOUR_UTC));
}

TEST_F(BootOptionsPortableTest, DeliversOrderedWarningsAndRollsThemBackOnMalformedInput)
{
    class Recorder final : public rots::diagnostic_log::DiagnosticLogger {
    public:
        void log(rots::diagnostic_log::Severity severity, std::string_view message) noexcept override
        {
            EXPECT_EQ(rots::diagnostic_log::Severity::WARNING, severity);
            messages.emplace_back(message);
        }
        std::vector<std::string> messages; // Synchronous copies in delivery order.
    };
    Recorder recorder;
    BootOptionsHostAdapter adapter(recorder);
    const std::string path = m_temp_dir.file_path("options").string();
    std::ofstream(path) << R"({"unknown":true,"bank_slots":101,"daily_reboot_hour_utc":8})";
    adapter.load(path.c_str());
    EXPECT_FALSE(adapter.file_unreadable());
    EXPECT_EQ(8, adapter.running(rots::boot_options::OptionId::DAILY_REBOOT_HOUR_UTC));
    EXPECT_EQ(10, game_boot_options.running(rots::boot_options::OptionId::DAILY_REBOOT_HOUR_UTC));
    ASSERT_EQ(2u, recorder.messages.size());
    EXPECT_EQ("BOOT OPTIONS: unknown: unknown setting - ignored", recorder.messages[0]);
    EXPECT_EQ("BOOT OPTIONS: bank_slots: 101 out of range 1-100 - default 10 used", recorder.messages[1]);

    recorder.messages.clear();
    std::ofstream(path) << R"({"unknown":true,"bank_slots":1.5})";
    adapter.load(path.c_str());
    EXPECT_TRUE(adapter.file_unreadable());
    EXPECT_EQ(10, adapter.pending(rots::boot_options::OptionId::DAILY_REBOOT_HOUR_UTC));
    ASSERT_EQ(1u, recorder.messages.size());
    EXPECT_EQ("BOOT OPTIONS: file unreadable - defaults used", recorder.messages.front());
}

TEST_F(BootOptions, StaffCommandListsSettingsAndSaysWhenAChangeTakesEffect)
{
    rots_tests::TemporaryWorkingDirectory directory;
    ASSERT_FALSE(HasFailure());
    std::error_code error;
    ASSERT_TRUE(std::filesystem::create_directory("misc", error)) << error.message();
    game_boot_options.load();

    char_data staff { };
    clear_char(&staff, MOB_VOID);
    ClearedCharacterRelease release(&staff);
    descriptor_data descriptor { };
    descriptor.connected = CON_PLYNG;
    descriptor.character = &staff;
    staff.desc = &descriptor;
    char staff_name[] = "Tester";
    staff.player.name = staff_name;
    const auto command = [&](std::string input) -> std::string {
        TestDescriptorRelease cleanup(&descriptor);
        descriptor.output = descriptor.small_outbuf;
        descriptor.small_outbuf[0] = '\0';
        descriptor.bufptr = 0;
        descriptor.bufspace = SMALL_BUFSIZE - 1;
        do_gameoptions(&staff, input.data(), nullptr, 0, 0);
        return std::string(descriptor.output);
    };
    EXPECT_EQ("No such setting. Type 'gameoptions' for the list.\n\r", command("BANK_SLOTS 42"));
    EXPECT_EQ("Usage: gameoptions <name> <number>\n\r", command("bank_slots 42bad"));
    EXPECT_EQ("bank_slots must be 1-100.\n\r", command("bank_slots 101"));
    EXPECT_FALSE(std::filesystem::exists(BOOT_OPTIONS_PATH, error));
    EXPECT_FALSE(error) << error.message();
    EXPECT_EQ("bank_slots set to 42. It takes effect now.\n\r", command("bank_slots 42"));
    EXPECT_EQ("daily_reboot_hour_utc set to 7. It takes effect at the next reboot.\n\r",
        command("daily_reboot_hour_utc 7"));
    EXPECT_EQ("Usage: gameoptions <name> <text>, or 'none' to empty it\n\r", command("live_lib"));
    EXPECT_NE(std::string::npos, command("").find("\n\rlive_lib: (empty)\n\r"));
    EXPECT_EQ("live_lib: no object files can be read in\n\r  /live lib/world/obj\n\r", command("live_lib /live lib  "));
    EXPECT_NE(std::string::npos, command("").find("\n\rlive_lib: (empty)\n\r")) << "a refused value changes nothing";
    const TempLib live;
    std::filesystem::rename(live.path(), live.path() + " copy", error);
    ASSERT_FALSE(error) << error.message();
    const std::string spaced_path = live.path() + " copy";
    EXPECT_EQ("live_lib set to " + spaced_path + ".\n\rIt takes effect now.\n\r", command("live_lib " + spaced_path + "  "));
    EXPECT_NE(std::string::npos, command("").find("\n\rlive_lib: " + spaced_path + "\n\r"));
    EXPECT_EQ("live_lib set to empty.\n\rIt takes effect now.\n\r", command("live_lib none"));
    const std::string listing = command("");
    EXPECT_EQ(0u, listing.find("Setting                  Now  Default  Range     What it does\n\r"));
    EXPECT_NE(std::string::npos, listing.find("bank_slots                42       10  1-100     Item slots in each vault\n\r")) << listing;
    EXPECT_NE(std::string::npos,
        listing.find("daily_reboot_hour_utc     10       10  0-23      Reboot/fee hour (at reboot)\n\r  After reboot: 7\n\r"))
        << listing;
    game_boot_options.load();
    EXPECT_EQ(42, game_boot_options.running(rots::boot_options::OptionId::BANK_SLOTS));

    std::ofstream(BOOT_OPTIONS_PATH) << "{";
    game_boot_options.load();
    EXPECT_EQ(0u, command("").find("The settings file was unreadable at boot: defaults are in use, and no\n\r"));
    EXPECT_EQ("The settings file was unreadable at boot. Fix or remove it first.\n\r", command("bank_slots 50"));
    staff.player.name = nullptr;
    staff.desc = nullptr;
}

TEST_F(BootOptions, DistinguishesAnEmptyFileFromAnOpenedPathThatCannotBeRead)
{
    using rots::boot_options::OptionId;
    const std::string empty = m_temp_dir.file_path("empty").string();
    const std::filesystem::path folder = m_temp_dir.file_path("folder");
    const std::string unreadable = folder.string();
    std::error_code status;
    ASSERT_TRUE(std::filesystem::create_directory(folder, status)) << status.message();
    ASSERT_TRUE(std::ofstream(empty).good());

    std::string error;
    game_boot_options.load(empty.c_str());
    EXPECT_FALSE(game_boot_options.file_unreadable());
    EXPECT_EQ(10, game_boot_options.running(OptionId::BANK_SLOTS));
    ASSERT_TRUE(game_boot_options.set(OptionId::BANK_SLOTS, 42, &error, empty.c_str())) << error;

    // Linux opens directories for reading as files, then fails on the first read.
    game_boot_options.load(unreadable.c_str());
    EXPECT_TRUE(game_boot_options.file_unreadable());
    EXPECT_EQ(10, game_boot_options.pending(OptionId::BANK_SLOTS));
    EXPECT_FALSE(game_boot_options.set(OptionId::BANK_SLOTS, 33, &error, unreadable.c_str()));
    EXPECT_EQ("The settings file was unreadable at boot. Fix or remove it first.", error);
    EXPECT_TRUE(std::filesystem::is_directory(folder, status));
    EXPECT_FALSE(status);
}

TEST_F(BootOptions, BlocksReplacementWhenFileStatusFailsAndRecoversAfterRemoval)
{
    using rots::boot_options::OptionId;
    const std::filesystem::path path = m_temp_dir.file_path("options");
    // A loop makes the status query fail even when the test runs as root.
    std::error_code status;
    std::filesystem::create_symlink(path.filename(), path, status);
    ASSERT_FALSE(status) << status.message();
    ASSERT_FALSE(std::filesystem::exists(path, status));
    ASSERT_EQ(std::errc::too_many_symbolic_link_levels, status);

    game_boot_options.load(path.c_str());
    EXPECT_TRUE(game_boot_options.file_unreadable());
    EXPECT_EQ(10, game_boot_options.running(OptionId::BANK_SLOTS));
    std::string error;
    EXPECT_FALSE(game_boot_options.set(OptionId::BANK_SLOTS, 42, &error, path.c_str()));
    EXPECT_EQ("The settings file was unreadable at boot. Fix or remove it first.", error);
    EXPECT_EQ(10, game_boot_options.pending(OptionId::BANK_SLOTS));
    ASSERT_TRUE(std::filesystem::is_symlink(path));

    ASSERT_TRUE(std::filesystem::remove(path));
    game_boot_options.load(path.c_str());
    EXPECT_FALSE(game_boot_options.file_unreadable());
    ASSERT_TRUE(game_boot_options.set(OptionId::BANK_SLOTS, 42, &error, path.c_str())) << error;
    game_boot_options.load(path.c_str());
    EXPECT_EQ(42, game_boot_options.running(OptionId::BANK_SLOTS));
}
