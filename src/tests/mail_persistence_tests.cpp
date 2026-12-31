#include "operational_test_root.h"
#include "scoped_global.h"
#include "test_cleanup.h"
#include "test_storage.h"

#include "../db.h"
#include "../handler.h"
#include "../interpre.h"
#include "../mail.h"
#include "../mail_persistence.h"
#include "../utils.h"

#include <gtest/gtest.h>

#include <cstdlib>
#include <ctime>
#include <deque>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

extern mail_index_type* mail_index;
extern position_list_type* free_list;
extern long file_end_pos;
extern int no_mail;
extern obj_data* object_list;
extern descriptor_data* descriptor_list;
extern int top_of_world;
extern void* create_pointer;
void postmaster_check_mail(char_data* character, int command, const char* argument, char_data* host);
void postmaster_receive_mail(char_data* character, int command, const char* argument, char_data* host);
void report_mail(const char_data* character);

// The postmaster uses this overload. The two-argument declaration in mail.h has no definition.
char* read_delete(const char* recipient, const char* recipient_formatted, int is_good);

namespace {

using rots_tests::ScopedGlobal;
using rots_tests::ScopedMailRedirect;

// Too short for a mail block, so a scan of it reports a damaged file.
constexpr char STAND_IN_TEXT[] = "This file holds no letters. Only a test reads it.";
constexpr std::time_t SENT_AT = 1'650'000'000;
constexpr int GOOD_READER = 1;
constexpr int EVIL_READER = 0;

using Lines = std::vector<std::string>;

// Notes each call with the recipient it names, and hands out the letters a test left waiting.
class MailRecorder : public MailPersistence {
public:
    [[nodiscard]] bool load() override
    {
        calls.push_back("load");
        return load_result;
    }

    [[nodiscard]] bool has_letter(const char* recipient) const override
    {
        calls.push_back(std::string("has ") + recipient);
        return !waiting.empty();
    }

    void deliver(const char* recipient, const MailLetter& letter) override
    {
        calls.push_back(std::string("deliver ") + recipient);
        delivered.push_back(letter);
    }

    [[nodiscard]] std::optional<MailLetter> take_next(const char* recipient) override
    {
        calls.push_back(std::string("take ") + recipient);
        if (waiting.empty()) {
            return std::nullopt;
        }
        const MailLetter letter = waiting.front();
        waiting.pop_front();
        return letter;
    }

    mutable Lines calls; // In the order they came; has_letter() is const but noted too.
    bool load_result = true; // What load() answers.
    std::deque<MailLetter> waiting; // Whoever asks, the first is the next letter.
    std::vector<MailLetter> delivered; // What deliver() was given.
};

using MailText = std::unique_ptr<char, decltype(&std::free)>;

MailText read_letter(const char* recipient, const char* shown_recipient, int is_good)
{
    return { read_delete(recipient, shown_recipient, is_good), &std::free };
}

// A recorder is the storage, and a stand-in lies where the mail file would be.
class MailStorageCalls : public testing::Test {
protected:
    void SetUp() override
    {
        ASSERT_TRUE(sandbox.enter());
        ASSERT_NO_FATAL_FAILURE(file.create(MAIL_FILE, STAND_IN_TEXT));
        redirect.emplace(recorder);
    }

    void TearDown() override
    {
        while (free_list != nullptr) {
            position_list_type* const block = free_list;
            free_list = block->next;
            std::free(block);
        }
    }

    OperationalTestRoot sandbox; // Owns the temporary working directory.
    rots_tests::StandInFile file; // Shows whether the game touches the mail file.
    MailRecorder recorder; // The storage while the redirect lasts.
    std::optional<ScopedMailRedirect> redirect; // Reset it to use the server's files.

private:
    ScopedGlobal<int> release { global_release_flag, 1 }; // Lets RELEASE free memory.
    ScopedGlobal<void*> allocation { create_pointer, nullptr }; // Restores CREATE's scratch pointer.
    ScopedGlobal<mail_index_type*> index { mail_index, nullptr }; // Starts without letters.
    ScopedGlobal<position_list_type*> free_blocks { free_list, nullptr }; // Starts without free blocks.
    ScopedGlobal<long> file_end { file_end_pos, 0 }; // Starts at the beginning of the file.
    ScopedGlobal<int> disabled { no_mail, 0 }; // A mail error sets it.
};

TEST_F(MailStorageCalls, TheBootScanReportsWhatTheStorageAnswers)
{
    for (const bool is_whole : { true, false }) {
        SCOPED_TRACE(is_whole);
        recorder.calls.clear();
        recorder.load_result = is_whole;
        testing::internal::CaptureStderr();
        const int result = scan_file();
        EXPECT_EQ(testing::internal::GetCapturedStderr(), "");
        EXPECT_EQ(result, is_whole ? 1 : 0);
        EXPECT_EQ(recorder.calls, Lines({ "load" }));
    }
    file.expect_untouched();
}

TEST_F(MailStorageCalls, AskingForMailAsksTheStorageOnceWithTheNameAsGiven)
{
    EXPECT_EQ(has_mail("SaM"), 0);
    EXPECT_EQ(recorder.calls, Lines({ "has SaM" }));

    recorder.calls.clear();
    recorder.waiting.push_back({ "Glorfindel", SENT_AT, "words" });
    EXPECT_EQ(has_mail("SaM"), 1);
    EXPECT_EQ(recorder.calls, Lines({ "has SaM" }));

    recorder.calls.clear();
    recorder.waiting.clear();
    EXPECT_EQ(has_mail(""), 0);
    EXPECT_EQ(recorder.calls, Lines({ "has " })) << "The storage answers for an empty name";
    file.expect_untouched();
}

TEST_F(MailStorageCalls, SendingDeliversOneLetterWithItsNamesTextAndTime)
{
    // Longer than two blocks of the mail file, with a line end and a printf directive in it.
    const std::string text = std::string(200, 'x') + "\n\r100%s sure.\n\r";
    std::string typed = text;
    char recipient[] = "SaM";
    const std::time_t before = std::time(nullptr);
    store_mail(recipient, "Glorfindel", typed.data());
    const std::time_t after = std::time(nullptr);

    EXPECT_EQ(recorder.calls, Lines({ "deliver SaM" }));
    ASSERT_EQ(recorder.delivered.size(), 1u);
    const MailLetter& letter = recorder.delivered.front();
    EXPECT_EQ(letter.sender, "Glorfindel");
    EXPECT_EQ(letter.text, text);
    EXPECT_GE(letter.sent_at, before);
    EXPECT_LE(letter.sent_at, after);
    EXPECT_STREQ(recipient, "SaM");
    file.expect_untouched();
}

TEST_F(MailStorageCalls, AnAbortedLetterOrAnEmptyFieldNeverReachesTheStorage)
{
    char recipient[] = "Sam";
    char words[] = "words";
    char empty[] = "";
    testing::internal::CaptureStderr();
    store_mail(recipient, "Glorfindel", nullptr);
    store_mail(empty, "Glorfindel", words);
    store_mail(recipient, "", words);
    store_mail(recipient, "Glorfindel", empty);
    testing::internal::GetCapturedStderr();
    EXPECT_EQ(recorder.calls, Lines { });
    file.expect_untouched();
}

TEST_F(MailStorageCalls, ReadingWithAnEmptyNameLogsAnErrorAndAsksNothing)
{
    recorder.waiting.push_back({ "Glorfindel", SENT_AT, "words" });
    testing::internal::CaptureStderr();
    const MailText without_recipient = read_letter("", "Sam", GOOD_READER);
    const std::string recipient_log = testing::internal::GetCapturedStderr();
    testing::internal::CaptureStderr();
    const MailText without_shown_name = read_letter("sam", "", GOOD_READER);
    const std::string shown_name_log = testing::internal::GetCapturedStderr();

    constexpr char EMPTY_NAME[] = "SYSERR: Mail system -- non-fatal error #6.";
    EXPECT_NE(recipient_log.find(EMPTY_NAME), std::string::npos) << recipient_log;
    EXPECT_NE(shown_name_log.find(EMPTY_NAME), std::string::npos) << shown_name_log;
    EXPECT_EQ(without_recipient, nullptr);
    EXPECT_EQ(without_shown_name, nullptr);
    EXPECT_EQ(recorder.calls, Lines { });
    file.expect_untouched();
}

TEST_F(MailStorageCalls, ALetterFromTheStorageGetsTheHeadingOfItsReadersSide)
{
    const std::string text = std::string(200, 'x') + "\n\r100%s sure.\n\r";
    // The storage gives the time as a number, and the reader sees it in the server's time zone.
    const std::string sent_on(std::ctime(&SENT_AT), 24);
    const std::string names_and_text = "Date: " + sent_on + "\n\r  To: Sam\n\rFrom: Glorfindel\n\r\n\r" + text;

    recorder.waiting.push_back({ "Glorfindel", SENT_AT, text });
    const MailText good_letter = read_letter("sAm", "Sam", GOOD_READER);
    ASSERT_NE(good_letter, nullptr);
    EXPECT_EQ(good_letter.get(), " --- Postal Service of Gondor ---\n\r" + names_and_text);
    EXPECT_EQ(recorder.calls, Lines({ "take sAm" }));

    recorder.calls.clear();
    recorder.waiting.push_back({ "Glorfindel", SENT_AT, text });
    const MailText evil_letter = read_letter("sAm", "Sam", EVIL_READER);
    ASSERT_NE(evil_letter, nullptr);
    EXPECT_EQ(evil_letter.get(), " !!! Subversive Messaging System !!!\n\r" + names_and_text);
    EXPECT_EQ(recorder.calls, Lines({ "take sAm" }));
    file.expect_untouched();
}

TEST_F(MailStorageCalls, WithNothingFromTheStorageThereIsNoLetterAndNoSecondError)
{
    testing::internal::CaptureStderr();
    const MailText letter = read_letter("sam", "Sam", GOOD_READER);
    EXPECT_EQ(testing::internal::GetCapturedStderr(), "") << "The storage logs why it has no letter";
    EXPECT_EQ(letter, nullptr);
    EXPECT_EQ(recorder.calls, Lines({ "take sam" }));
    EXPECT_EQ(no_mail, 0);
    file.expect_untouched();
}

TEST_F(MailStorageCalls, WithoutARedirectLettersUseTheServersFile)
{
    redirect.reset();
    std::error_code error;
    ASSERT_TRUE(std::filesystem::remove(MAIL_FILE, error)) << error.message();
    testing::internal::CaptureStderr();
    const bool is_whole = storage().mail.load();
    testing::internal::GetCapturedStderr();
    EXPECT_TRUE(is_whole);
    ASSERT_TRUE(std::filesystem::exists(MAIL_FILE, error)) << "Loading creates a missing mail file";

    const std::string text = std::string(200, 'x') + "\n\rend";
    storage().mail.deliver("SaM", { "Glorfindel", SENT_AT, text });
    EXPECT_GT(std::filesystem::file_size(MAIL_FILE, error), text.size()) << "The letter is stored at once";
    EXPECT_TRUE(storage().mail.has_letter("sam"));
    EXPECT_FALSE(storage().mail.has_letter("frodo"));

    const std::optional<MailLetter> letter = storage().mail.take_next("sAm");
    ASSERT_TRUE(letter.has_value());
    EXPECT_EQ(letter->sender, "Glorfindel");
    EXPECT_EQ(letter->sent_at, SENT_AT);
    EXPECT_EQ(letter->text, text);
    EXPECT_FALSE(storage().mail.has_letter("sam"));

    testing::internal::CaptureStderr();
    const std::optional<MailLetter> nothing = storage().mail.take_next("sam");
    testing::internal::GetCapturedStderr();
    EXPECT_FALSE(nothing.has_value());
    EXPECT_EQ(recorder.calls, Lines { });
}

TEST_F(MailStorageCalls, AnEndedRedirectReturnsLettersToTheEarlierDestination)
{
    MailRecorder inner_recorder;
    {
        const ScopedMailRedirect inner_redirect(inner_recorder);
        storage().mail.deliver("sam", { "Glorfindel", SENT_AT, "words" });
    }
    EXPECT_EQ(inner_recorder.calls, Lines({ "deliver sam" }));
    EXPECT_EQ(recorder.calls, Lines { });

    storage().mail.deliver("frodo", { "Glorfindel", SENT_AT, "words" });
    EXPECT_EQ(inner_recorder.calls, Lines({ "deliver sam" }));
    EXPECT_EQ(recorder.calls, Lines({ "deliver frodo" }));
}

// A player and a postmaster in the only room of the world.
class PostOfficeStorageCalls : public MailStorageCalls {
protected:
    void SetUp() override
    {
        ASSERT_NO_FATAL_FAILURE(MailStorageCalls::SetUp());
        clear_char(&reader, MOB_VOID);
        reader.player.name = reader_name;
        reader.player.level = LEVEL_IMPL;
        reader.in_room = 0;
        reader.desc = &connection;
        reader.next_in_room = &postmaster;
        GET_POS(&reader) = POSITION_STANDING;
        SET_BIT(PRF_FLAGS(&reader), PRF_HOLYLIGHT);
        connection.character = &reader;
        connection.connected = CON_PLYNG;
        connection.output = connection.small_outbuf;
        connection.bufspace = SMALL_BUFSIZE - 1;

        clear_char(&postmaster, MOB_ISNPC);
        SET_BIT(MOB_FLAGS(&postmaster), MOB_ISNPC);
        postmaster.player.name = postmaster_name;
        postmaster.player.short_descr = postmaster_name;
        postmaster.in_room = 0;
        GET_POS(&postmaster) = POSITION_STANDING;
        room.people = &reader;
    }

    void TearDown() override
    {
        while (reader.carrying != nullptr) {
            extract_obj(reader.carrying);
        }
        MailStorageCalls::TearDown();
    }

    // Everything sent to the player so far.
    std::string output() const { return connection.output; }

    char_data reader { }; // Asks for its mail.
    char_data postmaster { }; // Hands it over.

private:
    char reader_name[16] = "Sam"; // Borrowed by the player.
    char postmaster_name[16] = "postmaster"; // Borrowed by the postmaster.
    descriptor_data connection { }; // Collects what the player is told.
    room_data room { }; // The only room of the world.
    ClearedCharacterRelease release_reader { &reader }; // Frees what clear_char allocated.
    ClearedCharacterRelease release_postmaster { &postmaster }; // Frees what clear_char allocated.
    TestDescriptorRelease release_connection { &connection }; // Gives back its output buffer.
    ScopedGlobal<room_data*> rooms { room_data::BASE_WORLD, &room }; // Makes it world[0].
    ScopedGlobal<int> room_count { room_data::BASE_LENGTH, 1 }; // Keeps room lookups in bounds.
    ScopedGlobal<int> last_room { top_of_world, 0 }; // No room after it.
    ScopedGlobal<obj_data*> objects { object_list, nullptr }; // Holds only the letters.
    ScopedGlobal<descriptor_data*> descriptors { descriptor_list, nullptr }; // Nobody reads the staff log.
};

TEST_F(PostOfficeStorageCalls, ReceiveTakesThreeLettersOneAtATime)
{
    recorder.waiting = {
        { "Glorfindel", SENT_AT, "first words" },
        { "Frodo", SENT_AT, "second words" },
        { "Merry", SENT_AT, "third words" },
    };
    postmaster_receive_mail(&reader, 0, "", &postmaster);

    // The first question decides whether to refuse, and one more comes before and after each letter.
    const Lines expected_calls {
        "has sam",
        "has sam",
        "take sam",
        "has sam",
        "take sam",
        "has sam",
        "take sam",
        "has sam",
    };
    EXPECT_EQ(recorder.calls, expected_calls);

    Lines carried_texts;
    for (const obj_data* letter = reader.carrying; letter != nullptr; letter = letter->next_content) {
        carried_texts.push_back(letter->action_description);
    }
    ASSERT_EQ(carried_texts.size(), 3u);
    // The letter handed over last is on top.
    EXPECT_NE(carried_texts[0].find("From: Merry\n\r\n\rthird words"), std::string::npos) << carried_texts[0];
    EXPECT_NE(carried_texts[1].find("From: Frodo\n\r\n\rsecond words"), std::string::npos) << carried_texts[1];
    EXPECT_NE(carried_texts[2].find("From: Glorfindel\n\r\n\rfirst words"), std::string::npos) << carried_texts[2];
    file.expect_untouched();
}

TEST_F(PostOfficeStorageCalls, TheCheckCommandAndTheLoginNoticeAskTheStorage)
{
    postmaster_check_mail(&reader, 0, "", &postmaster);
    report_mail(&reader);
    EXPECT_NE(output().find("Sorry, you don't have any mail waiting."), std::string::npos) << output();
    EXPECT_NE(output().find("There is no mail for you."), std::string::npos) << output();

    recorder.waiting.push_back({ "Glorfindel", SENT_AT, "words" });
    postmaster_check_mail(&reader, 0, "", &postmaster);
    report_mail(&reader);
    EXPECT_NE(output().find("'You have mail waiting.'"), std::string::npos) << output();
    EXPECT_NE(output().find("You have new mail waiting."), std::string::npos) << output();
    EXPECT_EQ(recorder.calls, Lines({ "has sam", "has Sam", "has sam", "has Sam" }));
    EXPECT_EQ(recorder.waiting.size(), 1u) << "Asking takes no letter";
    file.expect_untouched();
}

} // namespace
