#include "../db.h"
#include "../mail.h"
#include "operational_test_root.h"
#include "rots/staff_codecs/mail_codec.h"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <iterator>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

extern mail_index_type* mail_index;
extern position_list_type* free_list;
extern long file_end_pos;
extern int no_mail;
extern void* create_pointer;

// The postmaster uses this overload. The two-argument declaration in mail.h has no definition.
char* read_delete(const char* recipient, const char* recipient_formatted, int is_good);

namespace {

namespace codec = rots::staff_codecs;

// The 32-bit file uses byte offsets, including zero, for links to continuation blocks.
constexpr std::size_t BLOCK_BYTES = 100;
constexpr std::size_t HEADER_PAYLOAD = 55;
constexpr std::size_t CONTINUATION_PAYLOAD = 95;
constexpr std::size_t TIMESTAMP_OFFSET = 40;
constexpr int GOOD_ALIGNMENT = 1;
constexpr int EVIL_ALIGNMENT = 0;

// Place one signed field in the little-endian file image independently of the server structs.
void put_word(std::string& out_bytes, std::size_t offset, std::int32_t value)
{
    auto bits = static_cast<std::uint32_t>(value);
    for (std::size_t index = 0; index < 4; ++index) {
        out_bytes[offset + index] = static_cast<char>(bits & 0xff);
        bits >>= 8;
    }
}

// Build a contiguous chain for a new file. All text fields include zero-filled spare space.
[[nodiscard]] std::string expected_letter(std::string_view body, std::int32_t timestamp)
{
    std::string bytes(BLOCK_BYTES, '\0');
    put_word(bytes, 0, -1);
    put_word(bytes, 4, -2);
    bytes.replace(8, 10, "Glorfindel");
    bytes.replace(24, 3, "sam");
    put_word(bytes, TIMESTAMP_OFFSET, timestamp);
    const std::string_view first = body.substr(0, HEADER_PAYLOAD);
    const std::size_t first_length = first.size();
    bytes.replace(44, first_length, first);
    body.remove_prefix(first_length);

    std::size_t previous_link = 4;
    while (!body.empty()) {
        const std::size_t offset = bytes.size();
        put_word(bytes, previous_link, static_cast<std::int32_t>(offset));
        bytes.resize(offset + BLOCK_BYTES, '\0');
        put_word(bytes, offset, -2);
        const std::string_view chunk = body.substr(0, CONTINUATION_PAYLOAD);
        const std::size_t chunk_length = chunk.size();
        bytes.replace(offset + 4, chunk_length, chunk);
        body.remove_prefix(chunk_length);
        previous_link = offset;
    }
    return bytes;
}

void write_mail_file(std::string_view bytes)
{
    std::ofstream output(MAIL_FILE, std::ios::binary);
    ASSERT_TRUE(output);
    output << bytes;
    output.close();
    ASSERT_TRUE(output);
}

[[nodiscard]] std::string mail_bytes()
{
    std::ifstream input(MAIL_FILE, std::ios::binary);
    EXPECT_TRUE(input);
    const std::istreambuf_iterator<char> start(input);
    const std::istreambuf_iterator<char> end;
    return { start, end };
}

void release_offsets(position_list_type*& in_out_list)
{
    while (in_out_list) {
        position_list_type_d* current = in_out_list;
        in_out_list = current->next;
        std::free(current);
    }
}

// Simulate a fresh process before rescanning. The scanner adds to any lists already present.
void forget_mail_state()
{
    while (mail_index) {
        mail_index_type_d* current = mail_index;
        mail_index = current->next;
        release_offsets(current->list_start);
        std::free(current);
    }
    release_offsets(free_list);
    file_end_pos = 0;
    no_mail = 0;
}

// Isolate the process-wide post office and restore any other test's pending mail on exit.
class LegacyMail : public testing::Test {
protected:
    void SetUp() override
    {
        testing::Test::SetUp();
        ASSERT_TRUE(sandbox.enter());
    }

    void TearDown() override
    {
        forget_mail_state();
        mail_index = saved_index;
        free_list = saved_free_list;
        file_end_pos = saved_end;
        no_mail = saved_disabled;
        global_release_flag = saved_release;
        create_pointer = saved_allocation;
        testing::Test::TearDown();
    }

private:
    OperationalTestRoot sandbox; // Keeps the relative mail path inside this case's private tree.
    mail_index_type* const saved_index = std::exchange(mail_index, nullptr); // Previous recipients.
    position_list_type* const saved_free_list = std::exchange(free_list, nullptr); // Prior free blocks.
    const long saved_end = std::exchange(file_end_pos, 0); // Append position for the previous file.
    const int saved_disabled = std::exchange(no_mail, 0); // Previous boot's mail policy.
    const int saved_release = std::exchange(global_release_flag, 1); // Allow delivery to free nodes.
    void* const saved_allocation = create_pointer; // RELEASE clears the allocator's scratch pointer.
};

// Check the scan result and let each case match stable fragments of its timestamped diagnostics.
[[nodiscard]] std::string scan_log(int expected_result)
{
    testing::internal::CaptureStderr();
    const int result = scan_file();
    const std::string messages = testing::internal::GetCapturedStderr();
    EXPECT_EQ(result, expected_result) << messages;
    return messages;
}

// Each line's message. A line that does not start with a plain timestamp is kept whole.
[[nodiscard]] std::vector<std::string> logged_messages(const std::string& log)
{
    constexpr std::size_t TIMESTAMP_LENGTH = std::string_view("Mon Dec 28 12:00:00").size();
    constexpr std::string_view TIMESTAMP_END = " :: ";
    std::vector<std::string> messages;
    std::istringstream input(log);
    std::string line;
    while (std::getline(input, line)) {
        if (line.find(TIMESTAMP_END) == TIMESTAMP_LENGTH) {
            line.erase(0, TIMESTAMP_LENGTH + TIMESTAMP_END.size());
        }
        messages.push_back(line);
    }
    return messages;
}

TEST_F(LegacyMail, CreatesMissingFileThenReportsAnEmptyMailboxOnRestart)
{
    const std::string created = scan_log(1);
    EXPECT_NE(created.find("Mail file non-existant... creating new file."), std::string::npos);
    const std::string created_file = mail_bytes();
    EXPECT_TRUE(created_file.empty());
    forget_mail_state();
    const std::string scanned = scan_log(1);
    EXPECT_NE(scanned.find("0 bytes read."), std::string::npos);
    EXPECT_NE(scanned.find("Mail file read -- 0 messages."), std::string::npos);
    EXPECT_EQ(mail_index, nullptr);
    EXPECT_EQ(free_list, nullptr);
    EXPECT_EQ(file_end_pos, 0);
    EXPECT_EQ(no_mail, 0);
}

TEST_F(LegacyMail, RejectsPartialTailAfterIndexingWholeBlocksAndLeavesDisablingToBoot)
{
    std::string bytes = expected_letter("active", 123456);
    bytes.resize(2 * BLOCK_BYTES, '\0');
    put_word(bytes, BLOCK_BYTES, -3);
    bytes += "tail";
    ASSERT_NO_FATAL_FAILURE(write_mail_file(bytes));
    const std::string messages = scan_log(0);
    EXPECT_NE(messages.find("204 bytes read."), std::string::npos);
    EXPECT_NE(messages.find("SYSERR: Error booting mail system -- Mail file corrupt!"), std::string::npos);
    EXPECT_NE(messages.find("SYSERR: Mail disabled!"), std::string::npos);
    EXPECT_EQ(no_mail, 0);
    EXPECT_EQ(file_end_pos, 204);
    EXPECT_TRUE(has_mail("SAM"));
    ASSERT_NE(free_list, nullptr);
    EXPECT_EQ(free_list->position, 100);
    EXPECT_EQ(free_list->next, nullptr);
    EXPECT_EQ(mail_bytes(), bytes);
}

// Compare the complete delivery, including the local calendar date printed by the server.
void expect_delivery(std::string_view body, std::time_t timestamp, int alignment)
{
    char* const delivered = read_delete("sAm", "Sam", alignment);
    const std::unique_ptr<char, decltype(&std::free)> letter(delivered, &std::free);
    ASSERT_NE(letter, nullptr);
    std::string expected = " --- Postal Service of Gondor ---\n\r";
    if (alignment == EVIL_ALIGNMENT) {
        expected = " !!! Subversive Messaging System !!!\n\r";
    }
    const char* calendar = std::ctime(&timestamp);
    ASSERT_NE(calendar, nullptr);
    expected += "Date: ";
    expected.append(calendar, 24);
    expected += "\n\r  To: Sam\n\rFrom: Glorfindel\n\r\n\r";
    expected += body;
    EXPECT_EQ(expected, letter.get());
}

// Bracket the one variable field before comparing every other byte of the saved chain.
void check_body_length(std::size_t length)
{
    ASSERT_NO_FATAL_FAILURE(write_mail_file({ }));
    std::string body(length, 'a');
    for (std::size_t index = 0; index < length; ++index) {
        body[index] = static_cast<char>('a' + index % 26);
    }
    const std::string original = body;
    char recipient[] = "SaM";
    char* const text = body.data();
    const std::time_t before = std::time(nullptr);
    store_mail(recipient, "Glorfindel", text);
    const std::time_t after = std::time(nullptr);
    const std::string bytes = mail_bytes();
    ASSERT_GE(bytes.size(), BLOCK_BYTES);
    std::uint32_t timestamp = 0;
    for (std::size_t index = 0; index < 4; ++index) {
        const auto octet = static_cast<unsigned char>(bytes[TIMESTAMP_OFFSET + index]);
        timestamp |= static_cast<std::uint32_t>(octet) << (8 * index);
    }
    ASSERT_GE(static_cast<std::time_t>(timestamp), before);
    ASSERT_LE(static_cast<std::time_t>(timestamp), after);
    std::string expected = expected_letter(original, static_cast<std::int32_t>(timestamp));
    ASSERT_EQ(bytes, expected);
    EXPECT_EQ(file_end_pos, static_cast<long>(expected.size()));
    EXPECT_TRUE(has_mail("sam"));
    EXPECT_FALSE(has_mail("other"));
    ASSERT_NO_FATAL_FAILURE(expect_delivery(original, timestamp, GOOD_ALIGNMENT));
    EXPECT_FALSE(has_mail("Sam"));
    position_list_type_d* released = free_list;
    for (std::size_t remaining = expected.size(); remaining > 0; remaining -= BLOCK_BYTES) {
        const std::size_t offset = remaining - BLOCK_BYTES;
        put_word(expected, offset, -3);
        ASSERT_NE(released, nullptr);
        EXPECT_EQ(released->position, static_cast<long>(offset));
        released = released->next;
    }
    EXPECT_EQ(released, nullptr);
    EXPECT_EQ(mail_bytes(), expected);
}

TEST_F(LegacyMail, StoresAndReclaimsExactBlocksAcrossHeaderAndContinuationBoundaries)
{
    constexpr std::array<std::size_t, 6> LENGTHS { 1, 55, 56, 150, 151, 4000 };
    for (const std::size_t length : LENGTHS) {
        SCOPED_TRACE(length);
        ASSERT_NO_FATAL_FAILURE(check_body_length(length));
        forget_mail_state();
    }
}

TEST_F(LegacyMail, StoresLettersTheImporterDecodesFieldForField)
{
    // One letter as its sender writes it.
    struct Letter {
        std::string recipient; // Name as typed. The server saves it in lowercase.
        std::string saved_recipient; // Name as saved, which is also the mailbox key.
        std::string sender; // Name as saved and shown.
        std::string body; // Complete text.
    };
    // Bodies that fill one block, just overflow it, and need three blocks. Recipients are in
    // mailbox order.
    const std::array<Letter, 3> letters { {
        { "Arin", "arin", "Glorfindel", std::string(HEADER_PAYLOAD, 'a') },
        { "bELE", "bele", "FifteenLetters!", std::string(HEADER_PAYLOAD, 'b') + "\n" },
        { "Caro", "caro", "Al", std::string(HEADER_PAYLOAD + CONTINUATION_PAYLOAD, 'c') + "\xe9\r\nend" },
    } };

    // Deliver a long letter first, so the new ones reuse its blocks from the end of the file back.
    ASSERT_NO_FATAL_FAILURE(write_mail_file({ }));
    char first_recipient[] = "Sam";
    std::string delivered_body(HEADER_PAYLOAD + 4 * CONTINUATION_PAYLOAD, 'd');
    store_mail(first_recipient, "Glorfindel", delivered_body.data());
    char* const delivered = read_delete("sam", "Sam", GOOD_ALIGNMENT);
    const std::unique_ptr<char, decltype(&std::free)> consumed(delivered, &std::free);
    ASSERT_NE(consumed, nullptr);

    const std::time_t before = std::time(nullptr);
    for (const Letter& letter : letters) {
        std::string recipient = letter.recipient;
        std::string body = letter.body;
        const char* const sender = letter.sender.c_str();
        store_mail(recipient.data(), sender, body.data());
    }
    const std::time_t after = std::time(nullptr);

    const std::string bytes = mail_bytes();
    const codec::Result<codec::LegacyMail> decoded = codec::decode_legacy_mail(bytes);
    ASSERT_TRUE(decoded);
    const codec::LegacyMail& mailboxes = *decoded.value();
    ASSERT_EQ(mailboxes.size(), letters.size());
    for (std::size_t index = 0; index < letters.size(); ++index) {
        SCOPED_TRACE(index);
        const Letter& letter = letters[index];
        const std::pair<std::string, codec::MailRecords>& mailbox = mailboxes[index];
        EXPECT_EQ(mailbox.first, letter.saved_recipient);
        ASSERT_EQ(mailbox.second.entries.size(), 1u);
        const rots::persistence_dto::MailMessage& message = mailbox.second.entries.front();
        EXPECT_FALSE(message.sender);
        EXPECT_FALSE(message.recipient);
        EXPECT_EQ(message.sender_name, letter.sender);
        EXPECT_EQ(message.recipient_name, letter.saved_recipient);
        EXPECT_GE(message.sent_at, before);
        EXPECT_LE(message.sent_at, after);
        EXPECT_EQ(message.body, letter.body);
    }
}

TEST_F(LegacyMail, FollowsABackwardLinkToZeroAndLeavesAnotherRecipientsLetterUntouched)
{
    constexpr int SENT_AT = 1'650'000'000;
    auto body = std::string(HEADER_PAYLOAD, 'x');
    body += "end\n\r";
    const std::string forward = expected_letter(body, SENT_AT);
    std::string other = expected_letter("another letter", SENT_AT);
    other.replace(24, 5, "pippa");
    std::string bytes = forward.substr(BLOCK_BYTES);
    bytes += other;
    const std::string forward_header = forward.substr(0, BLOCK_BYTES);
    bytes += forward_header;
    put_word(bytes, 204, 0);
    ASSERT_NO_FATAL_FAILURE(write_mail_file(bytes));
    const std::string messages = scan_log(1);
    EXPECT_NE(messages.find("Mail file read -- 2 messages."), std::string::npos);
    EXPECT_EQ(file_end_pos, 300);
    EXPECT_TRUE(has_mail("PIPPA"));
    ASSERT_NO_FATAL_FAILURE(expect_delivery(body, SENT_AT, EVIL_ALIGNMENT));
    EXPECT_FALSE(has_mail("sam"));
    EXPECT_TRUE(has_mail("Pippa"));
    put_word(bytes, 0, -3);
    put_word(bytes, 200, -3);
    ASSERT_EQ(mail_bytes(), bytes);
    forget_mail_state();
    const std::string restarted = scan_log(1);
    EXPECT_NE(restarted.find("Mail file read -- 1 messages."), std::string::npos);
    EXPECT_FALSE(has_mail("sam"));
    EXPECT_TRUE(has_mail("pippa"));
    ASSERT_NE(free_list, nullptr);
    EXPECT_EQ(free_list->position, 200);
    ASSERT_NE(free_list->next, nullptr);
    EXPECT_EQ(free_list->next->position, 0);
    EXPECT_EQ(free_list->next->next, nullptr);
}

// The importer skips the same block, so this pins the behaviour it copies.
TEST_F(LegacyMail, IgnoresAnUnknownTagAtBootAndNeverReusesItsBlock)
{
    constexpr int SENT_AT = 1'650'000'000;
    // A deleted then last marker written big-endian. Read here, its tag is no known marker.
    std::string bytes(BLOCK_BYTES, '?');
    bytes.replace(0, 8, "\xff\xff\xff\xfd\xff\xff\xff\xfe", 8);
    const std::string relic = bytes;
    const std::string kept = expected_letter("kept", SENT_AT);
    bytes += kept;
    ASSERT_NO_FATAL_FAILURE(write_mail_file(bytes));
    const std::string messages = scan_log(1);
    EXPECT_NE(messages.find("Mail file read -- 1 messages."), std::string::npos);
    EXPECT_EQ(free_list, nullptr);
    EXPECT_EQ(file_end_pos, 200);
    ASSERT_NO_FATAL_FAILURE(expect_delivery("kept", SENT_AT, GOOD_ALIGNMENT));
    ASSERT_NE(free_list, nullptr);
    EXPECT_EQ(free_list->position, 100);
    EXPECT_EQ(free_list->next, nullptr);
    forget_mail_state();
    const std::string restarted = scan_log(1);
    EXPECT_NE(restarted.find("Mail file read -- 0 messages."), std::string::npos);
    ASSERT_NE(free_list, nullptr);
    EXPECT_EQ(free_list->position, 100);
    EXPECT_EQ(free_list->next, nullptr);
    const std::string rewritten = mail_bytes();
    const std::string first_block = rewritten.substr(0, BLOCK_BYTES);
    EXPECT_EQ(first_block, relic);
}

TEST_F(LegacyMail, ReuseChangesRestartOrder)
{
    ASSERT_NO_FATAL_FAILURE(write_mail_file({ }));
    char recipient[] = "Sam";
    char first[] = "first";
    char second[] = "second";
    char third[] = "third";
    store_mail(recipient, "Glorfindel", first);
    store_mail(recipient, "Glorfindel", second);
    char* const delivered = read_delete("sam", "Sam", GOOD_ALIGNMENT);
    const std::unique_ptr<char, decltype(&std::free)> consumed(delivered, &std::free);
    ASSERT_NE(consumed, nullptr);
    const std::string_view consumed_text = consumed.get();
    EXPECT_NE(consumed_text.find("first"), std::string_view::npos);
    store_mail(recipient, "Glorfindel", third);

    // Give both letters the same date so only the offset order distinguishes them on reboot.
    constexpr int SENT_AT = 1'600'000'000;
    std::string snapshot = mail_bytes();
    ASSERT_EQ(snapshot.size(), 2 * BLOCK_BYTES);
    put_word(snapshot, TIMESTAMP_OFFSET, SENT_AT);
    put_word(snapshot, BLOCK_BYTES + TIMESTAMP_OFFSET, SENT_AT);
    const std::string reused_block = expected_letter(third, SENT_AT);
    const std::string original_block = expected_letter(second, SENT_AT);
    const std::string expected = reused_block + original_block;
    ASSERT_EQ(snapshot, expected);
    ASSERT_NO_FATAL_FAILURE(write_mail_file(snapshot));
    ASSERT_NO_FATAL_FAILURE(expect_delivery(second, SENT_AT, GOOD_ALIGNMENT));
    ASSERT_NO_FATAL_FAILURE(expect_delivery(third, SENT_AT, GOOD_ALIGNMENT));
    EXPECT_FALSE(has_mail("sam"));

    forget_mail_state();
    ASSERT_NO_FATAL_FAILURE(write_mail_file(snapshot));
    const std::string restarted = scan_log(1);
    EXPECT_NE(restarted.find("Mail file read -- 2 messages."), std::string::npos);
    ASSERT_NO_FATAL_FAILURE(expect_delivery(third, SENT_AT, GOOD_ALIGNMENT));
    ASSERT_NO_FATAL_FAILURE(expect_delivery(second, SENT_AT, GOOD_ALIGNMENT));

    // A stable sort by time also passes the tie case. The newer letter still comes first.
    forget_mail_state();
    put_word(snapshot, TIMESTAMP_OFFSET, SENT_AT + 60);
    ASSERT_NO_FATAL_FAILURE(write_mail_file(snapshot));
    ASSERT_EQ(scan_file(), 1);
    ASSERT_NO_FATAL_FAILURE(expect_delivery(third, SENT_AT + 60, GOOD_ALIGNMENT));
    ASSERT_NO_FATAL_FAILURE(expect_delivery(second, SENT_AT, GOOD_ALIGNMENT));
    forget_mail_state();
    const std::string empty = scan_log(1);
    EXPECT_NE(empty.find("Mail file read -- 0 messages."), std::string::npos);
    EXPECT_FALSE(has_mail("sam"));
}

TEST_F(LegacyMail, IgnoresAbortsAndReportsEmptyFieldsAndMissingRecipients)
{
    ASSERT_NO_FATAL_FAILURE(write_mail_file({ }));
    char recipient[] = "Sam";
    char empty[] = "";
    char body[] = "message";
    testing::internal::CaptureStderr();
    store_mail(recipient, "Glorfindel", nullptr);
    const std::string aborted = testing::internal::GetCapturedStderr();
    EXPECT_TRUE(aborted.empty());
    testing::internal::CaptureStderr();
    store_mail(empty, "Glorfindel", body);
    store_mail(recipient, "", body);
    store_mail(recipient, "Glorfindel", empty);
    const int waiting = has_mail("");
    char* const unnamed_delivery = read_delete("", "Sam", GOOD_ALIGNMENT);
    const std::unique_ptr<char, decltype(&std::free)> invalid(unnamed_delivery, &std::free);
    char* const absent_delivery = read_delete("sam", "Sam", GOOD_ALIGNMENT);
    const std::unique_ptr<char, decltype(&std::free)> absent(absent_delivery, &std::free);
    const std::string messages = testing::internal::GetCapturedStderr();
    constexpr std::string_view EMPTY_FIELD = "SYSERR: Mail system -- non-fatal error #5.";
    std::size_t offset = 0;
    for (int argument = 0; argument < 3; ++argument) {
        const std::size_t found = messages.find(EMPTY_FIELD, offset);
        ASSERT_NE(found, std::string::npos) << "Missing empty-field diagnostic " << argument + 1;
        offset = found + EMPTY_FIELD.size();
    }
    EXPECT_EQ(messages.find(EMPTY_FIELD, offset), std::string::npos);
    EXPECT_NE(messages.find("SYSERR: Mail system -- non fatal error #1."), std::string::npos);
    EXPECT_NE(messages.find("SYSERR: Mail system -- non-fatal error #6."), std::string::npos);
    EXPECT_NE(messages.find("SYSERR: Mail system -- post office spec_proc error?  Error #7."), std::string::npos);
    EXPECT_EQ(waiting, 0);
    EXPECT_EQ(invalid, nullptr);
    EXPECT_EQ(absent, nullptr);
    EXPECT_EQ(no_mail, 0);
    EXPECT_EQ(file_end_pos, 0);
    EXPECT_EQ(mail_index, nullptr);
    EXPECT_EQ(free_list, nullptr);
    const std::string unchanged_file = mail_bytes();
    EXPECT_TRUE(unchanged_file.empty());
}

TEST_F(LegacyMail, ScanLogsTheseLinesInThisOrder)
{
    const std::vector<std::string> missing = logged_messages(scan_log(1));
    EXPECT_EQ(missing, std::vector<std::string>({ "Mail file non-existant... creating new file." }));

    std::string bytes = expected_letter("active", 123456);
    ASSERT_NO_FATAL_FAILURE(write_mail_file(bytes));
    const std::vector<std::string> whole = logged_messages(scan_log(1));
    const std::vector<std::string> expected_whole {
        "   100 bytes read.",
        "   Mail file read -- 1 messages.",
    };
    EXPECT_EQ(whole, expected_whole);

    forget_mail_state();
    bytes += "tail";
    ASSERT_NO_FATAL_FAILURE(write_mail_file(bytes));
    const std::vector<std::string> damaged = logged_messages(scan_log(0));
    const std::vector<std::string> expected_damaged {
        "   104 bytes read.",
        "SYSERR: Error booting mail system -- Mail file corrupt!",
        "SYSERR: Mail disabled!",
    };
    EXPECT_EQ(damaged, expected_damaged);
}

// Ask for a letter whose first block is damaged, and check that only the log and no_mail tell.
void expect_unreadable_letter()
{
    testing::internal::CaptureStderr();
    char* const delivered = read_delete("sam", "Sam", GOOD_ALIGNMENT);
    const std::string log = testing::internal::GetCapturedStderr();
    const std::unique_ptr<char, decltype(&std::free)> letter(delivered, &std::free);
    EXPECT_EQ(letter, nullptr);
    const std::vector<std::string> expected {
        "SYSERR: Oh dear.",
        "SYSERR: Mail system disabled!  -- Error #9.",
    };
    EXPECT_EQ(logged_messages(log), expected);
    EXPECT_EQ(no_mail, 1);
}

TEST_F(LegacyMail, ALetterWhoseFirstBlockIsNotAHeaderStopsWaitingAndChangesNothingElse)
{
    constexpr int SENT_AT = 1'650'000'000;
    const std::string letter = expected_letter("lost", SENT_AT);
    std::string deleted(BLOCK_BYTES, '\0');
    put_word(deleted, 0, DELETED_BLOCK);
    std::string bytes = letter + deleted;
    ASSERT_NO_FATAL_FAILURE(write_mail_file(bytes));
    ASSERT_EQ(scan_file(), 1);
    ASSERT_TRUE(has_mail("sam"));
    // The block is damaged after the scan has found the letter.
    put_word(bytes, 0, LAST_BLOCK);
    ASSERT_NO_FATAL_FAILURE(write_mail_file(bytes));

    ASSERT_NO_FATAL_FAILURE(expect_unreadable_letter());
    EXPECT_FALSE(has_mail("sam"));
    EXPECT_EQ(mail_index, nullptr);
    EXPECT_EQ(mail_bytes(), bytes);
    EXPECT_EQ(file_end_pos, 200);
    ASSERT_NE(free_list, nullptr);
    EXPECT_EQ(free_list->position, 100) << "The damaged block must not be reused";
    EXPECT_EQ(free_list->next, nullptr);
}

TEST_F(LegacyMail, TheLetterBehindAnUnreadableOneIsStillDelivered)
{
    constexpr int SENT_AT = 1'650'000'000;
    const std::string lost = expected_letter("lost", SENT_AT);
    const std::string kept = expected_letter("kept", SENT_AT);
    std::string bytes = lost + kept;
    ASSERT_NO_FATAL_FAILURE(write_mail_file(bytes));
    ASSERT_EQ(scan_file(), 1);
    put_word(bytes, 0, LAST_BLOCK);
    ASSERT_NO_FATAL_FAILURE(write_mail_file(bytes));

    ASSERT_NO_FATAL_FAILURE(expect_unreadable_letter());
    EXPECT_EQ(mail_bytes(), bytes);
    EXPECT_EQ(free_list, nullptr);
    EXPECT_TRUE(has_mail("sam"));
    ASSERT_NO_FATAL_FAILURE(expect_delivery("kept", SENT_AT, GOOD_ALIGNMENT));
    EXPECT_FALSE(has_mail("sam"));
}

} // namespace
