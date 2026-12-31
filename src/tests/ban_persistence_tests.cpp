#include "operational_test_root.h"
#include "scoped_global.h"
#include "test_cleanup.h"
#include "test_storage.h"

#include "../ban_persistence.h"
#include "../db.h"
#include "../handler.h"
#include "../interpre.h"
#include "../utils.h"

#include <gtest/gtest.h>

#include <cstring>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

// The server declares these at its call sites.
extern ban_list_element* ban_list;
extern char* ban_types[];
extern descriptor_data* descriptor_list;
extern void* create_pointer;
void load_banned();
void write_ban_list();
ACMD(do_ban);
ACMD(do_unban);

namespace {

using rots_tests::ScopedBanRedirect;
using rots_tests::ScopedGlobal;

// A ban that shows in the list if the game reads the file itself.
constexpr char STAND_IN_BAN[] = "all stand-in.example 1 Nobody\n";

using Lines = std::vector<std::string>;

// Puts a ban in front of <in_out_bans>, allocated as the server does.
void prepend_ban(ban_list_element*& in_out_bans, int type, const char* site, long date, const char* name)
{
    ban_list_element* entry = nullptr;
    CREATE(entry, ban_list_element, 1);
    std::strncpy(entry->site, site, BANNED_SITE_LENGTH);
    std::strncpy(entry->name, name, MAX_NAME_LENGTH);
    entry->type = type;
    entry->date = date;
    entry->next = in_out_bans;
    in_out_bans = entry;
}

void release_bans(ban_list_element*& in_out_bans)
{
    while (in_out_bans != nullptr) {
        ban_list_element* const entry = in_out_bans;
        in_out_bans = entry->next;
        free_function(entry);
    }
}

// Each ban as "type site name", newest first. The date of a new ban is the moment of the test.
Lines described(const ban_list_element* bans)
{
    Lines lines;
    for (const ban_list_element* entry = bans; entry != nullptr; entry = entry->next) {
        lines.push_back(std::string(ban_types[entry->type]) + " " + entry->site + " " + entry->name);
    }
    return lines;
}

// Notes each call, and answers a load with two bans.
class BanRecorder : public BanPersistence {
public:
    void load(ban_list_element*& out_bans) override
    {
        ++load_count;
        loaded_list = &out_bans;
        out_bans = nullptr;
        prepend_ban(out_bans, BAN_NEW, ".net", 111, "Caro");
        prepend_ban(out_bans, BAN_ALL, "Edge.Example", 222, "Arin");
    }

    void save(const ban_list_element* bans) override { saves.push_back(described(bans)); }

    int load_count = 0; // How often the game asked for the bans.
    ban_list_element** loaded_list = nullptr; // Where the last load put them.
    std::vector<Lines> saves; // What each save was given, in order.
};

// An immortal who gives the ban commands. A recorder is the storage, and a stand-in lies where the
// ban file would be.
class BanStorageCalls : public testing::Test {
protected:
    void SetUp() override
    {
        ASSERT_TRUE(sandbox.enter());
        ASSERT_NO_FATAL_FAILURE(file.create(BAN_FILE, STAND_IN_BAN));
        redirect.emplace(recorder);
        clear_char(&immortal, MOB_VOID);
        immortal.player.name = immortal_name;
        immortal.player.level = LEVEL_IMPL;
        immortal.desc = &connection;
        connection.character = &immortal;
        connection.output = connection.small_outbuf;
        connection.bufspace = SMALL_BUFSIZE - 1;
    }

    void TearDown() override { release_bans(ban_list); }

    void ban(std::string argument) { do_ban(&immortal, argument.data(), nullptr, 0, 0); }

    void unban(std::string argument) { do_unban(&immortal, argument.data(), nullptr, 0, 0); }

    // Everything sent to the immortal so far.
    std::string output() const { return connection.output; }

    OperationalTestRoot sandbox; // Owns the temporary working directory.
    rots_tests::StandInFile file; // Shows whether the game touches the ban file.
    BanRecorder recorder; // The storage while the redirect lasts.
    std::optional<ScopedBanRedirect> redirect; // Reset it to use the server's files.

private:
    char immortal_name[16] = "Eru"; // Borrowed by the character.
    char_data immortal { }; // Gives the commands and is named in each new ban.
    descriptor_data connection { }; // Collects the replies.
    ClearedCharacterRelease release_immortal { &immortal }; // Frees what clear_char allocated.
    TestDescriptorRelease release_connection { &connection }; // Gives back its output buffer.
    ScopedGlobal<int> release { global_release_flag, 1 }; // Lets RELEASE free memory.
    ScopedGlobal<void*> allocation { create_pointer, nullptr }; // Restores CREATE's scratch pointer.
    ScopedGlobal<ban_list_element*> bans { ban_list, nullptr }; // Starts without bans.
    ScopedGlobal<descriptor_data*> descriptors { descriptor_list, nullptr }; // Nobody reads the staff log.
};

TEST_F(BanStorageCalls, LoadingAsksTheStorageOnceToFillTheServersList)
{
    testing::internal::CaptureStderr();
    load_banned();
    EXPECT_EQ(testing::internal::GetCapturedStderr(), "");

    EXPECT_EQ(recorder.load_count, 1);
    EXPECT_EQ(recorder.loaded_list, &ban_list);
    EXPECT_EQ(described(ban_list), Lines({ "all Edge.Example Arin", "new .net Caro" }));
    EXPECT_EQ(recorder.saves, std::vector<Lines> { });
    file.expect_untouched();
}

TEST_F(BanStorageCalls, WritingSavesTheListOnceNewestFirstEvenWhenItIsEmpty)
{
    prepend_ban(ban_list, BAN_SELECT, "example", 111, "Bele");
    prepend_ban(ban_list, BAN_NEW, "other.net", 222, "Caro");
    write_ban_list();
    const Lines both { "new other.net Caro", "select example Bele" };
    EXPECT_EQ(recorder.saves, std::vector<Lines> { both });
    EXPECT_EQ(described(ban_list), both) << "Saving must not change the list";

    release_bans(ban_list);
    recorder.saves.clear();
    write_ban_list();
    EXPECT_EQ(recorder.saves, std::vector<Lines> { Lines { } });
    EXPECT_EQ(recorder.load_count, 0);
    file.expect_untouched();
}

TEST_F(BanStorageCalls, BanAndUnbanEachSaveOnceAfterTheChange)
{
    ban("all Edge.Example");
    const Lines first_ban { "all edge.example Eru" };
    EXPECT_EQ(recorder.saves, std::vector<Lines> { first_ban });

    recorder.saves.clear();
    ban("new other.net");
    const Lines both_bans { "new other.net Eru", "all edge.example Eru" };
    EXPECT_EQ(recorder.saves, std::vector<Lines> { both_bans });

    recorder.saves.clear();
    unban("EDGE.example");
    const Lines second_ban { "new other.net Eru" };
    EXPECT_EQ(recorder.saves, std::vector<Lines> { second_ban });

    recorder.saves.clear();
    unban("other.net");
    EXPECT_EQ(recorder.saves, std::vector<Lines> { Lines { } }) << "The last unban saves an empty list";
    file.expect_untouched();
}

TEST_F(BanStorageCalls, ARefusedBanOrUnbanSavesNothing)
{
    prepend_ban(ban_list, BAN_NEW, "other.net", 111, "Caro");
    ban("all OTHER.net");
    ban("some example");
    ban("all two words");
    ban("all");
    ban("");
    unban("example");
    unban("");
    EXPECT_NE(output().find("That site is not currently banned."), std::string::npos) << output();
    EXPECT_EQ(recorder.saves, std::vector<Lines> { });
    EXPECT_EQ(described(ban_list), Lines({ "new other.net Caro" }));
    file.expect_untouched();
}

TEST_F(BanStorageCalls, WithoutARedirectBansUseTheServersFile)
{
    redirect.reset();
    ban_list_element* saved = nullptr;
    prepend_ban(saved, BAN_SELECT, "example", 111, "Bele");
    prepend_ban(saved, BAN_NEW, "other.net", 222, "Caro");
    storage().bans.save(saved);
    release_bans(saved);
    std::ifstream input(BAN_FILE, std::ios::binary);
    const std::string bytes(std::istreambuf_iterator<char> { input }, { });
    EXPECT_EQ(bytes, "select example 111 Bele\nnew other.net 222 Caro\n");

    ban_list_element* loaded = nullptr;
    storage().bans.load(loaded);
    EXPECT_EQ(described(loaded), Lines({ "new other.net Caro", "select example Bele" }));
    release_bans(loaded);
    EXPECT_EQ(ban_list, nullptr) << "The bans belong in the list the caller named";
    EXPECT_EQ(recorder.load_count, 0);
    EXPECT_EQ(recorder.saves, std::vector<Lines> { });
}

TEST_F(BanStorageCalls, AnEndedRedirectReturnsBansToTheEarlierDestination)
{
    BanRecorder inner_recorder;
    {
        const ScopedBanRedirect inner_redirect(inner_recorder);
        storage().bans.save(nullptr);
    }
    EXPECT_EQ(inner_recorder.saves.size(), 1u);
    EXPECT_EQ(recorder.saves.size(), 0u);

    storage().bans.save(nullptr);
    EXPECT_EQ(inner_recorder.saves.size(), 1u);
    EXPECT_EQ(recorder.saves.size(), 1u);
}

} // namespace
