#include "../account_errors.h"
#include "../account_management.h"
#include "../character_json.h"
#include "../char_utils.h"
#include "../db.h"
#include "../exploits_json.h"
#include "../handler.h"
#include "rots/typed_commands/input_command_list.h"
#include "../interpre.h"
#include "../limits.h"
#include "../obj2html.h"
#include "../objects_json.h"
#include "../owned_character.h"
#include "../structs.h"
#include "../utils.h"

#include "AccountRecordOnDiskBuilder.h"
#include "temporary_working_directory.h"
#include "test_cleanup.h"

#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits.h>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>

ACMD(do_account);
ACMD(do_advance);
ACMD(do_return);
ACMD(do_shutdown);
ACMD(do_top);
ACMD(do_whoacct);
ACMD(do_obj2html);
ACMD(do_register);
ACMD(do_wizset);
ACMD(do_wizstat);
extern struct player_index_element* player_table;
extern struct descriptor_data* descriptor_list;
extern struct char_data* character_list;
extern int top_of_p_table;
void clear_char(struct char_data* ch, int mode);
bool save_player(struct char_data* ch, int load_room, int index_pos);
void store_to_char(const struct char_file_u* st, struct char_data* ch);
extern command_info cmd_info[];
void assign_command_pointers(void);
int old_search_block(const char* argument, int begin, unsigned int length, const char** list, int mode);

namespace {

char_file_u make_stored_character(const char* name, int level = 12, int race = 2)
{
    char_file_u stored_character {};
    std::snprintf(stored_character.name, sizeof(stored_character.name), "%s", name);
    stored_character.level = level;
    stored_character.race = race;
    stored_character.specials2.idnum = 1234;
    return stored_character;
}

class TemporaryDirectory {
public:
    TemporaryDirectory()
    {
        char directory_template[] = "/tmp/rots-act-wiz-tests-XXXXXX";
        char* created_path = mkdtemp(directory_template);
        EXPECT_NE(created_path, nullptr);
        if (created_path != nullptr)
            m_path = created_path;
    }

    ~TemporaryDirectory()
    {
        if (!m_path.empty()) {
            const std::string command = "rm -rf '" + m_path + "'";
            std::system(command.c_str());
        }
    }

    const std::string& path() const { return m_path; }

private:
    std::string m_path;
};

class ScopedWorkingDirectory {
public:
    explicit ScopedWorkingDirectory(const std::string& path)
    {
        char buffer[PATH_MAX];
        char* current_working_directory = getcwd(buffer, sizeof(buffer));
        EXPECT_NE(current_working_directory, nullptr);
        if (current_working_directory != nullptr)
            m_original_path = buffer;

        EXPECT_EQ(chdir(path.c_str()), 0);
    }

    ~ScopedWorkingDirectory()
    {
        if (!m_original_path.empty())
            EXPECT_EQ(chdir(m_original_path.c_str()), 0);
    }

private:
    std::string m_original_path;
};

class ScopedPlayerTableEntry {
public:
    explicit ScopedPlayerTableEntry(const char* name)
        : m_previous_player_table(player_table)
        , m_previous_top_of_p_table(top_of_p_table)
    {
        // A rename grows the table through inc_p_table, which frees it and allocates the
        // replacement with CREATE, so the table is allocated and released the same way.
        CREATE(player_table, player_index_element, 1);
        top_of_p_table = 0;
        player_table[0].name = strdup(name);
    }

    ~ScopedPlayerTableEntry()
    {
        /* A rename or migration may have added entries after the first. */
        for (int index = 0; index <= top_of_p_table; ++index)
            free(player_table[index].name);
        free(player_table);
        player_table = m_previous_player_table;
        top_of_p_table = m_previous_top_of_p_table;
    }

private:
    player_index_element* m_previous_player_table;
    int m_previous_top_of_p_table;
};

class ScopedDescriptorList {
public:
    ScopedDescriptorList()
        : m_previous_descriptor_list(descriptor_list)
    {
        descriptor_list = nullptr;
    }

    ~ScopedDescriptorList()
    {
        descriptor_list = m_previous_descriptor_list;
    }

private:
    descriptor_data* m_previous_descriptor_list;
};

class ScopedCharacterList {
public:
    ScopedCharacterList()
        : m_previous_character_list(character_list)
    {
        character_list = nullptr;
    }

    ~ScopedCharacterList()
    {
        character_list = m_previous_character_list;
    }

private:
    char_data* m_previous_character_list;
};

descriptor_data make_descriptor()
{
    descriptor_data descriptor {};
    descriptor.output = descriptor.small_outbuf;
    descriptor.small_outbuf[0] = '\0';
    descriptor.bufptr = 0;
    descriptor.bufspace = SMALL_BUFSIZE - 1;
    descriptor.connected = CON_PLYNG;
    return descriptor;
}

char_data* attach_active_character(
    descriptor_data* descriptor, const char* name, int level, long idnum, int race = RACE_HUMAN)
{
    owned_character character;
    character->player.name = strdup(name);
    character->player.level = level;
    character->player.race = race;
    character->specials2.idnum = idnum;
    character->desc = descriptor;
    // The descriptor holds the character from here, and the test frees it through the descriptor.
    descriptor->character = character.release();
    return descriptor->character;
}

std::string read_file_contents(const std::string& path)
{
    FILE* file = std::fopen(path.c_str(), "rb");
    EXPECT_NE(file, nullptr);
    if (file == nullptr)
        return "";

    std::string contents;
    char buffer[256];
    while (true) {
        const size_t bytes_read = std::fread(buffer, sizeof(char), sizeof(buffer), file);
        if (bytes_read > 0)
            contents.append(buffer, bytes_read);
        if (bytes_read < sizeof(buffer)) {
            EXPECT_EQ(std::ferror(file), 0);
            break;
        }
    }

    EXPECT_EQ(std::fclose(file), 0);
    return contents;
}

void write_text_file(const std::string& path, const std::string& contents)
{
    FILE* file = std::fopen(path.c_str(), "wb");
    ASSERT_NE(file, nullptr);
    ASSERT_EQ(std::fwrite(contents.data(), sizeof(char), contents.size(), file), contents.size());
    ASSERT_EQ(std::fclose(file), 0);
}

std::string write_valid_legacy_player_file(const std::string& root_directory, const char_file_u& stored_character)
{
    ScopedWorkingDirectory working_directory(root_directory);
    player_index_element* previous_player_table = player_table;
    const int previous_top_of_p_table = top_of_p_table;

    player_table = new player_index_element[1] {};
    top_of_p_table = 0;
    player_table[0].name = strdup(stored_character.name);
    player_table[0].level = stored_character.level;
    player_table[0].race = stored_character.race;
    player_table[0].idnum = stored_character.specials2.idnum;
    player_table[0].log_time = stored_character.last_logon;
    player_table[0].flags = stored_character.specials2.act;

    owned_character character;

    char_file_u mutable_store = stored_character;
    store_to_char(&mutable_store, character);

    descriptor_data descriptor {};
    std::snprintf(descriptor.pwd, sizeof(descriptor.pwd), "%s", "LegacyPw1");
    std::snprintf(descriptor.host, sizeof(descriptor.host), "%s", "test-host");
    character->desc = &descriptor;

    save_player(character, stored_character.specials2.load_room, 0);
    const std::string generated_path = player_table[0].ch_file;
    const std::string player_text = read_file_contents(generated_path);
    const std::string final_path = account::legacy_player_file_path(root_directory, stored_character.name);
    write_text_file(final_path, player_text);
    if (generated_path != final_path)
        std::remove(generated_path.c_str());

    free(player_table[0].name);
    delete[] player_table;
    player_table = previous_player_table;
    top_of_p_table = previous_top_of_p_table;
    return player_text;
}

std::string make_valid_object_bytes()
{
    objects_json::ObjectSaveData object_data;
    object_data.rent.rentcode = RENT_CRASH;
    object_data.objects.push_back(objects_json::ObjectRecord {});
    object_data.objects[0].item_number = 1234;
    object_data.objects[0].wear_pos = WEAR_HEAD;

    std::string error_message;
    std::string object_bytes;
    EXPECT_TRUE(objects_json::object_save_data_to_binary(object_data, &object_bytes, &error_message)) << error_message;
    return object_bytes;
}

exploit_record make_exploit_record(int type, const char* timestamp, const char* victim_name, int victim_level, int killer_level, int int_param)
{
    exploit_record record {};
    record.type = type;
    std::snprintf(record.chtime, sizeof(record.chtime), "%s", timestamp);
    std::snprintf(record.chVictimName, sizeof(record.chVictimName), "%s", victim_name);
    record.iVictimLevel = victim_level;
    record.iKillerLevel = killer_level;
    record.iIntParam = int_param;
    return record;
}

std::string make_valid_exploit_bytes()
{
    std::vector<exploit_record> records;
    records.push_back(make_exploit_record(EXPLOIT_LEVEL, "Mon Jan  1 00:00:00 2024", "level", 10, 0, 20));

    std::string error_message;
    std::string exploit_bytes;
    EXPECT_TRUE(exploits_json::exploit_records_to_binary(records, &exploit_bytes, &error_message)) << error_message;
    return exploit_bytes;
}

TEST(ActWiz, AccountMigrateCharFailureIsLogged)
{
    ScopedPlayerTableReset player_table_reset;
    // A migration that will not complete is a record worth keeping whoever ran it. The immortal sees
    // the reason on their screen and nobody else does -- and by the time a player reports that their
    // 1998 character never appeared, the only evidence of the attempt is whatever the log holds.
    TemporaryDirectory temp_directory;
    ScopedWorkingDirectory working_directory(temp_directory.path());
    ASSERT_EQ(mkdir("accounts", 0700), 0);
    ASSERT_EQ(mkdir("accounts/A-E", 0700), 0);

    account::AccountData created_account;
    std::string error_message;
    ASSERT_TRUE(account::create_account(".", "alpha-admin", "player@example.com", "ValidPass1", 1700010200, &created_account, &error_message)) << error_message;

    descriptor_data descriptor = make_descriptor();
    TestDescriptorRelease descriptor_release(&descriptor);
    char_data admin {};
    admin.desc = &descriptor;
    admin.player.name = strdup("tester");

    account_errors::clear();
    char migrate_command[] = "migratechar player@example.com nosuchcharacter";
    testing::internal::CaptureStderr();
    do_account(&admin, migrate_command, nullptr, 0, 0);
    const std::string logged = testing::internal::GetCapturedStderr();

    // Asserted as one string: the loader already writes its own lines to stderr while failing, so a
    // bare search for the character name passes on output that says nothing about the migration
    // having been attempted. The fixed field order is what makes this a precise query.
    EXPECT_NE(logged.find("ACCTERR migration acct=alpha-admin char=nosuchcharacter by=tester:"), std::string::npos)
        << "a failed migration must name the account, the character and who ran it; logged: " << logged;

    // And it must still be answerable when the log line has scrolled away.
    const std::vector<account_errors::Entry> recorded = account_errors::recent(10);
    ASSERT_EQ(recorded.size(), 1u);
    EXPECT_EQ(recorded[0].source, account_errors::Source::Migration);
    EXPECT_EQ(recorded[0].account, "alpha-admin");
    EXPECT_EQ(recorded[0].character, "nosuchcharacter");

    account_errors::clear();
    free(admin.player.name);
}

TEST(ActWiz, AccountErrorsListsWhatThisBootRecordedNewestFirst)
{
    // The retrieval half. Everything here already reached the log when it happened; this is for the
    // player who reports it hours later, once the lines have scrolled away.
    account_errors::clear();
    account_errors::record(account_errors::Source::Migration, "alpha-admin", "aragorn", "description exceeds 511 bytes");
    account_errors::record(account_errors::Source::Save, "alpha-admin", "legolas", "it cannot be read back");

    descriptor_data descriptor = make_descriptor();
    TestDescriptorRelease descriptor_release(&descriptor);
    char_data admin {};
    admin.desc = &descriptor;
    admin.player.name = strdup("tester");

    char errors_command[] = "errors";
    do_account(&admin, errors_command, nullptr, 0, 0);
    const std::string output = descriptor.small_outbuf;

    const std::size_t save_row = output.find("legolas");
    const std::size_t migration_row = output.find("aragorn");
    ASSERT_NE(save_row, std::string::npos) << output;
    ASSERT_NE(migration_row, std::string::npos) << output;
    EXPECT_LT(save_row, migration_row) << "newest first, so the most recent failure is at the top";
    EXPECT_NE(output.find("migration"), std::string::npos) << output;
    EXPECT_NE(output.find("save"), std::string::npos) << output;
    EXPECT_NE(output.find("it cannot be read back"), std::string::npos) << output;

    account_errors::clear();
    free(admin.player.name);
}

TEST(ActWiz, AccountErrorsShowsHowManyTimesAFailureHasRecurred)
{
    // A save refusal repeats every autosave. The row has to say that it is still happening, or a
    // single collapsed line reads like a one-off from hours ago.
    account_errors::clear();
    for (int attempt = 0; attempt < 4; ++attempt)
        account_errors::record(account_errors::Source::Save, "alpha-admin", "aragorn", "it cannot be read back");

    descriptor_data descriptor = make_descriptor();
    TestDescriptorRelease descriptor_release(&descriptor);
    char_data admin {};
    admin.desc = &descriptor;
    admin.player.name = strdup("tester");

    char errors_command[] = "errors";
    do_account(&admin, errors_command, nullptr, 0, 0);
    const std::string output = descriptor.small_outbuf;

    EXPECT_NE(output.find("x4"), std::string::npos) << "the row must show the recurrence count: " << output;

    account_errors::clear();
    free(admin.player.name);
}

TEST(ActWiz, AccountErrorsSaysSoWhenThisBootHasRecordedNothing)
{
    // A quiet boot must read as quiet. An empty report that says nothing at all is indistinguishable
    // from a command that did not work.
    account_errors::clear();

    descriptor_data descriptor = make_descriptor();
    TestDescriptorRelease descriptor_release(&descriptor);
    char_data admin {};
    admin.desc = &descriptor;
    admin.player.name = strdup("tester");

    char errors_command[] = "errors";
    do_account(&admin, errors_command, nullptr, 0, 0);

    EXPECT_NE(std::string(descriptor.small_outbuf).find("No account errors"), std::string::npos)
        << descriptor.small_outbuf;

    free(admin.player.name);
}

TEST(ActWiz, AccountErrorsShowsOnlyAsManyRowsAsAsked)
{
    account_errors::clear();
    for (int index = 0; index < 5; ++index) {
        account_errors::record(account_errors::Source::Boot, "alpha-admin",
            "char" + std::to_string(index), "unreadable");
    }

    descriptor_data descriptor = make_descriptor();
    TestDescriptorRelease descriptor_release(&descriptor);
    char_data admin {};
    admin.desc = &descriptor;
    admin.player.name = strdup("tester");

    char errors_command[] = "errors 2";
    do_account(&admin, errors_command, nullptr, 0, 0);
    const std::string output = descriptor.small_outbuf;

    EXPECT_NE(output.find("char4"), std::string::npos) << output;
    EXPECT_NE(output.find("char3"), std::string::npos) << output;
    EXPECT_EQ(output.find("char2"), std::string::npos) << "asked for two rows: " << output;
    // Saying how many were held is what stops a capped view reading as the whole truth.
    EXPECT_NE(output.find("5"), std::string::npos) << output;

    account_errors::clear();
    free(admin.player.name);
}

TEST(ActWiz, AccountCommandAcceptsEmailForShowAndMutatingSubcommands)
{
    TemporaryDirectory temp_directory;
    ScopedWorkingDirectory working_directory(temp_directory.path());
    ASSERT_EQ(mkdir("accounts", 0700), 0);
    ASSERT_EQ(mkdir("accounts/A-E", 0700), 0);

    account::AccountData created_account;
    std::string error_message;
    ASSERT_TRUE(account::create_account(".", "alpha-admin", "player@example.com", "ValidPass1", 1700010200, &created_account, &error_message)) << error_message;

    descriptor_data descriptor = make_descriptor();
    TestDescriptorRelease descriptor_release(&descriptor);
    char_data admin {};
    admin.desc = &descriptor;
    admin.player.name = strdup("tester");

    char show_command[] = "show player@example.com";
    do_account(&admin, show_command, nullptr, 0, 0);
    EXPECT_NE(std::string(descriptor.output).find("Account email: player@example.com\n\r"), std::string::npos);
    EXPECT_NE(std::string(descriptor.output).find("Internal name: alpha-admin\n\r"), std::string::npos);

    descriptor.output[0] = '\0';
    descriptor.bufptr = 0;
    descriptor.bufspace = SMALL_BUFSIZE - 1;

    char show_internal_name_command[] = "show alpha-admin";
    do_account(&admin, show_internal_name_command, nullptr, 0, 0);
    EXPECT_NE(std::string(descriptor.output).find("Account email: player@example.com\n\r"), std::string::npos);
    EXPECT_NE(std::string(descriptor.output).find("Internal name: alpha-admin\n\r"), std::string::npos);

    descriptor.output[0] = '\0';
    descriptor.bufptr = 0;
    descriptor.bufspace = SMALL_BUFSIZE - 1;

    char verify_command[] = "verify player@example.com";
    do_account(&admin, verify_command, nullptr, 0, 0);
    EXPECT_EQ(std::string(descriptor.output), "Account email verified.\n\r");

    account::AccountData verified_account;
    ASSERT_TRUE(account::read_account_file(".", "alpha-admin", &verified_account, &error_message)) << error_message;
    EXPECT_TRUE(verified_account.email_verified);

    descriptor.output[0] = '\0';
    descriptor.bufptr = 0;
    descriptor.bufspace = SMALL_BUFSIZE - 1;

    char unverify_command[] = "unverify alpha-admin";
    do_account(&admin, unverify_command, nullptr, 0, 0);
    EXPECT_EQ(std::string(descriptor.output), "Account email marked unverified.\n\r");

    account::AccountData unverified_account;
    ASSERT_TRUE(account::read_account_file(".", "alpha-admin", &unverified_account, &error_message)) << error_message;
    EXPECT_FALSE(unverified_account.email_verified);

    free(admin.player.name);
}

TEST(ActWiz, AccountCommandUsesIdentifierLookupForAdditionalMutatingSubcommands)
{
    TemporaryDirectory temp_directory;
    ScopedWorkingDirectory working_directory(temp_directory.path());
    ASSERT_EQ(mkdir("accounts", 0700), 0);
    ASSERT_EQ(mkdir("accounts/A-E", 0700), 0);

    account::AccountData created_account;
    std::string error_message;
    ASSERT_TRUE(account::create_account(".", "alpha-admin", "player@example.com", "ValidPass1", 1700010200, &created_account, &error_message)) << error_message;

    descriptor_data descriptor = make_descriptor();
    TestDescriptorRelease descriptor_release(&descriptor);
    char_data admin {};
    admin.desc = &descriptor;
    admin.player.name = strdup("tester");

    char block_command[] = "block player@example.com Testing block reason";
    do_account(&admin, block_command, nullptr, 0, 0);
    EXPECT_EQ(std::string(descriptor.output), "Account blocked.\n\r");

    account::AccountData blocked_account;
    ASSERT_TRUE(account::read_account_file(".", "alpha-admin", &blocked_account, &error_message)) << error_message;
    EXPECT_TRUE(blocked_account.blocked);
    EXPECT_EQ(blocked_account.block_reason, "Testing block reason");

    descriptor.output[0] = '\0';
    descriptor.bufptr = 0;
    descriptor.bufspace = SMALL_BUFSIZE - 1;

    char unblock_command[] = "unblock alpha-admin";
    do_account(&admin, unblock_command, nullptr, 0, 0);
    EXPECT_EQ(std::string(descriptor.output), "Account unblocked.\n\r");

    account::AccountData unblocked_account;
    ASSERT_TRUE(account::read_account_file(".", "alpha-admin", &unblocked_account, &error_message)) << error_message;
    EXPECT_FALSE(unblocked_account.blocked);

    descriptor.output[0] = '\0';
    descriptor.bufptr = 0;
    descriptor.bufspace = SMALL_BUFSIZE - 1;

    char passwd_command[] = "passwd player@example.com NewValid9";
    do_account(&admin, passwd_command, nullptr, 0, 0);
    EXPECT_EQ(std::string(descriptor.output), "Account password reset.\n\r");

    account::AccountData reset_account;
    ASSERT_TRUE(account::read_account_file(".", "alpha-admin", &reset_account, &error_message)) << error_message;
    EXPECT_TRUE(account::verify_password("NewValid9", reset_account.password_hash));

    descriptor.output[0] = '\0';
    descriptor.bufptr = 0;
    descriptor.bufspace = SMALL_BUFSIZE - 1;

    char addchar_command[] = "addchar player@example.com aragorn";
    do_account(&admin, addchar_command, nullptr, 0, 0);
    EXPECT_EQ(std::string(descriptor.output), "Character linked to account.\n\r");

    account::AccountData linked_account;
    ASSERT_TRUE(account::read_account_file(".", "alpha-admin", &linked_account, &error_message)) << error_message;
    EXPECT_TRUE(account::account_has_character(linked_account, "aragorn"));

    free(admin.player.name);
}

TEST(ActWiz, AccountUnlockSelectGrantsForRestrictingActiveLinkedSessionByEmail)
{
    TemporaryDirectory temp_directory;
    ScopedWorkingDirectory working_directory(temp_directory.path());
    ScopedDescriptorList descriptor_list_scope;
    ScopedSelectionUnlockReset selection_unlock_reset;
    ASSERT_EQ(mkdir("accounts", 0700), 0);
    ASSERT_EQ(mkdir("accounts/A-E", 0700), 0);

    account::AccountData created_account;
    std::string error_message;
    ASSERT_TRUE(account::create_account(".", "alpha-unlock-email", "unlock-email@example.com", "ValidPass1", 1700010200, &created_account, &error_message)) << error_message;
    ASSERT_TRUE(account::admin_link_character(".", "alpha-unlock-email", "aragorn", 1700010201, &created_account, &error_message)) << error_message;
    const std::string account_json_before = read_file_contents(account::account_file_path(".", "unlock-email@example.com"));

    descriptor_data active_descriptor = make_descriptor();
    TestDescriptorRelease active_descriptor_release(&active_descriptor);
    active_descriptor.connected = CON_PLYNG;
    std::snprintf(active_descriptor.account_name, sizeof(active_descriptor.account_name), "%s", "alpha-unlock-email");
    std::snprintf(active_descriptor.account_email, sizeof(active_descriptor.account_email), "%s", "unlock-email@example.com");
    attach_active_character(&active_descriptor, "aragorn", 50, 4242);
    descriptor_list = &active_descriptor;

    descriptor_data admin_descriptor = make_descriptor();
    TestDescriptorRelease admin_descriptor_release(&admin_descriptor);
    char_data admin {};
    admin.desc = &admin_descriptor;
    admin.player.name = strdup("tester");

    char unlock_command[] = "unlockselect unlock-email@example.com";
    do_account(&admin, unlock_command, nullptr, 0, 0);

    EXPECT_EQ(std::string(admin_descriptor.output), "Account linked-character selection unlocked once.\n\r");
    EXPECT_EQ(read_file_contents(account::account_file_path(".", "unlock-email@example.com")), account_json_before)
        << "Unlock state must stay runtime-only and out of account.json.";

    free(admin.player.name);
    free_char(active_descriptor.character);
    active_descriptor.character = nullptr;
}

TEST(ActWiz, AccountUnlockSelectGrantsForRestrictingLinklessSessionByAccountName)
{
    TemporaryDirectory temp_directory;
    ScopedWorkingDirectory working_directory(temp_directory.path());
    ScopedDescriptorList descriptor_list_scope;
    ScopedSelectionUnlockReset selection_unlock_reset;
    ASSERT_EQ(mkdir("accounts", 0700), 0);
    ASSERT_EQ(mkdir("accounts/A-E", 0700), 0);

    account::AccountData created_account;
    std::string error_message;
    ASSERT_TRUE(account::create_account(".", "alpha-linkless", "unlock-linkless@example.com", "ValidPass1", 1700010200, &created_account, &error_message)) << error_message;
    ASSERT_TRUE(account::admin_link_character(".", "alpha-linkless", "aragorn", 1700010201, &created_account, &error_message)) << error_message;

    descriptor_data active_descriptor = make_descriptor();
    TestDescriptorRelease active_descriptor_release(&active_descriptor);
    active_descriptor.connected = CON_LINKLS;
    std::snprintf(active_descriptor.account_name, sizeof(active_descriptor.account_name), "%s", "alpha-linkless");
    std::snprintf(active_descriptor.account_email, sizeof(active_descriptor.account_email), "%s", "unlock-linkless@example.com");
    attach_active_character(&active_descriptor, "aragorn", 50, 4242);
    descriptor_list = &active_descriptor;

    descriptor_data admin_descriptor = make_descriptor();
    TestDescriptorRelease admin_descriptor_release(&admin_descriptor);
    char_data admin {};
    admin.desc = &admin_descriptor;
    admin.player.name = strdup("tester");

    char unlock_command[] = "unlockselect alpha-linkless";
    do_account(&admin, unlock_command, nullptr, 0, 0);

    EXPECT_EQ(std::string(admin_descriptor.output), "Account linked-character selection unlocked once.\n\r");

    free(admin.player.name);
    free_char(active_descriptor.character);
    active_descriptor.character = nullptr;
}

TEST(ActWiz, AccountUnlockSelectRejectsWhenNoRestrictingActiveSessionExists)
{
    TemporaryDirectory temp_directory;
    ScopedWorkingDirectory working_directory(temp_directory.path());
    ScopedDescriptorList descriptor_list_scope;
    ScopedSelectionUnlockReset selection_unlock_reset;
    ASSERT_EQ(mkdir("accounts", 0700), 0);
    ASSERT_EQ(mkdir("accounts/A-E", 0700), 0);

    account::AccountData created_account;
    std::string error_message;
    ASSERT_TRUE(account::create_account(".", "alpha-unlock-reject", "unlock-reject@example.com", "ValidPass1", 1700010200, &created_account, &error_message)) << error_message;
    ASSERT_TRUE(account::admin_link_character(".", "alpha-unlock-reject", "aragorn", 1700010201, &created_account, &error_message)) << error_message;
    ASSERT_TRUE(account::admin_link_character(".", "alpha-unlock-reject", "boromir", 1700010202, &created_account, &error_message)) << error_message;

    descriptor_data admin_descriptor = make_descriptor();
    TestDescriptorRelease admin_descriptor_release(&admin_descriptor);
    char_data admin {};
    admin.desc = &admin_descriptor;
    admin.player.name = strdup("tester");

    char no_session_command[] = "unlockselect unlock-reject@example.com";
    do_account(&admin, no_session_command, nullptr, 0, 0);
    EXPECT_EQ(std::string(admin_descriptor.output),
        "That account does not currently have a restricting active linked character session.\n\r");

    admin_descriptor.output[0] = '\0';
    admin_descriptor.bufptr = 0;
    admin_descriptor.bufspace = SMALL_BUFSIZE - 1;

    descriptor_data high_level_descriptor = make_descriptor();
    TestDescriptorRelease high_level_descriptor_release(&high_level_descriptor);
    high_level_descriptor.connected = CON_PLYNG;
    std::snprintf(high_level_descriptor.account_name, sizeof(high_level_descriptor.account_name), "%s", "alpha-unlock-reject");
    attach_active_character(&high_level_descriptor, "aragorn", 92, 4242);
    descriptor_list = &high_level_descriptor;

    char high_session_command[] = "unlockselect alpha-unlock-reject";
    do_account(&admin, high_session_command, nullptr, 0, 0);
    EXPECT_EQ(std::string(admin_descriptor.output),
        "That account does not currently have a restricting active linked character session.\n\r");

    admin_descriptor.output[0] = '\0';
    admin_descriptor.bufptr = 0;
    admin_descriptor.bufspace = SMALL_BUFSIZE - 1;

    descriptor_data unlinked_descriptor = make_descriptor();
    TestDescriptorRelease unlinked_descriptor_release(&unlinked_descriptor);
    unlinked_descriptor.connected = CON_PLYNG;
    std::snprintf(unlinked_descriptor.account_name, sizeof(unlinked_descriptor.account_name), "%s", "alpha-unlock-reject");
    attach_active_character(&unlinked_descriptor, "legolas", 50, 5252);
    descriptor_list = &unlinked_descriptor;

    char unlinked_command[] = "unlockselect unlock-reject@example.com";
    do_account(&admin, unlinked_command, nullptr, 0, 0);
    EXPECT_EQ(std::string(admin_descriptor.output),
        "That account does not currently have a restricting active linked character session.\n\r");

    admin_descriptor.output[0] = '\0';
    admin_descriptor.bufptr = 0;
    admin_descriptor.bufspace = SMALL_BUFSIZE - 1;

    descriptor_data other_account_descriptor = make_descriptor();
    TestDescriptorRelease other_account_descriptor_release(&other_account_descriptor);
    other_account_descriptor.connected = CON_PLYNG;
    std::snprintf(other_account_descriptor.account_name, sizeof(other_account_descriptor.account_name), "%s", "other");
    attach_active_character(&other_account_descriptor, "aragorn", 50, 6262);
    descriptor_list = &other_account_descriptor;

    char other_account_command[] = "unlockselect alpha-unlock-reject";
    do_account(&admin, other_account_command, nullptr, 0, 0);
    EXPECT_EQ(std::string(admin_descriptor.output),
        "That account does not currently have a restricting active linked character session.\n\r");

    free(admin.player.name);
    free_char(high_level_descriptor.character);
    free_char(unlinked_descriptor.character);
    free_char(other_account_descriptor.character);
    high_level_descriptor.character = nullptr;
    unlinked_descriptor.character = nullptr;
    other_account_descriptor.character = nullptr;
}

TEST(ActWiz, AccountUnlockSelectReplacesStalePendingUnlockForLaterRestriction)
{
    TemporaryDirectory temp_directory;
    ScopedWorkingDirectory working_directory(temp_directory.path());
    ScopedDescriptorList descriptor_list_scope;
    ScopedSelectionUnlockReset selection_unlock_reset;
    ASSERT_EQ(mkdir("accounts", 0700), 0);
    ASSERT_EQ(mkdir("accounts/A-E", 0700), 0);

    account::AccountData created_account;
    std::string error_message;
    ASSERT_TRUE(account::create_account(".", "alpha-stalegrant", "stale-grant@example.com", "ValidPass1", 1700010200, &created_account, &error_message)) << error_message;
    ASSERT_TRUE(account::admin_link_character(".", "alpha-stalegrant", "aragorn", 1700010201, &created_account, &error_message)) << error_message;
    ASSERT_TRUE(account::admin_link_character(".", "alpha-stalegrant", "boromir", 1700010202, &created_account, &error_message)) << error_message;

    descriptor_data admin_descriptor = make_descriptor();
    TestDescriptorRelease admin_descriptor_release(&admin_descriptor);
    char_data admin {};
    admin.desc = &admin_descriptor;
    admin.player.name = strdup("tester");

    descriptor_data original_active_descriptor = make_descriptor();
    TestDescriptorRelease original_active_descriptor_release(&original_active_descriptor);
    original_active_descriptor.connected = CON_PLYNG;
    std::snprintf(original_active_descriptor.account_name, sizeof(original_active_descriptor.account_name), "%s", "alpha-stalegrant");
    attach_active_character(&original_active_descriptor, "aragorn", 50, 4242);
    descriptor_list = &original_active_descriptor;

    char first_unlock_command[] = "unlockselect stale-grant@example.com";
    do_account(&admin, first_unlock_command, nullptr, 0, 0);
    EXPECT_EQ(std::string(admin_descriptor.output), "Account linked-character selection unlocked once.\n\r");

    descriptor_list = nullptr;
    free_char(original_active_descriptor.character);
    original_active_descriptor.character = nullptr;

    admin_descriptor.output[0] = '\0';
    admin_descriptor.bufptr = 0;
    admin_descriptor.bufspace = SMALL_BUFSIZE - 1;

    descriptor_data later_active_descriptor = make_descriptor();
    TestDescriptorRelease later_active_descriptor_release(&later_active_descriptor);
    later_active_descriptor.connected = CON_PLYNG;
    std::snprintf(later_active_descriptor.account_name, sizeof(later_active_descriptor.account_name), "%s", "alpha-stalegrant");
    attach_active_character(&later_active_descriptor, "boromir", 50, 5252);
    descriptor_list = &later_active_descriptor;

    char second_unlock_command[] = "unlockselect alpha-stalegrant";
    do_account(&admin, second_unlock_command, nullptr, 0, 0);
    EXPECT_EQ(std::string(admin_descriptor.output), "Account linked-character selection unlocked once.\n\r");

    free(admin.player.name);
    free_char(later_active_descriptor.character);
    later_active_descriptor.character = nullptr;
}

TEST(ActWiz, AccountCommandAcceptsEmailForMigrateChar)
{
    ScopedPlayerTableReset player_table_reset;
    TemporaryDirectory temp_directory;
    ScopedWorkingDirectory working_directory(temp_directory.path());
    ASSERT_EQ(mkdir("accounts", 0700), 0);
    ASSERT_EQ(mkdir("accounts/A-E", 0700), 0);
    ASSERT_EQ(mkdir("players", 0700), 0);
    ASSERT_EQ(mkdir("players/A-E", 0700), 0);
    ASSERT_EQ(mkdir("plrobjs", 0700), 0);
    ASSERT_EQ(mkdir("plrobjs/A-E", 0700), 0);
    ASSERT_EQ(mkdir("exploits", 0700), 0);
    ASSERT_EQ(mkdir("exploits/A-E", 0700), 0);

    account::AccountData created_account;
    std::string error_message;
    ASSERT_TRUE(account::create_account(".", "alpha-admin", "player@example.com", "ValidPass1", 1700010200, &created_account, &error_message)) << error_message;

    char_file_u legacy_character = make_stored_character("aragorn", 12, RACE_HUMAN);
    legacy_character.specials2.idnum = 4242;
    write_valid_legacy_player_file(temp_directory.path(), legacy_character);
    write_text_file(account::legacy_object_file_path(temp_directory.path(), "aragorn"), make_valid_object_bytes());
    write_text_file(account::legacy_exploits_file_path(temp_directory.path(), "aragorn"), make_valid_exploit_bytes());
    ScopedPlayerTableEntry player_index_entry("aragorn");
    player_table[0].level = legacy_character.level;
    player_table[0].race = legacy_character.race;
    player_table[0].idnum = legacy_character.specials2.idnum;
    player_table[0].log_time = legacy_character.last_logon;
    player_table[0].flags = legacy_character.specials2.act;

    descriptor_data descriptor = make_descriptor();
    TestDescriptorRelease descriptor_release(&descriptor);
    char_data admin {};
    admin.desc = &descriptor;
    admin.player.name = strdup("tester");

    char migrate_command[] = "migratechar player@example.com aragorn";
    do_account(&admin, migrate_command, nullptr, 0, 0);
    EXPECT_EQ(std::string(descriptor.output), "Character migrated into account storage.\n\r");

    account::AccountData migrated_account;
    ASSERT_TRUE(account::read_account_file(".", "alpha-admin", &migrated_account, &error_message)) << error_message;
    EXPECT_TRUE(account::account_has_character(migrated_account, "aragorn"));

    struct stat file_info { };
    EXPECT_EQ(stat(account::account_character_player_path(".", "alpha-admin", "aragorn").c_str(), &file_info), 0);
    EXPECT_NE(stat(account::account_character_object_path(".", "alpha-admin", "aragorn").c_str(), &file_info), -1);
    EXPECT_NE(stat(account::account_character_exploits_path(".", "alpha-admin", "aragorn").c_str(), &file_info), -1);
    EXPECT_EQ(stat(account::legacy_player_file_path(".", "aragorn").c_str(), &file_info), -1);
    EXPECT_EQ(stat(account::legacy_object_file_path(".", "aragorn").c_str(), &file_info), -1);
    EXPECT_EQ(stat(account::legacy_exploits_file_path(".", "aragorn").c_str(), &file_info), -1);

    char_file_u second_legacy_character = make_stored_character("boromir", 10, RACE_HUMAN);
    second_legacy_character.specials2.idnum = 4343;
    write_valid_legacy_player_file(temp_directory.path(), second_legacy_character);
    write_text_file(account::legacy_object_file_path(temp_directory.path(), "boromir"), make_valid_object_bytes());
    write_text_file(account::legacy_exploits_file_path(temp_directory.path(), "boromir"), make_valid_exploit_bytes());

    descriptor.output[0] = '\0';
    descriptor.bufptr = 0;
    descriptor.bufspace = SMALL_BUFSIZE - 1;

    char migrate_internal_name_command[] = "migratechar alpha-admin boromir";
    do_account(&admin, migrate_internal_name_command, nullptr, 0, 0);
    EXPECT_EQ(std::string(descriptor.output), "Character migrated into account storage.\n\r");

    ASSERT_TRUE(account::read_account_file(".", "alpha-admin", &migrated_account, &error_message)) << error_message;
    EXPECT_TRUE(account::account_has_character(migrated_account, "boromir"));
    EXPECT_EQ(stat(account::legacy_player_file_path(".", "boromir").c_str(), &file_info), -1);
    EXPECT_EQ(stat(account::legacy_object_file_path(".", "boromir").c_str(), &file_info), -1);
    EXPECT_EQ(stat(account::legacy_exploits_file_path(".", "boromir").c_str(), &file_info), -1);

    free(admin.player.name);
}

TEST(ActWiz, WhoAcctShowsAuthenticatedAccountsAndCurrentCharacterOrMenuState)
{
    ScopedDescriptorList descriptor_list_scope;

    descriptor_data admin_descriptor = make_descriptor();
    TestDescriptorRelease admin_descriptor_release(&admin_descriptor);
    char_data admin {};
    admin.desc = &admin_descriptor;
    admin.player.name = strdup("tester");

    descriptor_data playing_descriptor {};
    playing_descriptor.desc_num = 12;
    playing_descriptor.connected = CON_PLYNG;
    std::snprintf(playing_descriptor.account_name, sizeof(playing_descriptor.account_name), "%s", "acct-one");
    std::snprintf(playing_descriptor.account_email, sizeof(playing_descriptor.account_email), "%s", "player1@example.com");
    std::snprintf(playing_descriptor.host, sizeof(playing_descriptor.host), "%s", "127.0.0.1");
    playing_descriptor.next = descriptor_list;
    descriptor_list = &playing_descriptor;

    char_data playing_character {};
    clear_char(&playing_character, MOB_VOID);
    ClearedCharacterRelease playing_character_release(&playing_character);
    playing_character.player.name = strdup("aragorn");
    playing_descriptor.character = &playing_character;

    descriptor_data account_menu_descriptor {};
    account_menu_descriptor.desc_num = 13;
    account_menu_descriptor.connected = CON_ACCTMENU;
    std::snprintf(account_menu_descriptor.account_name, sizeof(account_menu_descriptor.account_name), "%s", "acct-two");
    std::snprintf(account_menu_descriptor.account_email, sizeof(account_menu_descriptor.account_email), "%s", "player2@example.com");
    std::snprintf(account_menu_descriptor.host, sizeof(account_menu_descriptor.host), "%s", "127.0.0.2");
    account_menu_descriptor.next = descriptor_list;
    descriptor_list = &account_menu_descriptor;

    descriptor_data character_menu_descriptor {};
    character_menu_descriptor.desc_num = 14;
    character_menu_descriptor.connected = CON_SLCT;
    std::snprintf(character_menu_descriptor.account_name, sizeof(character_menu_descriptor.account_name), "%s", "acct-three");
    std::snprintf(character_menu_descriptor.account_email, sizeof(character_menu_descriptor.account_email), "%s", "player3@example.com");
    std::snprintf(character_menu_descriptor.host, sizeof(character_menu_descriptor.host), "%s", "127.0.0.3");
    character_menu_descriptor.next = descriptor_list;
    descriptor_list = &character_menu_descriptor;

    char_data character_menu_character {};
    clear_char(&character_menu_character, MOB_VOID);
    ClearedCharacterRelease character_menu_character_release(&character_menu_character);
    character_menu_character.player.name = strdup("legolas");
    character_menu_descriptor.character = &character_menu_character;

    descriptor_data legacy_descriptor {};
    legacy_descriptor.desc_num = 15;
    legacy_descriptor.connected = CON_PLYNG;
    std::snprintf(legacy_descriptor.host, sizeof(legacy_descriptor.host), "%s", "127.0.0.4");
    legacy_descriptor.next = descriptor_list;
    descriptor_list = &legacy_descriptor;

    char_data legacy_character {};
    clear_char(&legacy_character, MOB_VOID);
    ClearedCharacterRelease legacy_character_release(&legacy_character);
    legacy_character.player.name = strdup("boromir");
    legacy_descriptor.character = &legacy_character;

    char empty_argument[] = "";
    do_whoacct(&admin, empty_argument, nullptr, 0, 0);

    const std::string output = admin_descriptor.output;
    char expected_playing_row[128];
    char expected_account_menu_row[128];
    char expected_character_menu_row[128];
    std::string expected_output;
    std::snprintf(expected_playing_row, sizeof(expected_playing_row), "%3d %-26.26s %-12.12s %-16.16s %s\n\r",
        12, "player1@example.com", "Aragorn", "Playing", "127.0.0.1");
    std::snprintf(expected_account_menu_row, sizeof(expected_account_menu_row), "%3d %-26.26s %-12.12s %-16.16s %s\n\r",
        13, "player2@example.com", "-", "Account Menu", "127.0.0.2");
    std::snprintf(expected_character_menu_row, sizeof(expected_character_menu_row),
        "%3d %-26.26s %-12.12s %-16.16s %s\n\r", 14, "player3@example.com", "Legolas",
        "Character Menu", "127.0.0.3");
    EXPECT_NE(output.find("Num "), std::string::npos);
    EXPECT_NE(output.find("Account"), std::string::npos);
    EXPECT_NE(output.find("Character"), std::string::npos);
    EXPECT_NE(output.find("State"), std::string::npos);
    EXPECT_NE(output.find("Site"), std::string::npos);
    EXPECT_NE(output.find(expected_playing_row), std::string::npos) << output;
    EXPECT_NE(output.find(expected_account_menu_row), std::string::npos) << output;
    EXPECT_NE(output.find(expected_character_menu_row), std::string::npos) << output;
    EXPECT_EQ(output.find("->"), std::string::npos);
    EXPECT_EQ(output.find("("), std::string::npos);
    EXPECT_EQ(output.find(")"), std::string::npos);
    EXPECT_EQ(output.find("boromir"), std::string::npos);
    EXPECT_NE(output.find("3 visible account sessions connected."), std::string::npos);
    expected_output += "Num   Account                    Character    State            Site\n\r";
    expected_output += "--- -------------------------- ------------ ---------------- ------------------------\n\r";
    expected_output += expected_character_menu_row;
    expected_output += expected_account_menu_row;
    expected_output += expected_playing_row;
    expected_output += "\n\r3 visible account sessions connected.\n\r";
    EXPECT_EQ(output, expected_output);

    free(admin.player.name);
    free(playing_character.player.name);
    free(character_menu_character.player.name);
    free(legacy_character.player.name);
}

TEST(ActWiz, WhoAcctReportsWhenNoAuthenticatedAccountsAreConnected)
{
    ScopedDescriptorList descriptor_list_scope;

    descriptor_data admin_descriptor = make_descriptor();
    TestDescriptorRelease admin_descriptor_release(&admin_descriptor);
    char_data admin {};
    admin.desc = &admin_descriptor;
    admin.player.name = strdup("tester");

    descriptor_data legacy_descriptor {};
    legacy_descriptor.connected = CON_PLYNG;
    descriptor_list = &legacy_descriptor;

    char_data legacy_character {};
    clear_char(&legacy_character, MOB_VOID);
    ClearedCharacterRelease legacy_character_release(&legacy_character);
    legacy_character.player.name = strdup("boromir");
    legacy_descriptor.character = &legacy_character;

    char empty_argument[] = "";
    do_whoacct(&admin, empty_argument, nullptr, 0, 0);

    EXPECT_EQ(std::string(admin_descriptor.output), "No visible account sessions connected.\n\r");

    free(admin.player.name);
    free(legacy_character.player.name);
}

TEST(ActWiz, WhoAcctListsDuplicateAuthenticatedSessionsSeparatelyAndSkipsClosingDescriptors)
{
    ScopedDescriptorList descriptor_list_scope;

    descriptor_data admin_descriptor = make_descriptor();
    TestDescriptorRelease admin_descriptor_release(&admin_descriptor);
    char_data admin {};
    admin.desc = &admin_descriptor;
    admin.player.name = strdup("tester");

    descriptor_data closing_descriptor {};
    closing_descriptor.desc_num = 21;
    closing_descriptor.connected = CON_CLOSE;
    std::snprintf(closing_descriptor.account_name, sizeof(closing_descriptor.account_name), "%s", "acct-one");
    std::snprintf(closing_descriptor.account_email, sizeof(closing_descriptor.account_email), "%s", "player1@example.com");
    descriptor_list = &closing_descriptor;

    descriptor_data menu_descriptor {};
    menu_descriptor.desc_num = 22;
    menu_descriptor.connected = CON_ACCTMENU;
    std::snprintf(menu_descriptor.account_name, sizeof(menu_descriptor.account_name), "%s", "acct-one");
    std::snprintf(menu_descriptor.account_email, sizeof(menu_descriptor.account_email), "%s", "player1@example.com");
    menu_descriptor.next = descriptor_list;
    descriptor_list = &menu_descriptor;

    descriptor_data playing_descriptor {};
    playing_descriptor.desc_num = 23;
    playing_descriptor.connected = CON_PLYNG;
    std::snprintf(playing_descriptor.account_name, sizeof(playing_descriptor.account_name), "%s", "acct-one");
    std::snprintf(playing_descriptor.account_email, sizeof(playing_descriptor.account_email), "%s", "player1@example.com");
    playing_descriptor.next = descriptor_list;
    descriptor_list = &playing_descriptor;

    char_data playing_character {};
    clear_char(&playing_character, MOB_VOID);
    ClearedCharacterRelease playing_character_release(&playing_character);
    playing_character.player.name = strdup("aragorn");
    playing_descriptor.character = &playing_character;

    char empty_argument[] = "";
    do_whoacct(&admin, empty_argument, nullptr, 0, 0);

    const std::string output = admin_descriptor.output;
    EXPECT_NE(output.find(" 23 player1@example.com"), std::string::npos);
    EXPECT_NE(output.find(" 22 player1@example.com"), std::string::npos);
    EXPECT_NE(output.find("Aragorn"), std::string::npos);
    EXPECT_NE(output.find("Account Menu"), std::string::npos);
    EXPECT_EQ(output.find(" 21 player1@example.com"), std::string::npos);
    EXPECT_NE(output.find("2 visible account sessions connected."), std::string::npos);

    free(admin.player.name);
    free(playing_character.player.name);
}

TEST(ActWiz, WhoAcctShowsCharacterSelectStateAndSkipsPendingVerificationSessions)
{
    ScopedDescriptorList descriptor_list_scope;

    descriptor_data admin_descriptor = make_descriptor();
    TestDescriptorRelease admin_descriptor_release(&admin_descriptor);
    char_data admin {};
    admin.desc = &admin_descriptor;
    admin.player.name = strdup("tester");

    descriptor_data pending_verification_descriptor {};
    pending_verification_descriptor.desc_num = 31;
    pending_verification_descriptor.connected = CON_ACCTVERIFY;
    std::snprintf(pending_verification_descriptor.account_name, sizeof(pending_verification_descriptor.account_name), "%s", "acct-one");
    std::snprintf(pending_verification_descriptor.account_email, sizeof(pending_verification_descriptor.account_email), "%s", "player1@example.com");
    descriptor_list = &pending_verification_descriptor;

    descriptor_data select_descriptor {};
    select_descriptor.desc_num = 32;
    select_descriptor.connected = CON_ACCTSLCT;
    std::snprintf(select_descriptor.account_name, sizeof(select_descriptor.account_name), "%s", "acct-two");
    std::snprintf(select_descriptor.account_email, sizeof(select_descriptor.account_email), "%s", "player2@example.com");
    select_descriptor.next = descriptor_list;
    descriptor_list = &select_descriptor;

    char empty_argument[] = "";
    do_whoacct(&admin, empty_argument, nullptr, 0, 0);

    const std::string output = admin_descriptor.output;
    EXPECT_NE(output.find(" 32 player2@example.com"), std::string::npos);
    EXPECT_NE(output.find("Character Select"), std::string::npos);
    EXPECT_EQ(output.find("player1@example.com"), std::string::npos);
    EXPECT_NE(output.find("1 visible account session connected.\n\r"), std::string::npos);

    free(admin.player.name);
}

TEST(ActWiz, WhoAcctSanitizesDisplayedAccountAndHostFields)
{
    ScopedDescriptorList descriptor_list_scope;

    descriptor_data admin_descriptor = make_descriptor();
    TestDescriptorRelease admin_descriptor_release(&admin_descriptor);
    char_data admin {};
    admin.desc = &admin_descriptor;
    admin.player.name = strdup("tester");

    descriptor_data hostile_descriptor {};
    hostile_descriptor.desc_num = 40;
    hostile_descriptor.connected = CON_ACCTMENU;
    std::snprintf(hostile_descriptor.account_name, sizeof(hostile_descriptor.account_name), "%s", "acct-one");
    std::snprintf(hostile_descriptor.account_email, sizeof(hostile_descriptor.account_email), "%s",
        "player@example.com\r\nFAKE");
    std::snprintf(hostile_descriptor.host, sizeof(hostile_descriptor.host), "%s", "127.0.0.1\t\x1b[31m");
    descriptor_list = &hostile_descriptor;

    char empty_argument[] = "";
    do_whoacct(&admin, empty_argument, nullptr, 0, 0);

    const std::string output = admin_descriptor.output;
    EXPECT_EQ(output.find("\x1b"), std::string::npos);
    EXPECT_EQ(output.find("player@example.com\r\nFAKE"), std::string::npos);
    EXPECT_EQ(output.find("\n\rFAKE"), std::string::npos);
    EXPECT_NE(output.find("player@example.com  FAKE"), std::string::npos);
    EXPECT_NE(output.find("127.0.0.1 ?[31m"), std::string::npos);

    free(admin.player.name);
}

TEST(ActWiz, WhoAcctFormatsLongFieldsIntoStableColumns)
{
    ScopedDescriptorList descriptor_list_scope;

    descriptor_data admin_descriptor = make_descriptor();
    TestDescriptorRelease admin_descriptor_release(&admin_descriptor);
    char_data admin {};
    admin.desc = &admin_descriptor;
    admin.player.name = strdup("tester");

    descriptor_data linking_descriptor {};
    linking_descriptor.desc_num = 41;
    linking_descriptor.connected = CON_ACCTLINKNAME;
    std::snprintf(linking_descriptor.account_name, sizeof(linking_descriptor.account_name), "%s", "acct-one");
    std::snprintf(linking_descriptor.account_email, sizeof(linking_descriptor.account_email), "%s",
        "verylongplayeremailaddress@example.com");
    std::snprintf(linking_descriptor.host, sizeof(linking_descriptor.host), "%s",
        "proxy-host-name-with-many-segments.example.net");
    descriptor_list = &linking_descriptor;

    char empty_argument[] = "";
    do_whoacct(&admin, empty_argument, nullptr, 0, 0);

    char expected_row[160];
    std::snprintf(expected_row, sizeof(expected_row), "%3d %-26.26s %-12.12s %-16.16s %s\n\r", 41,
        "verylongplayeremailaddress@example.com", "-", "Linking Character",
        "proxy-host-name-with-many-segments.example.net");

    const std::string output = admin_descriptor.output;
    EXPECT_NE(output.find(expected_row), std::string::npos) << output;

    free(admin.player.name);
}

} // namespace

// --- wizset <victim> name <newname> ---------------------------------------------------------
//
// The only reachable caller of rename_char (`rent namechange` sits behind an unconditional
// `return TRUE;` at objsave.cpp:1692). It discarded rename_char's result, so every refusal the
// account layer makes -- including the over-length player-index path -- was reported to the
// immortal as a success while the character kept its old name.

// Puts an implementor in the world who owns an account-native character file, and returns them.
// Renaming yourself is the shape that needs no room: CAN_SEE returns 1 immediately for sub == obj.
char_data* make_account_native_implementor(descriptor_data* descriptor, const char* account_name,
    const char* email, const char* bucket)
{
    EXPECT_EQ(mkdir("accounts", 0700), 0);
    EXPECT_EQ(mkdir((std::string("accounts/") + bucket).c_str(), 0700), 0);
    EXPECT_EQ(mkdir("players", 0700), 0);
    EXPECT_EQ(mkdir("players/A-E", 0700), 0);

    // Planted rather than registered. One caller needs an address longer than MAX_EMAIL_LENGTH,
    // which create_account refuses, and planting is what an operator restoring a record by hand
    // does anyway -- so both callers take one code path instead of branching on whether the address
    // happens to be legal. See tests/AccountRecordOnDiskBuilder.h.
    const std::string account_directory = rots_tests::plant_account_record_with_unvalidated_email(
        ".", account_name, email, { "aragorn" });

    char_file_u stored_character = make_stored_character("aragorn", LEVEL_IMPL);
    rots_tests::plant_account_character_file(account_directory, stored_character);
    std::snprintf(player_table[0].ch_file, sizeof(player_table[0].ch_file), "%s",
        account::account_character_player_path(".", account_name, "aragorn").c_str());

    char_data* implementor = attach_active_character(descriptor, "aragorn", LEVEL_IMPL, 1234);
    std::snprintf(descriptor->account_name, sizeof(descriptor->account_name), "%s", account_name);
    character_list = implementor;
    return implementor;
}

TEST(ActWiz, WizsetNameReportsARefusedRenameRatherThanClaimingSuccess)
{
    TemporaryDirectory temp_directory;
    ScopedWorkingDirectory working_directory(temp_directory.path());
    ScopedDescriptorList descriptor_list_guard;
    ScopedCharacterList character_list_guard;
    ScopedPlayerTableEntry player_table_entry("aragorn");

    descriptor_data descriptor = make_descriptor();
    TestDescriptorRelease descriptor_release(&descriptor);
    // Sized so "aragorn"'s path still fits ch_file and "bartholomew"'s does not: 31 bytes of fixed
    // structure + email + name, with the two names 4 apart. Derived from the buffer so a future
    // widening cannot quietly turn this into a test of nothing.
    const std::string long_email = std::string(sizeof(player_table[0].ch_file) - 40 - 12, 'f') + "@example.com";
    char_data* implementor = make_account_native_implementor(&descriptor, "long-account",
        long_email.c_str(), "F-J");

    char command[] = "player aragorn name Bartholomew";
    do_wizset(implementor, command, nullptr, 0, 0);

    const std::string output = descriptor.output;
    EXPECT_EQ(output.find("successfully"), std::string::npos)
        << "a refused rename must not be reported as a success -- got: " << output;
    EXPECT_NE(output.find("refused"), std::string::npos)
        << "the immortal must be told the rename was refused -- got: " << output;
    EXPECT_NE(output.find("player index"), std::string::npos)
        << "and told why, rather than being sent to the syslog -- got: " << output;
    EXPECT_STREQ(implementor->player.name, "aragorn") << "the character must keep its name";

    free_char(implementor);
}

TEST(ActWiz, WizsetNameSaysOnlyThatTheRenameSucceeded)
{
    // rename_char writes the shared `buf` all the way through (it starts by filling it with
    // Crash_get_filename), and do_wizset's tail sends `buf` to the immortal after the switch. So a
    // successful rename printed its success line and then a second line of whatever rename_char had
    // last left in the buffer.
    TemporaryDirectory temp_directory;
    ScopedWorkingDirectory working_directory(temp_directory.path());
    ScopedDescriptorList descriptor_list_guard;
    ScopedCharacterList character_list_guard;
    ScopedPlayerTableEntry player_table_entry("aragorn");

    descriptor_data descriptor = make_descriptor();
    TestDescriptorRelease descriptor_release(&descriptor);
    char_data* implementor = make_account_native_implementor(&descriptor, "alpha-admin",
        "player@example.com", "A-E");

    char command[] = "player aragorn name Bartholomew";
    do_wizset(implementor, command, nullptr, 0, 0);

    EXPECT_EQ(std::string(descriptor.output), "You changed their name successfully.\n\r");
    EXPECT_STREQ(implementor->player.name, "Bartholomew");

    free_char(implementor);
}

// The rule for a new character's name holds for a rename as well.
TEST(ActWiz, WizsetNameNoLongerAcceptsAFillerWord)
{
    const rots_tests::TemporaryWorkingDirectory no_forbidden_words;
    ScopedDescriptorList descriptor_list_guard;
    ScopedCharacterList character_list_guard;
    ScopedPlayerTableEntry player_table_entry("aragorn");
    descriptor_data descriptor = make_descriptor();
    TestDescriptorRelease descriptor_release(&descriptor);
    char_data* implementor = make_account_native_implementor(&descriptor, "alpha-admin", "player@example.com", "A-E");

    char command[] = "player aragorn name From";
    do_wizset(implementor, command, nullptr, 0, 0);

    EXPECT_EQ(std::string(descriptor.output), "Invalid name, please try another.");
    EXPECT_STREQ(implementor->player.name, "aragorn");

    free_char(implementor);
}

TEST(ActWiz, WizsetNameNoLongerAcceptsNonLetters)
{
    const rots_tests::TemporaryWorkingDirectory no_forbidden_words;
    ScopedDescriptorList descriptor_list_guard;
    ScopedCharacterList character_list_guard;
    ScopedPlayerTableEntry player_table_entry("aragorn");
    descriptor_data descriptor = make_descriptor();
    TestDescriptorRelease descriptor_release(&descriptor);
    constexpr long IMPLEMENTOR_ID = 1234;
    char_data* implementor = attach_active_character(&descriptor, "aragorn", LEVEL_IMPL, IMPLEMENTOR_ID);
    character_list = implementor;

    constexpr std::array<std::string_view, 3> REJECTED_NAMES = { "Bob2", "Bob-one", "Bob_one" };
    for (const std::string_view rejected_name : REJECTED_NAMES) {
        descriptor.output[0] = '\0';
        descriptor.bufptr = 0;
        descriptor.bufspace = SMALL_BUFSIZE - 1;

        std::string command = "player aragorn name ";
        command.append(rejected_name);
        char* command_text = command.data();
        do_wizset(implementor, command_text, nullptr, 0, 0);

        EXPECT_STREQ(descriptor.output, "Invalid name, please try another.")
            << "expected refusal for '" << rejected_name << "'";
        EXPECT_STREQ(implementor->player.name, "aragorn")
            << "expected name to remain unchanged for '" << rejected_name << "'";
    }

    free_char(implementor);
}

TEST(ActWiz, WizsetNameRefusesATooLongNameWhenTheForbiddenWordsCannotBeRead)
{
    // The list of forbidden words is read from the working directory, which is empty here.
    const rots_tests::TemporaryWorkingDirectory no_forbidden_words;
    ScopedDescriptorList descriptor_list_guard;
    ScopedCharacterList character_list_guard;
    ScopedPlayerTableEntry player_table_entry("aragorn");
    descriptor_data descriptor = make_descriptor();
    TestDescriptorRelease descriptor_release(&descriptor);
    char_data* implementor = attach_active_character(&descriptor, "aragorn", LEVEL_IMPL, 1234);
    character_list = implementor;

    char command[] = "player aragorn name Celebrindalon";
    do_wizset(implementor, command, nullptr, 0, 0);

    EXPECT_EQ(std::string(descriptor.output), "Invalid name, please try another.");
    EXPECT_STREQ(implementor->player.name, "aragorn");

    free_char(implementor);
}

/* `stat file` for a name with no player file says so, and frees its scratch character. */
TEST(ActWiz, StatFileReportsAMissingPlayer)
{
    ScopedDescriptorList descriptor_list_guard;
    ScopedCharacterList character_list_guard;
    ScopedPlayerTableEntry player_table_entry("aragorn");
    descriptor_data descriptor = make_descriptor();
    TestDescriptorRelease descriptor_release(&descriptor);
    char_data* implementor = attach_active_character(&descriptor, "gandalf", LEVEL_IMPL, 1234);

    char command[] = "file nobody";
    do_wizstat(implementor, command, nullptr, 0, 0);

    EXPECT_EQ(std::string(descriptor.output), "There is no such player.\n\r");

    free_char(implementor);
}

/* `wizset file` for a name with no player file says so, and frees its scratch character. */
TEST(ActWiz, WizsetFileReportsAMissingPlayer)
{
    ScopedDescriptorList descriptor_list_guard;
    ScopedCharacterList character_list_guard;
    ScopedPlayerTableEntry player_table_entry("aragorn");
    descriptor_data descriptor = make_descriptor();
    TestDescriptorRelease descriptor_release(&descriptor);
    char_data* implementor = attach_active_character(&descriptor, "gandalf", LEVEL_IMPL, 1234);

    char command[] = "file nobody level 5";
    do_wizset(implementor, command, nullptr, 0, 0);

    EXPECT_EQ(std::string(descriptor.output), "There is no such player.\n\r");

    free_char(implementor);
}

namespace {

/* The one player in player_table, with an account-native character file in a fresh folder under
 * the system temporary folder, so load_char finds it. Puts back player_table and removes the
 * folder when it goes. */
class ScopedPlayerWithFile {
public:
    explicit ScopedPlayerWithFile(const char_file_u& stored_character)
        : m_previous_player_table(player_table)
        , m_previous_top_of_p_table(top_of_p_table)
    {
        m_entry.name = str_dup(stored_character.name);
        m_entry.level = stored_character.level;
        m_entry.race = stored_character.race;
        m_entry.idnum = stored_character.specials2.idnum;
        player_table = &m_entry;
        top_of_p_table = 0;

        std::error_code error;
        const std::filesystem::path temporary_root = std::filesystem::temp_directory_path(error);
        if (error) {
            ADD_FAILURE() << "no temporary folder: " << error.message();
            return;
        }
        const std::chrono::steady_clock::rep unique_number = std::chrono::steady_clock::now().time_since_epoch().count();
        m_folder = temporary_root / ("rots-act-wiz-" + std::to_string(unique_number));
        if (!std::filesystem::create_directories(m_folder, error)) {
            ADD_FAILURE() << "could not make " << m_folder << ": " << error.message();
            m_folder.clear();
            return;
        }

        const std::filesystem::path file_path = m_folder / (std::string(m_entry.name) + ".character.json");
        const std::string file_text = file_path.string();
        if (file_text.size() >= sizeof(m_entry.ch_file)) {
            ADD_FAILURE() << file_text << " does not fit player_index_element::ch_file";
            return;
        }
        std::snprintf(m_entry.ch_file, sizeof(m_entry.ch_file), "%s", file_text.c_str());

        const character_json::CharacterData character_data = character_json::character_data_from_store(stored_character);
        std::ofstream file(file_path, std::ios::binary);
        file << character_json::serialize_character_to_json(character_data);
        file.close();
        if (!file) {
            ADD_FAILURE() << "could not write " << file_path;
        }
    }

    ~ScopedPlayerWithFile()
    {
        if (!m_folder.empty()) {
            std::error_code ignored;
            std::filesystem::remove_all(m_folder, ignored);
        }
        RELEASE(m_entry.name);
        player_table = m_previous_player_table;
        top_of_p_table = m_previous_top_of_p_table;
    }

    ScopedPlayerWithFile(const ScopedPlayerWithFile&) = delete;
    ScopedPlayerWithFile& operator=(const ScopedPlayerWithFile&) = delete;

private:
    player_index_element* m_previous_player_table; // put back when this goes
    int m_previous_top_of_p_table; // put back when this goes
    player_index_element m_entry {}; // the whole player_table while this lives
    std::filesystem::path m_folder; // holds the character file; empty if it could not be made
};

/* A character named gandalf at `level`, playing through `descriptor`; free it with free_char. */
char_data* make_playing_immortal(descriptor_data& descriptor, int level)
{
    owned_character immortal;
    immortal->player.name = str_dup("gandalf");
    immortal->player.level = level;
    immortal->player.race = RACE_HUMAN;
    immortal->desc = &descriptor;
    // The descriptor holds the character from here, and the test frees it through the descriptor.
    descriptor.character = immortal.release();
    return descriptor.character;
}

} // namespace

/* `wizset file` refuses a god below greater god, and frees the character it loaded. */
TEST(ActWiz, WizsetFileRefusesAGodBelowGreaterGod)
{
    ScopedDescriptorList descriptor_list_guard;
    ScopedCharacterList character_list_guard;
    const ScopedPlayerWithFile player(make_stored_character("aragorn", 12));
    descriptor_data descriptor = make_descriptor();
    TestDescriptorRelease descriptor_release(&descriptor);
    char_data* const god = make_playing_immortal(descriptor, LEVEL_GOD);

    char command[] = "file aragorn level 5";
    do_wizset(god, command, nullptr, 0, 0);

    EXPECT_EQ(std::string(descriptor.output), "You may not do that.\n\r");

    free_char(god);
}

/* `wizset file` refuses a value the field does not take, and frees the character it loaded. */
TEST(ActWiz, WizsetFileRefusesAnUnknownSex)
{
    ScopedDescriptorList descriptor_list_guard;
    ScopedCharacterList character_list_guard;
    const ScopedPlayerWithFile player(make_stored_character("aragorn", 12));
    descriptor_data descriptor = make_descriptor();
    TestDescriptorRelease descriptor_release(&descriptor);
    char_data* const implementor = make_playing_immortal(descriptor, LEVEL_IMPL);

    char command[] = "file aragorn sex robot";
    do_wizset(implementor, command, nullptr, 0, 0);

    EXPECT_EQ(std::string(descriptor.output), "Must be 'male', 'female', or 'neutral'.\n\r");

    free_char(implementor);
}

namespace {

/* Runs `wizset player aragorn specialization <number>` by aragorn, an implementor who starts with
 * `previous_specialization`. Returns them for the test to check and free. */
char_data* set_own_specialization(descriptor_data* descriptor, game_types::player_specs previous_specialization, int number)
{
    char_data* const implementor = make_account_native_implementor(descriptor, "alpha-admin", "player@example.com", "A-E");
    utils::set_specialization(*implementor, previous_specialization);

    std::string command = "player aragorn specialization " + std::to_string(number);
    do_wizset(implementor, command.data(), nullptr, 0, 0);
    return implementor;
}

} // namespace

TEST(ActWiz, WizsetSpecializationReplacesTheOldSpecializationsData)
{
    TemporaryDirectory temp_directory;
    ScopedWorkingDirectory working_directory(temp_directory.path());
    ScopedDescriptorList descriptor_list_guard;
    ScopedCharacterList character_list_guard;
    ScopedPlayerTableEntry player_table_entry("aragorn");
    descriptor_data descriptor = make_descriptor();
    TestDescriptorRelease descriptor_release(&descriptor);

    char_data* const implementor = set_own_specialization(&descriptor, game_types::PS_Fire, game_types::PS_WildFighting);

    EXPECT_EQ(std::string(descriptor.output), "aragorn's specialization set to 7.\n\r");
    EXPECT_EQ(utils::get_specialization(*implementor), game_types::PS_WildFighting);
    const specialization_data& specialization = implementor->extra_specialization_data;
    EXPECT_FALSE(specialization.is_mage_spec()) << "the fire data must be gone";
    // A rush in a fight writes to this data without looking for it first.
    EXPECT_NE(dynamic_cast<const wild_fighting_data*>(specialization.current_spec_info), nullptr)
        << "wild fighting needs its own data";

    free_char(implementor);
}

/* Link-dead, because the save that follows for anyone else works the hit points out again too. */
TEST(ActWiz, WizsetSpecializationGivesALinkDeadDefenderTheirExtraHitPoints)
{
    TemporaryDirectory temp_directory;
    ScopedWorkingDirectory working_directory(temp_directory.path());
    ScopedDescriptorList descriptor_list_guard;
    ScopedCharacterList character_list_guard;
    ScopedPlayerTableEntry player_table_entry("aragorn");
    descriptor_data descriptor = make_descriptor();
    TestDescriptorRelease descriptor_release(&descriptor);
    char_data* const implementor = make_account_native_implementor(&descriptor, "alpha-admin", "player@example.com", "A-E");
    implementor->constabilities.hit = 100;
    affect_total(implementor);
    const int hit_points_before = implementor->abilities.hit;
    implementor->desc = nullptr;

    char command[] = "player aragorn specialization 14";
    do_wizset(implementor, command, nullptr, 0, 0);

    EXPECT_EQ(utils::get_specialization(*implementor), game_types::PS_Defender);
    EXPECT_GT(implementor->abilities.hit, hit_points_before);

    free_char(implementor);
}

/* An account's character with a number past the last specialization can no longer be saved. */
TEST(ActWiz, WizsetSpecializationStopsAtTheLastSpecialization)
{
    TemporaryDirectory temp_directory;
    ScopedWorkingDirectory working_directory(temp_directory.path());
    ScopedDescriptorList descriptor_list_guard;
    ScopedCharacterList character_list_guard;
    ScopedPlayerTableEntry player_table_entry("aragorn");
    descriptor_data descriptor = make_descriptor();
    TestDescriptorRelease descriptor_release(&descriptor);

    char_data* const implementor = set_own_specialization(&descriptor, game_types::PS_None, 100);

    EXPECT_EQ(std::string(descriptor.output), "aragorn's specialization set to 19.\n\r");
    EXPECT_EQ(utils::get_specialization(*implementor), game_types::PS_BattleMage);

    free_char(implementor);
}

TEST(ActWiz, WizsetSpecializationTakesANegativeNumberAsNone)
{
    TemporaryDirectory temp_directory;
    ScopedWorkingDirectory working_directory(temp_directory.path());
    ScopedDescriptorList descriptor_list_guard;
    ScopedCharacterList character_list_guard;
    ScopedPlayerTableEntry player_table_entry("aragorn");
    descriptor_data descriptor = make_descriptor();
    TestDescriptorRelease descriptor_release(&descriptor);

    char_data* const implementor = set_own_specialization(&descriptor, game_types::PS_Fire, -1);

    EXPECT_EQ(std::string(descriptor.output), "aragorn's specialization set to 0.\n\r");
    EXPECT_EQ(utils::get_specialization(*implementor), game_types::PS_None);
    EXPECT_EQ(implementor->extra_specialization_data.current_spec_info, nullptr);

    free_char(implementor);
}

/* The character `file` mode loads joins the list of mages and leaves it again as it is freed. */
TEST(ActWiz, WizsetFileSpecializationIsSavedForTheNextLogin)
{
    TemporaryDirectory temp_directory;
    ScopedWorkingDirectory working_directory(temp_directory.path());
    ScopedDescriptorList descriptor_list_guard;
    ScopedCharacterList character_list_guard;
    ScopedPlayerTableEntry player_table_entry("aragorn");
    std::error_code error;
    ASSERT_TRUE(std::filesystem::create_directories("accounts/A-E", error)) << error.message();
    ASSERT_TRUE(std::filesystem::create_directories("players/A-E", error)) << error.message();
    const std::string account_directory = rots_tests::plant_account_record_with_unvalidated_email(
        ".", "alpha-admin", "player@example.com", { "aragorn" });
    char_file_u stored_character = make_stored_character("aragorn", 12);
    stored_character.profs.specialization = game_types::PS_Fire;
    rots_tests::plant_account_character_file(account_directory, stored_character);
    std::snprintf(player_table[0].ch_file, sizeof(player_table[0].ch_file), "%s",
        account::account_character_player_path(".", "alpha-admin", "aragorn").c_str());
    descriptor_data descriptor = make_descriptor();
    TestDescriptorRelease descriptor_release(&descriptor);
    char_data* const implementor = make_playing_immortal(descriptor, LEVEL_IMPL);

    for (const int specialization : { game_types::PS_WildFighting, game_types::PS_Cold }) {
        std::string command = "file aragorn specialization " + std::to_string(specialization);
        do_wizset(implementor, command.data(), nullptr, 0, 0);

        char name[] = "aragorn"; // load_char lowercases it in place
        char_file_u saved_character {};
        ASSERT_GE(load_char(name, &saved_character), 0);
        EXPECT_EQ(saved_character.profs.specialization, specialization);
    }

    free_char(implementor);
}

namespace {

using player_command = void (*)(char_data*, char*, waiting_type*, int, int);

/* What an implementor reads from `command` with a race, then straight away with `last_word`, in a
 * game with no legends to list. The race's heading is what the second call finds in its memory. */
std::string top_headings_for_human_then(player_command command, const std::string& arguments, const std::string& last_word)
{
    ScopedDescriptorList descriptor_list_guard;
    ScopedCharacterList character_list_guard;
    ScopedPlayerTableEntry player_table_entry("aragorn");
    descriptor_data descriptor = make_descriptor();
    TestDescriptorRelease descriptor_release(&descriptor);
    char_data* const implementor = make_playing_immortal(descriptor, LEVEL_IMPL);
    std::string human_arguments = arguments + " human";
    std::string last_arguments = arguments + " " + last_word;

    command(implementor, human_arguments.data(), nullptr, 0, 0);
    command(implementor, last_arguments.data(), nullptr, 0, 0);

    std::string output = descriptor.output;
    free_char(implementor);
    return output;
}

// Words after `top 5` that pick no race: the two sides, each under both its names, and a word it does not know.
constexpr const char* WORDS_WITHOUT_A_RACE[] = { "dark", "shadow", "white", "light", "gondolin" };

} // namespace

TEST(ActWiz, TopHeadingNamesNoRaceForASideOrAnUnknownWord)
{
    for (const char* const word : WORDS_WITHOUT_A_RACE) {
        EXPECT_EQ(top_headings_for_human_then(do_top, "5", word), "Top  5 Human Characters\n\rTop  5 Characters\n\r")
            << "top 5 " << word;
    }
}

TEST(ActWiz, RegisterTopHeadingNamesNoRaceForASideOrAnUnknownWord)
{
    for (const char* const word : WORDS_WITHOUT_A_RACE) {
        EXPECT_EQ(top_headings_for_human_then(do_register, "top 5", word), "Top  5 Human Characters\n\rTop  5 Characters\n\r")
            << "register top 5 " << word;
    }
}

TEST(ActWiz, ShutdownStaysOneLevelBelowGreaterGodUnlessADeployLowersIt)
{
    assign_command_pointers();

    char name[] = "shutdown";
    const int shutdown_command = old_search_block(name, 0, std::strlen(name), const_cast<const char**>(rots::typed_commands::COMMAND_NAMES), 0);

    ASSERT_GE(shutdown_command, 0) << "the command list has no \"shutdown\" entry";
    ASSERT_EQ(cmd_info[shutdown_command].command_pointer, &do_shutdown)
        << "command " << shutdown_command << " is not the shutdown command";
    ASSERT_EQ(cmd_info[shutdown_command].subcmd, SCMD_SHUTDOWN)
        << "command " << shutdown_command << " is the \"shutdow\" typo guard, not shutdown";
    EXPECT_EQ(LEVEL_GRGOD - 1, 96) << "the default shutdown level is written as LEVEL_GRGOD - 1";
    EXPECT_EQ(LEVEL_GOD, 93) << "the test port's deploy lowers shutdown to LEVEL_GOD";
    EXPECT_EQ(cmd_info[shutdown_command].minimum_level, LEVEL_GRGOD - 1)
        << "shutdown opened to level " << cmd_info[shutdown_command].minimum_level
        << "; only scripts/deploy.py may lower it, and only on the test port's copy";
}

/* restyle and the skin lines of stat */

#include "../object_skins.h"
#include "../zone.h"

ACMD(do_restyle);
void do_stat_object(const struct char_data* ch, struct obj_data* j);
void do_stat_room(struct char_data* character);
void clear_object(struct obj_data* obj);
extern struct index_data* obj_index;
extern struct obj_data* obj_proto;
extern int top_of_objt;
extern struct room_data world;

namespace {
const int kSkinBase = 4512, kSkinOwn = 4513, kSkinPlain = 4514, kSkinKey = 4600;

/* Four prototypes (a base, two skins of it, an unrelated key) and two characters: an
 * immortal and a player. */
struct SkinWorld {
    index_data index[4] {};
    obj_data proto[4] {};
    char name[4][32] {};
    char text[4][48] {};
    index_data* saved_index;
    obj_data* saved_proto;
    int saved_top;
    int saved_light;
    ScopedCharacterList characters;
    descriptor_data imm_desc = make_descriptor();
    TestDescriptorRelease imm_desc_release { &imm_desc };
    descriptor_data pc_desc = make_descriptor();
    TestDescriptorRelease pc_desc_release { &pc_desc };
    char_data* imm;
    char_data* pc;

    SkinWorld()
    {
        saved_index = obj_index;
        saved_proto = obj_proto;
        saved_top = top_of_objt;
        const int vnums[4] = { kSkinBase, kSkinOwn, kSkinPlain, kSkinKey };
        const char* shorts[4] = { "a long steel sword", "a slender elven blade", "a plain dagger", "a key" };
        const char* names[4] = { "sword", "blade", "dagger", "key" };
        for (int i = 0; i < 4; ++i) {
            index[i].virt = vnums[i];
            clear_object(&proto[i]);
            proto[i].item_number = i;
            std::snprintf(name[i], sizeof(name[i]), "%s", names[i]);
            std::snprintf(text[i], sizeof(text[i]), "%s", shorts[i]);
            proto[i].name = name[i];
            proto[i].short_description = text[i];
        }
        proto[0].obj_flags.type_flag = ITEM_WEAPON;
        proto[0].obj_flags.cost = 100;
        for (int i = 0; i < 3; ++i) {
            proto[i].obj_flags.weight = 5;
            proto[i].obj_flags.value[2] = 5;
        }
        proto[1].obj_flags.skin_base = kSkinBase;
        proto[2].obj_flags.skin_base = kSkinBase;
        proto[3].obj_flags.type_flag = ITEM_KEY;
        obj_index = index;
        obj_proto = proto;
        top_of_objt = 3;

        imm = attach_active_character(&imm_desc, "Gandalf", 100, 7);
        pc = attach_active_character(&pc_desc, "Aragorn", 20, 1234);
        /* CAN_SEE needs a lit room 0 for the characters to find things */
        if (room_data::BASE_WORLD == nullptr)
            world.create_bulk(1);
        saved_light = world[0].light;
        world[0].light = 1;
        imm->in_room = pc->in_room = 0;
        imm->next = character_list;
        character_list = imm;
        pc->next = character_list;
        character_list = pc;
    }

    ~SkinWorld()
    {
        for (char_data* c : { imm, pc }) {
            for (int slot = 0; slot < MAX_WEAR; ++slot)
                if (c->equipment[slot])
                    extract_obj(c->equipment[slot]);
            while (c->carrying)
                extract_obj(c->carrying);
            free_char(c);
        }
        world[0].light = saved_light;
        obj_index = saved_index;
        obj_proto = saved_proto;
        top_of_objt = saved_top;
    }

    obj_data* load(int vnum) { return read_object(real_object(vnum), REAL); }
    std::string imm_out() { return imm_desc.output; }
    void run(const char* arg)
    {
        char buffer[MAX_INPUT_LENGTH];
        std::snprintf(buffer, sizeof(buffer), "%s", arg);
        imm_desc.small_outbuf[0] = '\0';
        imm_desc.bufptr = 0;
        do_restyle(imm, buffer, nullptr, 0, 0);
    }
};
} // namespace

/* obj2html lists a weapon it can't place in any table (bad type, or bulk outside 0-10) under
 * Problem Objects with its skins right under it, and counts only the problem object itself. */
TEST(ActWiz, Obj2htmlListsUnplacedWeaponsWithTheirSkins)
{
    for (int bad_bulk = 0; bad_bulk < 2; ++bad_bulk) {
        SkinWorld w;
        w.proto[0].obj_flags.value[3] = bad_bulk ? 3 : 22;
        w.proto[0].obj_flags.value[2] = bad_bulk ? 12 : 5;
        TemporaryDirectory dir;
        ASSERT_EQ(mkdir((dir.path() + "/lib").c_str(), 0700), 0);
        ASSERT_EQ(mkdir((dir.path() + "/www").c_str(), 0700), 0);
        char saved[PATH_MAX];
        ASSERT_NE(getcwd(saved, sizeof(saved)), nullptr);
        ASSERT_EQ(chdir((dir.path() + "/lib").c_str()), 0);
        char arg[] = "weapon";
        w.imm_desc.small_outbuf[0] = '\0';
        w.imm_desc.bufptr = 0;
        do_obj2html(w.imm, arg, nullptr, 0, 0);
        ASSERT_EQ(chdir(saved), 0);

        EXPECT_NE(w.imm_out().find("\n1 problem object listed at the end."), std::string::npos) << w.imm_out();
        FILE* f = std::fopen((dir.path() + "/www/objects.html").c_str(), "r");
        ASSERT_NE(f, nullptr);
        std::string page;
        char chunk[512];
        while (std::fgets(chunk, sizeof(chunk), f))
            page += chunk;
        std::fclose(f);
        const std::string problem = bad_bulk ? "bulk 12 fits no one- or two-handed table" : "weapon type 22 is not a weapon type";
        size_t at = page.find(problem);
        ASSERT_NE(at, std::string::npos) << page;
        size_t skin1 = page.find("a slender elven blade", at), skin2 = page.find("a plain dagger", at);
        EXPECT_NE(skin1, std::string::npos) << page;
        EXPECT_NE(skin2, std::string::npos) << page;
        EXPECT_NE(page.find("skin of 4512", at), std::string::npos) << page;
        /* The skins are indented under the problem object; it is not. */
        EXPECT_NE(page.find("<TD ALIGN=LEFT> &nbsp;&nbsp;- a slender elven blade </TD>", at), std::string::npos) << page;
        EXPECT_NE(page.find("<TD ALIGN=LEFT> &nbsp;&nbsp;- a plain dagger </TD>", at), std::string::npos) << page;
        EXPECT_NE(page.find("<TD ALIGN=LEFT> a long steel sword </TD>"), std::string::npos) << page;
    }
}

namespace {
/* Runs obj2html with these words in a scratch lib/ folder; returns the page, the reply in *reply. */
std::string run_obj2html(SkinWorld& w, const char* words, std::string* reply)
{
    TemporaryDirectory dir;
    mkdir((dir.path() + "/lib").c_str(), 0700);
    mkdir((dir.path() + "/www").c_str(), 0700);
    char saved[PATH_MAX];
    if (!getcwd(saved, sizeof(saved)) || chdir((dir.path() + "/lib").c_str()) != 0)
        return "";
    char arg[64];
    std::snprintf(arg, sizeof(arg), "%s", words);
    w.imm_desc.small_outbuf[0] = '\0';
    w.imm_desc.bufptr = 0;
    do_obj2html(w.imm, arg, nullptr, 0, 0);
    if (chdir(saved) != 0)
        return "";
    *reply = w.imm_out();
    std::string page;
    if (FILE* f = std::fopen((dir.path() + "/www/objects.html").c_str(), "r")) {
        char chunk[512];
        while (std::fgets(chunk, sizeof(chunk), f))
            page += chunk;
        std::fclose(f);
    }
    return page;
}

/* A run that can't open the page (no ../www) reports failure and leaves no stale state. */
} // namespace

TEST(ActWiz, Obj2htmlReportsOpenFailureWithoutStaleState)
{
    SkinWorld w;
    TemporaryDirectory dir;
    ASSERT_EQ(mkdir((dir.path() + "/lib").c_str(), 0700), 0);
    char saved[PATH_MAX];
    ASSERT_NE(getcwd(saved, sizeof(saved)), nullptr);
    ASSERT_EQ(chdir((dir.path() + "/lib").c_str()), 0);
    char arg[] = "weapon";
    w.imm_desc.small_outbuf[0] = '\0';
    w.imm_desc.bufptr = 0;
    do_obj2html(w.imm, arg, nullptr, 0, 0);
    ASSERT_EQ(chdir(saved), 0);

    EXPECT_NE(w.imm_out().find("Found 1 matching types and subtypes."), std::string::npos)
        << w.imm_out();
    EXPECT_NE(w.imm_out().find("Failed to start the HTML dump."), std::string::npos) << w.imm_out();
}

/* Armor whose wear flags fit no armor table is a problem row with its skins under it; a weapon
 * with a bad bulk is listed only when its kind is in the run. */
TEST(ActWiz, Obj2htmlListsUnplacedArmorAndBulkByKind)
{
    {
        SkinWorld w;
        w.proto[0].obj_flags.type_flag = ITEM_ARMOR;
        w.proto[0].obj_flags.wear_flags = ITEM_TAKE;
        std::string reply;
        std::string page = run_obj2html(w, "armor", &reply);
        size_t at = page.find("wear flags 1 fit no armor table");
        ASSERT_NE(at, std::string::npos) << page;
        EXPECT_NE(page.find("skin of 4512", at), std::string::npos) << page;
        EXPECT_NE(reply.find("\n1 problem object listed at the end."), std::string::npos) << reply;
    }
    {
        SkinWorld w;
        w.proto[0].obj_flags.value[3] = 0; /* a whip */
        w.proto[0].obj_flags.value[2] = 12;
        std::string reply;
        std::string page = run_obj2html(w, "slash", &reply);
        EXPECT_EQ(page.find("bulk 12"), std::string::npos) << "not a slashing weapon: " << page;
        EXPECT_EQ(reply.find("problem object"), std::string::npos) << reply;
        page = run_obj2html(w, "whip", &reply);
        EXPECT_NE(page.find("bulk 12 fits no one- or two-handed table"), std::string::npos) << page;
    }
}

/* stat reads the family from the prototype: a copy made while its prototype was a skin shows no
 * "Skin of" once implement has made the prototype plain. */
TEST(ActWiz, StatSkinLineFollowsThePrototype)
{
    SkinWorld w;
    obj_data* skin = w.load(kSkinOwn);
    obj_to_char(skin, w.imm);
    w.proto[1].obj_flags.skin_base = 0; /* demoted at implement; the copy still says 4512 */
    w.imm_desc.small_outbuf[0] = '\0';
    w.imm_desc.bufptr = 0;
    do_stat_object(w.imm, skin);
    EXPECT_EQ(w.imm_out().find("Skin of"), std::string::npos) << w.imm_out();
}

TEST(ActWiz, RestyleOwnItem)
{
    SkinWorld w;
    obj_data* sword = w.load(kSkinBase);
    obj_to_char(sword, w.imm);
    w.run("sword 4513");
    EXPECT_EQ(w.imm_out(), "Restyled obj 4512 (a long steel sword) to obj 4513 (a slender elven blade).\n\r");
    ASSERT_NE(w.imm->carrying, nullptr);
    EXPECT_EQ(obj_index[w.imm->carrying->item_number].virt, kSkinOwn);
    EXPECT_TRUE(IS_SET(PLR_FLAGS(w.imm), PLR_CRASH));
}

TEST(ActWiz, RestyleReplyFits78Columns)
{
    SkinWorld w;
    std::snprintf(w.text[0], sizeof(w.text[0]), "a very long and heavily notched steel sword");
    std::snprintf(w.text[1], sizeof(w.text[1]), "a slender and finely wrought elven blade");
    obj_data* sword = w.load(kSkinBase);
    obj_to_char(sword, w.imm);
    w.run("sword 4513");
    const std::string out = w.imm_out();
    EXPECT_EQ(out, "Restyled obj 4512 (a very long and heavi) to obj 4513 (a slender and finely ).\n\r");
    EXPECT_EQ(out.size() - 2, 78u) << out;

    /* a short old text leaves its room to the new one */
    std::snprintf(w.text[0], sizeof(w.text[0]), "a sword");
    std::snprintf(w.text[1], sizeof(w.text[1]), "a slender, finely wrought and runed elven blade");
    obj_data* other = w.load(kSkinBase);
    obj_to_char(other, w.imm);
    w.run("sword 4513");
    EXPECT_EQ(w.imm_out(), "Restyled obj 4512 (a sword) to obj 4513 (a slender, finely wrought and runed).\n\r");
}

TEST(ActWiz, RestylePlayerWornItem)
{
    SkinWorld w;
    obj_data* sword = w.load(kSkinBase);
    equip_char(w.pc, sword, WIELD);
    REMOVE_BIT(PLR_FLAGS(w.pc), PLR_CRASH);
    w.pc_desc.small_outbuf[0] = '\0';
    w.pc_desc.bufptr = 0;
    w.run("aragorn sword 4514");
    EXPECT_EQ(w.imm_out(), "Restyled obj 4512 (a long steel sword) to obj 4514 (a plain dagger).\n\r");
    ASSERT_NE(w.pc->equipment[WIELD], nullptr);
    EXPECT_EQ(obj_index[w.pc->equipment[WIELD]->item_number].virt, kSkinPlain);
    EXPECT_TRUE(IS_SET(PLR_FLAGS(w.pc), PLR_CRASH));
    /* The player is told, without the immortal's name. */
    EXPECT_EQ(std::string(w.pc_desc.output), "A long steel sword has been restyled into a plain dagger.\n\r");
}

TEST(ActWiz, RestyleRefusesOutOfFamily)
{
    SkinWorld w;
    obj_data* sword = w.load(kSkinBase);
    obj_to_char(sword, w.imm);
    w.run("sword 4600");
    EXPECT_EQ(w.imm_out(), "Obj 4600 is not a look of obj 4512.\n\r");
    EXPECT_EQ(w.imm->carrying, sword);
    EXPECT_EQ(obj_index[sword->item_number].virt, kSkinBase);
    w.run("sword 9999");
    EXPECT_EQ(w.imm_out(), "There is no obj 9999.\n\r");
    w.run("sword 4512");
    EXPECT_EQ(w.imm_out(), "It is already obj 4512.\n\r");
    w.run("sword");
    EXPECT_EQ(w.imm_out(), "Restyle what to which vnum?\n\r");
    w.run("axe 4513");
    EXPECT_EQ(w.imm_out(), "You don't see that.\n\r");
    w.run("nobody sword 4513");
    EXPECT_EQ(w.imm_out(), "No such player.\n\r");
    EXPECT_EQ(w.imm->carrying, sword);
}

std::vector<std::string> stat_skins_lines(const std::vector<int>& vnums);

/* A long Skins list wraps, indented under the first line: every vnum is shown once and no line
 * passes 78 columns; only the last vnum has no comma. */
TEST(ActWiz, StatSkinsListWrapsWithin78Columns)
{
    EXPECT_TRUE(stat_skins_lines({}).empty());
    EXPECT_EQ(stat_skins_lines({ 4513, 4514 }), std::vector<std::string>({ "Skins: 4513, 4514" }));

    std::vector<int> vnums;
    for (int v = 10000; v < 10030; ++v)
        vnums.push_back(v);
    std::vector<std::string> lines = stat_skins_lines(vnums);
    ASSERT_GT(lines.size(), 1u);
    EXPECT_EQ(lines[0].rfind("Skins: 10000,", 0), 0u) << lines[0];
    std::string all;
    for (size_t i = 0; i < lines.size(); ++i) {
        EXPECT_LE(lines[i].size(), 78u) << lines[i];
        if (i > 0)
            EXPECT_EQ(lines[i].rfind("       1", 0), 0u) << "indented under the first: " << lines[i];
        EXPECT_EQ(lines[i].back() == ',', i + 1 < lines.size()) << lines[i];
        all += lines[i];
    }
    for (int v : vnums)
        EXPECT_NE(all.find(std::to_string(v)), std::string::npos) << v;
}

/* A long base name is cut so the Skin of line stays within 78 columns. */
TEST(ActWiz, StatSkinOfLineFits78Columns)
{
    SkinWorld w;
    static char long_name[] = "a very long, gleaming, intricately engraved and finely balanced sword of the west";
    obj_proto[real_object(kSkinBase)].short_description = long_name;
    obj_data* skin = w.load(kSkinOwn);
    obj_to_char(skin, w.imm);
    w.imm_desc.small_outbuf[0] = '\0';
    w.imm_desc.bufptr = 0;
    do_stat_object(w.imm, skin);
    std::string out = w.imm_out();
    size_t at = out.find("Skin of: obj 4512 (a very long");
    ASSERT_NE(at, std::string::npos) << out;
    std::string line = out.substr(at, out.find("\n\r", at) - at);
    EXPECT_EQ(line.size(), 78u) << line;
    EXPECT_EQ(line.back(), ')') << line;
}

TEST(ActWiz, StatShowsSkinLines)
{
    SkinWorld w;
    obj_data* base = w.load(kSkinBase);
    obj_data* skin = w.load(kSkinOwn);
    obj_data* key = w.load(kSkinKey);
    for (obj_data* o : { base, skin, key })
        obj_to_char(o, w.imm);

    w.imm_desc.small_outbuf[0] = '\0';
    w.imm_desc.bufptr = 0;
    do_stat_object(w.imm, skin);
    EXPECT_NE(w.imm_out().find("Skin of: obj 4512 (a long steel sword)\n\r"), std::string::npos) << w.imm_out();
    EXPECT_EQ(w.imm_out().find("Skins:"), std::string::npos);

    w.imm_desc.small_outbuf[0] = '\0';
    w.imm_desc.bufptr = 0;
    do_stat_object(w.imm, base);
    EXPECT_NE(w.imm_out().find("Skins: 4513, 4514\n\r"), std::string::npos) << w.imm_out();
    EXPECT_EQ(w.imm_out().find("Skin of:"), std::string::npos);

    w.imm_desc.small_outbuf[0] = '\0';
    w.imm_desc.bufptr = 0;
    do_stat_object(w.imm, key);
    EXPECT_EQ(w.imm_out().find("Skin"), std::string::npos);
}

TEST(ActWiz, StatRoomShowsNoPrototypeNumberForACorpse)
{
    SkinWorld skin_world;
    // stat room asks for zone authority, so room 0's zone exists here with no owner.
    owner_list public_owner {};
    zone_data room_zone {};
    constexpr int ROOMS_PER_ZONE = 100; /* do_stat_room asks about zone number / 100 */
    room_zone.number = world[0].number / ROOMS_PER_ZONE;
    room_zone.owners = &public_owner;
    zone_data* const saved_zone_table = zone_table;
    const int saved_top_of_zone_table = top_of_zone_table;
    zone_table = &room_zone;
    top_of_zone_table = 0;

    // A corpse is made in play from no prototype, so it has no prototype number to show.
    obj_data corpse {};
    clear_object(&corpse);
    constexpr int NO_PROTOTYPE = -1; /* the item number of an object with no prototype */
    corpse.item_number = NO_PROTOTYPE;
    char corpse_description[] = "the corpse of a goblin";
    corpse.short_description = corpse_description;
    obj_to_room(&corpse, 0);
    // The sword is listed first, so a number left over from its line could follow the corpse.
    obj_data* sword = skin_world.load(kSkinBase);
    obj_to_room(sword, 0);

    skin_world.imm_desc.small_outbuf[0] = '\0';
    skin_world.imm_desc.bufptr = 0;
    do_stat_room(skin_world.imm);

    const std::string sword_line = "a long steel sword [" + std::to_string(kSkinBase) + "]";
    EXPECT_NE(skin_world.imm_out().find(sword_line), std::string::npos) << skin_world.imm_out();
    EXPECT_NE(skin_world.imm_out().find("the corpse of a goblin"), std::string::npos) << skin_world.imm_out();
    EXPECT_EQ(skin_world.imm_out().find("the corpse of a goblin ["), std::string::npos) << skin_world.imm_out();

    obj_from_room(&corpse);
    extract_obj(sword);
    zone_table = saved_zone_table;
    top_of_zone_table = saved_top_of_zone_table;
}

/* A skin named exactly "gizmo" is a placeholder and stays hidden, as every other gizmo does: not
 * under its parent's row, and not under a problem object in the footer. */
TEST(ActWiz, Obj2htmlHidesGizmoSkins)
{
    {
        SkinWorld w;
        std::snprintf(w.text[2], sizeof(w.text[2]), "gizmo");
        std::string reply;
        std::string page = run_obj2html(w, "weapon", &reply);
        EXPECT_NE(page.find("&nbsp;&nbsp;- a slender elven blade <I>(#4512)</I>"), std::string::npos) << page;
        EXPECT_EQ(page.find("gizmo"), std::string::npos) << page;
    }
    {
        SkinWorld w;
        std::snprintf(w.text[2], sizeof(w.text[2]), "gizmo");
        w.proto[0].obj_flags.value[3] = 22; /* not a weapon type: a problem row */
        std::string reply;
        std::string page = run_obj2html(w, "weapon", &reply);
        ASSERT_NE(page.find("weapon type 22 is not a weapon type"), std::string::npos) << page;
        EXPECT_NE(page.find("a slender elven blade"), std::string::npos) << page;
        EXPECT_EQ(page.find("gizmo"), std::string::npos) << page;
    }
}

namespace {

// Learning not divisible by 5 so per-level subtraction drifts from recounting.
constexpr int LOWERED_LEARNING = 11;
// Practice sessions already spent before demotion, to verify recounting subtracts them.
constexpr int LOWERED_SPENT_SESSIONS = 4;

// Puts a level-10 player in room 0's occupant list with an implementor in room 0, restoring the
// list on destruction.
class AdvanceToALowerLevel {
public:
    AdvanceToALowerLevel()
    {
        if (room_data::BASE_WORLD == nullptr) {
            world.create_bulk(1);
        }
        m_saved_people = world[0].people;

        implementor->player.name = str_dup("Aragorn");
        implementor->player.level = LEVEL_IMPL;
        // Allow the implementor to see the target in the unlit test room.
        SET_BIT(PRF_FLAGS(implementor.get()), PRF_HOLYLIGHT);

        player->player.name = str_dup("Learner");
        player->player.level = 10;
        player->player.race = RACE_HUMAN;
        GET_EXP(player.get()) = xp_to_level(10);
        GET_MINI_LEVEL(player.get()) = 1000;
        GET_MAX_MINI_LEVEL(player.get()) = 1000;
        for (char_ability_data* abilities : { &player->constabilities, &player->abilities, &player->tmpabilities }) {
            abilities->lea = LOWERED_LEARNING;
        }
        player->skills[1] = LOWERED_SPENT_SESSIONS;
        player->update_available_practice_sessions();

        implementor->in_room = 0;
        player->in_room = 0;
        player->next_in_room = nullptr;
        world[0].people = player.get();
    }

    ~AdvanceToALowerLevel()
    {
        world[0].people = m_saved_people;
        implementor->in_room = NOWHERE;
        player->in_room = NOWHERE;
    }

    AdvanceToALowerLevel(const AdvanceToALowerLevel&) = delete;
    AdvanceToALowerLevel& operator=(const AdvanceToALowerLevel&) = delete;

    // Immortal running the advance command.
    owned_character implementor;
    // Level-10 player being demoted by do_advance.
    owned_character player;

private:
    // Room 0's previous occupant list.
    char_data* m_saved_people = nullptr;
};

// Demoting a player with do_advance must recompute available practice sessions from the new level
// rather than subtracting a fixed per-level amount.
TEST(ActWiz, AdvanceToALowerLevelRecountsTheSessionsEarnedThere)
{
    AdvanceToALowerLevel scene;

    char command[] = "learner 9";
    do_advance(scene.implementor, command, nullptr, 0, 0);

    ASSERT_EQ(GET_LEVEL(scene.player.get()), 9);
    // Level 9 earns 56 sessions (down from 62); subtracting 3 + 11 / 5 = 5 gives 57 earned.
    EXPECT_EQ(scene.player->specials2.spells_to_learn, 56 - LOWERED_SPENT_SESSIONS);
}

// An immortal playing a mob with "switch", and the player at the other end of a snoop.
class SnoopedSwitchTest : public ::testing::Test {
protected:
    void SetUp() override
    {
        prepare(m_switched_connection);
        m_switched_connection.character = m_mob;
        m_switched_connection.original = m_immortal;
        m_mob->desc = &m_switched_connection;

        prepare(m_other_connection);
        m_other_connection.character = m_other;
        m_other->desc = &m_other_connection;
    }

    void TearDown() override
    {
        for (char_data* character : { m_immortal.get(), m_mob.get(), m_other.get() }) {
            character->desc = nullptr;
        }
    }

    // The immortal, whose own body waits while they play the mob.
    owned_character m_immortal;
    // The mob the immortal plays.
    owned_character m_mob { MOB_ISNPC };
    // The one who snoops the mob, or is snooped by it.
    owned_character m_other;
    // The immortal's connection, which the mob holds.
    descriptor_data m_switched_connection {};
    // The other's connection.
    descriptor_data m_other_connection {};

private:
    static void prepare(descriptor_data& connection)
    {
        connection.output = connection.small_outbuf;
        connection.bufspace = SMALL_BUFSIZE - 1;
        connection.connected = CON_PLYNG;
    }
};

// The snoop used to stay on the immortal's own session, and the snooper leaving stopped the server.
TEST_F(SnoopedSwitchTest, ReturningEndsASnoopOfTheMob)
{
    m_switched_connection.snoop.snoop_by = m_other;
    m_other_connection.snoop.snooping = m_mob;

    do_return(m_mob, "", nullptr, 0, 0);

    EXPECT_EQ(m_immortal->desc, &m_switched_connection);
    EXPECT_EQ(m_mob->desc, nullptr);
    EXPECT_EQ(m_switched_connection.snoop.snoop_by, nullptr);
    EXPECT_EQ(m_other_connection.snoop.snooping, nullptr);
    EXPECT_STREQ(m_other_connection.output, "Your victim is no longer among us.\n\r");
    EXPECT_STREQ(m_switched_connection.output, "You return to your original body.\n\r")
        << "the immortal must not be told of the snoop";
}

TEST_F(SnoopedSwitchTest, ReturningEndsASnoopByTheMob)
{
    m_switched_connection.snoop.snooping = m_other;
    m_other_connection.snoop.snoop_by = m_mob;

    do_return(m_mob, "", nullptr, 0, 0);

    EXPECT_EQ(m_switched_connection.snoop.snooping, nullptr);
    EXPECT_EQ(m_other_connection.snoop.snoop_by, nullptr);
    EXPECT_STREQ(m_other_connection.output, "") << "the snooped player must not be told of the snoop";
}

} // namespace
