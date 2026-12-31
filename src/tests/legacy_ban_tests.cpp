#include "../db.h"
#include "../handler.h"
#include "../interpre.h"
#include "../utils.h"
#include "operational_test_root.h"
#include "rots/staff_codecs/ban_codec.h"
#include "scoped_global.h"
#include "test_cleanup.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The server declares these at its call sites.
extern ban_list_element* ban_list;
extern void* create_pointer;
void load_banned();
void write_ban_list();
int isbanned(char* hostname);
int valid_name(char* newname);
extern int top_of_mobt;
extern int top_of_objt;
extern descriptor_data* descriptor_list;
ACMD(do_ban);
ACMD(do_unban);

namespace {

// Release only the entries that load_banned allocated for this test.
void clear_test_bans()
{
    while (ban_list) {
        ban_list_element* entry = ban_list;
        ban_list = entry->next;
        free_function(entry);
    }
}

// Each load prepends rows and discards the old head, so start every load with an empty list.
class LegacyBan : public testing::Test {
protected:
    void SetUp() override
    {
        testing::Test::SetUp();
        ASSERT_TRUE(sandbox.enter());
    }

    void TearDown() override
    {
        clear_test_bans();
        testing::Test::TearDown();
    }

    // Supply exactly the bytes an administrator left on disk.
    void load_text(std::string_view text)
    {
        ASSERT_EQ(ban_list, nullptr);
        std::ofstream output(BAN_FILE, std::ios::binary);
        output << text;
        output.close();
        ASSERT_TRUE(output.good());
        load_banned();
    }

    // Verify every column, the reverse list order and the absence of any extra rows.
    void check_loaded_rows()
    {
        const ban_list_element* newest = ban_list;
        ASSERT_NE(newest, nullptr);
        EXPECT_EQ(newest->type, 3);
        EXPECT_STREQ(newest->site, "edge.example");
        EXPECT_EQ(newest->date, 333);
        EXPECT_STREQ(newest->name, "Arin");
        const ban_list_element* middle = newest->next;
        ASSERT_NE(middle, nullptr);
        EXPECT_EQ(middle->type, 2);
        EXPECT_STREQ(middle->site, "example");
        EXPECT_EQ(middle->date, 222);
        EXPECT_STREQ(middle->name, "Bele");
        const ban_list_element* oldest = middle->next;
        ASSERT_NE(oldest, nullptr);
        EXPECT_EQ(oldest->type, 1);
        EXPECT_STREQ(oldest->site, ".net");
        EXPECT_EQ(oldest->date, 111);
        EXPECT_STREQ(oldest->name, "Caro");
        EXPECT_EQ(oldest->next, nullptr);
    }

private:
    OperationalTestRoot sandbox; // Keeps every read and write away from the server files.
    rots_tests::ScopedGlobal<void*> allocation { create_pointer, nullptr }; // Restore the allocator scratch pointer.
    rots_tests::ScopedGlobal<ban_list_element*> previous { ban_list, nullptr }; // Restore the caller's list.
};

TEST_F(LegacyBan, MissingFileReportsAnOpenErrorWithoutCreatingIt)
{
    testing::internal::CaptureStderr();
    load_banned();
    const std::string diagnostic = testing::internal::GetCapturedStderr();
    EXPECT_NE(diagnostic.find("Unable to open banfile"), std::string::npos);
    EXPECT_EQ(ban_list, nullptr);
    std::error_code error;
    EXPECT_FALSE(std::filesystem::exists(BAN_FILE, error));
    EXPECT_FALSE(error) << error.message();
}

TEST_F(LegacyBan, AMissingFileEmptiesTheListWithoutTouchingTheOldEntry)
{
    ban_list_element old_entry { "Caro", ".net", BAN_NEW, 111, nullptr };
    ban_list = &old_entry;
    testing::internal::CaptureStderr();
    load_banned();
    testing::internal::GetCapturedStderr();
    // The fixture frees whatever is left in the list, and this entry is not on the heap.
    const ban_list_element* const loaded = std::exchange(ban_list, nullptr);
    EXPECT_EQ(loaded, nullptr);
    EXPECT_STREQ(old_entry.name, "Caro");
    EXPECT_STREQ(old_entry.site, ".net");
    EXPECT_EQ(old_entry.type, BAN_NEW);
    EXPECT_EQ(old_entry.date, 111);
    EXPECT_EQ(old_entry.next, nullptr);
}

TEST_F(LegacyBan, EmptyFileLoadsAndSavesAnEmptyList)
{
    ASSERT_NO_FATAL_FAILURE(load_text(""));
    EXPECT_EQ(ban_list, nullptr);
    write_ban_list();
    std::error_code error;
    EXPECT_EQ(std::filesystem::file_size(BAN_FILE, error), 0u);
    EXPECT_FALSE(error) << error.message();
}

TEST_F(LegacyBan, PrependsRowsAndWritesNormalizedTextInOriginalOrderAcrossReloads)
{
    ASSERT_NO_FATAL_FAILURE(load_text(" \tnew  .net 111 Caro\r\nselect\texample 222 Bele\n\n"
                                      "all edge.example 333 Arin"));
    ASSERT_NO_FATAL_FAILURE(check_loaded_rows());
    write_ban_list();
    std::ifstream input(BAN_FILE, std::ios::binary);
    ASSERT_TRUE(input.good());
    const std::string bytes(std::istreambuf_iterator<char> { input }, { });
    ASSERT_EQ(bytes, "new .net 111 Caro\nselect example 222 Bele\nall edge.example 333 Arin\n");
    clear_test_bans();
    load_banned();
    check_loaded_rows();
}

TEST_F(LegacyBan, WritesRowsTheImporterDecodesFieldForField)
{
    const std::string longest_site(BANNED_SITE_LENGTH, 's');
    const std::string longest_name(MAX_NAME_LENGTH, 'N');
    const std::string text = "all edge.example 111 Arin\nselect Mixed.Example 222 Bele\nnew "
        + longest_site + " 333 " + longest_name + "\n";
    ASSERT_NO_FATAL_FAILURE(load_text(text));
    write_ban_list();

    std::ifstream input(BAN_FILE, std::ios::binary);
    ASSERT_TRUE(input.good());
    const std::istreambuf_iterator<char> first(input);
    const std::istreambuf_iterator<char> last;
    const std::string bytes(first, last);
    const rots::staff_codecs::Result<rots::staff_codecs::BanRecords> decoded = rots::staff_codecs::decode_legacy_bans(bytes);
    ASSERT_TRUE(decoded);
    const std::vector<rots::persistence_dto::BanRecord>& bans = decoded.value()->entries;
    ASSERT_EQ(bans.size(), 3u);
    // The server keeps the newest ban first, and the importer the oldest.
    const ban_list_element* expected = ban_list;
    for (std::size_t remaining = bans.size(); remaining > 0; --remaining) {
        SCOPED_TRACE(remaining);
        ASSERT_NE(expected, nullptr);
        const rots::persistence_dto::BanRecord& ban = bans[remaining - 1];
        EXPECT_EQ(ban.level, expected->type);
        EXPECT_EQ(ban.site, expected->site);
        EXPECT_EQ(ban.created_at, expected->date);
        EXPECT_EQ(ban.actor, expected->name);
        expected = expected->next;
    }
    EXPECT_EQ(expected, nullptr);
    EXPECT_EQ(bans.back().site, longest_site);
    EXPECT_EQ(bans.back().actor, longest_name);
}

TEST_F(LegacyBan, MalformedDateStopsTheScanAtTheCompletePrefix)
{
    ASSERT_NO_FATAL_FAILURE(load_text("new first 17 Arin\nselect second bad Bele\nall third 21 Caro\n"));
    ASSERT_NE(ban_list, nullptr);
    EXPECT_EQ(ban_list->type, BAN_NEW);
    EXPECT_STREQ(ban_list->site, "first");
    EXPECT_EQ(ban_list->date, 17);
    EXPECT_STREQ(ban_list->name, "Arin");
    EXPECT_EQ(ban_list->next, nullptr);
}

TEST_F(LegacyBan, FailedSaveReportsTheErrorAndLeavesRestrictionsInMemory)
{
    ASSERT_NO_FATAL_FAILURE(load_text("new .net 111 Caro\nselect example 222 Bele\nall edge.example 333 Arin\n"));
    std::error_code error;
    std::filesystem::rename("misc", "saved", error);
    ASSERT_FALSE(error) << error.message();
    const std::ofstream blocker("misc");
    ASSERT_TRUE(blocker.good());
    testing::internal::CaptureStderr();
    write_ban_list();
    const std::string diagnostic = testing::internal::GetCapturedStderr();
    EXPECT_NE(diagnostic.find("write_ban_list"), std::string::npos);
    check_loaded_rows();
}

TEST_F(LegacyBan, LowercasesHostsInPlaceAndUsesTheStrongestMatchingSubstring)
{
    ASSERT_NO_FATAL_FAILURE(load_text("select example 222 Bele\nall edge.example 333 Arin\n"
                                      "new .net 111 Caro\nall UPPER 444 Dena\n"));
    char empty[] = "";
    char unmatched[] = "Other.COM";
    char uppercase_site[] = "UPPER";
    char weakest[] = "Other.NET";
    char intermediate[] = "A.EXAMPLE.net";
    char strongest[] = "outside-EDGE.Example.NET";
    EXPECT_EQ(isbanned(nullptr), BAN_NOT);
    EXPECT_EQ(isbanned(empty), BAN_NOT);
    EXPECT_EQ(isbanned(unmatched), BAN_NOT);
    EXPECT_STREQ(unmatched, "other.com");
    EXPECT_EQ(isbanned(uppercase_site), BAN_NOT);
    EXPECT_STREQ(uppercase_site, "upper");
    EXPECT_EQ(isbanned(weakest), BAN_NEW);
    EXPECT_EQ(isbanned(intermediate), BAN_SELECT);
    EXPECT_EQ(isbanned(strongest), BAN_ALL);
    EXPECT_STREQ(strongest, "outside-edge.example.net");
}

// An immortal at the keyboard, whose ban commands the tests type.
class BanCommands : public LegacyBan {
protected:
    void SetUp() override
    {
        LegacyBan::SetUp();
        clear_char(&immortal, MOB_VOID);
        immortal.player.name = immortal_name;
        immortal.player.level = LEVEL_IMPL;
        immortal.desc = &connection;
        connection.character = &immortal;
        connection.output = connection.small_outbuf;
        connection.bufspace = SMALL_BUFSIZE - 1;
    }

    void TearDown() override
    {
        release_test_descriptor(&connection);
        release_cleared_character(&immortal);
        LegacyBan::TearDown();
    }

    void ban(std::string argument) { do_ban(&immortal, argument.data(), nullptr, 0, 0); }

    void unban(std::string argument) { do_unban(&immortal, argument.data(), nullptr, 0, 0); }

    // Each saved line without its date, which is the moment of the ban.
    static std::vector<std::string> saved_bans()
    {
        std::vector<std::string> bans;
        std::ifstream input(BAN_FILE);
        std::string kind;
        std::string site;
        std::string date;
        std::string name;
        while (input >> kind >> site >> date >> name) {
            bans.push_back(kind + " " + site + " " + name);
        }
        return bans;
    }

private:
    char immortal_name[16] = "Eru"; // Storage borrowed by the character.
    char_data immortal { }; // Types the commands and is recorded as the one who banned.
    descriptor_data connection { }; // Captures the replies.
    rots_tests::ScopedGlobal<descriptor_data*> connections { descriptor_list, nullptr }; // Nobody reads the staff log.
};

TEST_F(BanCommands, BanningAndUnbanningEachWriteTheFileAtOnce)
{
    ban("all Edge.Example");
    EXPECT_EQ(saved_bans(), std::vector<std::string>({ "all edge.example Eru" }));
    ban("new other.net");
    EXPECT_EQ(saved_bans(), std::vector<std::string>({ "all edge.example Eru", "new other.net Eru" }));
    unban("EDGE.example");
    EXPECT_EQ(saved_bans(), std::vector<std::string>({ "new other.net Eru" }));
}

TEST_F(BanCommands, ARefusedBanOrUnbanWritesNothing)
{
    ASSERT_NO_FATAL_FAILURE(load_text("new  .net 111 Caro\n"));
    ban("all .NET");
    ban("some other.net");
    unban("other.net");
    std::ifstream input(BAN_FILE, std::ios::binary);
    const std::string bytes(std::istreambuf_iterator<char> { input }, { });
    EXPECT_EQ(bytes, "new  .net 111 Caro\n") << "The doubled space is lost by any rewrite";
}

// Names are checked against a list the staff may edit while the game runs.
class RefusedNames : public testing::Test {
protected:
    void SetUp() override
    {
        testing::Test::SetUp();
        ASSERT_TRUE(sandbox.enter());
    }

    static void write_list(std::string_view text)
    {
        std::ofstream output(XNAME_FILE, std::ios::binary);
        output << text;
        output.close();
        ASSERT_TRUE(output.good());
    }

    static bool is_allowed(std::string name) { return valid_name(name.data()) != 0; }

private:
    OperationalTestRoot sandbox; // Keeps every read away from the server files.
    rots_tests::ScopedGlobal<void*> allocation { create_pointer, nullptr }; // Restore the allocator scratch pointer.
    rots_tests::ScopedGlobal<int> last_mob { top_of_mobt, 0 }; // No mob keyword refuses a name here.
    rots_tests::ScopedGlobal<int> last_object { top_of_objt, 0 }; // Nor does an object's.
    rots_tests::ScopedGlobal<descriptor_data*> connections { descriptor_list, nullptr }; // Nobody reads the staff log.
};

TEST_F(RefusedNames, TheListIsReadAgainAtEveryCheck)
{
    ASSERT_NO_FATAL_FAILURE(write_list("morgoth\nsauron\n"));
    EXPECT_FALSE(is_allowed("Sauronson"));
    EXPECT_TRUE(is_allowed("Barliman"));
    ASSERT_NO_FATAL_FAILURE(write_list("barli\n"));
    EXPECT_TRUE(is_allowed("Sauronson"));
    EXPECT_FALSE(is_allowed("Barliman"));
}

TEST_F(RefusedNames, EveryNamePassesWithoutTheList)
{
    EXPECT_TRUE(is_allowed("all"));
    ASSERT_NO_FATAL_FAILURE(write_list("morgoth\n"));
    EXPECT_FALSE(is_allowed("all"));
}

} // namespace
