#include "operational_test_root.h"
#include "rots/staff_codecs/board_codec.h"
#include "rots/staff_codecs/operational_limits.h"
#include "scoped_global.h"
#include "test_cleanup.h"
#include "world_fixture.h"

#include "../boards.h"
#include "../interpre.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>

SPECIAL(gen_board);
void init_boards();
extern board_info_type* board_info[NUM_OF_BOARDS];
extern mail_info_type* mail_board;
extern int news_board_number;
extern char* msg_storage[INDEX_SIZE];
extern int msg_storage_taken[INDEX_SIZE];
extern descriptor_data* descriptor_list;
extern index_data* obj_index;
extern int top_of_objt;
extern int top_of_world;
extern void* create_pointer;

namespace {

using rots_tests::ScopedGlobal;
namespace filesystem = std::filesystem;
namespace codec = rots::staff_codecs;

constexpr int UNREAD_ONLY = 0;
constexpr int SHOW_ALL = 1;
constexpr char BINARY[] = "boards/test.boa";
constexpr char INDEX[] = "boards/test.index";
constexpr char HTML[] = "boards/test.html";
constexpr char FIRST_BODY[] = "<raw>\n\r\xE9\r!\n";
constexpr char SECOND_HEADING[] = "Five & <more>";
// Stands in for an export, so that a later save shows by replacing it.
constexpr char STALE_EXPORT[] = "written before the test's command";

// Build the Jammy file independently of board_msginfo and the host byte order.
std::string word(std::uint32_t value)
{
    std::string bytes;
    for (int shift = 0; shift < 32; shift += 8) {
        bytes.push_back(static_cast<char>((value >> shift) & 0xff));
    }
    return bytes;
}

// A missing string has length zero. An empty string still contributes its terminator.
std::string record(int slot, int number, int level, int timestamp, const char* heading,
    const char* body, std::uint32_t opaque = 0)
{
    std::string title_bytes;
    if (heading) {
        title_bytes = heading;
        title_bytes.push_back('\0');
    }

    std::string body_bytes;
    if (body) {
        body_bytes = body;
        body_bytes.push_back('\0');
    }

    const std::size_t title_length = title_bytes.size();
    const std::size_t body_length = body_bytes.size();
    std::string bytes = word(slot);
    bytes += word(number);
    bytes += word(opaque);
    bytes += word(level);
    bytes += word(timestamp);
    bytes += word(title_length);
    bytes += word(body_length);
    bytes += title_bytes;
    bytes += body_bytes;
    return bytes;
}

std::string first_post(int slot = 0, std::uint32_t opaque = 0)
{
    return record(slot, 2, 17, 123456789, "Two", FIRST_BODY, opaque);
}

std::string second_post(int slot = 1, std::uint32_t opaque = 0)
{
    return record(slot, 5, 31, 987654321, SECOND_HEADING, "", opaque);
}

std::string two_posts()
{
    std::string bytes = word(2);
    bytes += word(8);
    bytes += first_post(417, 0x1234abcd);
    bytes += second_post(86, 0xfedcba98);
    return bytes;
}

void write_file(const std::string& path, std::string_view bytes)
{
    std::ofstream output(path, std::ios::binary);
    output << bytes;
    output.close();
    ASSERT_TRUE(output) << path;
}

std::string read_file(const std::string& path)
{
    std::ifstream input(path, std::ios::binary);
    EXPECT_TRUE(input) << path;
    return { std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>() };
}

// Mask only the opaque pointer at offset 8 of each header before comparing or reporting bytes.
void expect_saved(int counter, std::initializer_list<std::string> posts)
{
    std::string actual = read_file(BINARY);
    const std::size_t count = posts.size();
    std::string expected = word(count);
    expected += word(counter);
    for (const std::string& post : posts) {
        ASSERT_GE(actual.size(), expected.size() + post.size());
        actual.replace(expected.size() + 8, 4, 4, '\0');
        expected += post;
    }
    ASSERT_EQ(actual.size(), expected.size());
    // A shifted header could leave a pointer unmasked. Report only the differing offset.
    const auto mismatch = std::mismatch(actual.begin(), actual.end(), expected.begin());
    ASSERT_TRUE(mismatch.first == actual.end()) << "Board byte " << (mismatch.first - actual.begin());
}

// Check for unexpected exports or deletions as well as the paths we read back.
void expect_files(std::initializer_list<std::string> names)
{
    std::error_code error;
    std::set<std::string> files;
    filesystem::directory_iterator entry("boards", error);
    const filesystem::directory_iterator end;
    while (!error && entry != end) {
        const filesystem::path& path = entry->path();
        const std::string name = path.generic_string();
        files.insert(name);
        entry.increment(error);
    }
    ASSERT_FALSE(error) << error.message();
    EXPECT_EQ(files, std::set<std::string>(names));
}

// init_boards replaces the whole catalog and loses the mail base constructor's allocation.
// Run it in a child with an object index covering every board vnum, including the news board.
void check_catalog()
{
    OperationalTestRoot sandbox;
    ASSERT_TRUE(sandbox.enter());
    index_data objects[32] { };
    for (int index = 0; index < 32; ++index) {
        objects[index].virt = 1104 + index;
    }
    obj_index = objects;
    top_of_objt = 31;
    news_board_number = 1104;
    init_boards();

    // One entry in the order used for persisted player read cursors.
    struct Entry {
        int vnum; // Object number in the world files.
        const char* name; // Case-sensitive board filename stem.
        const char* title; // Title in both public projections.
        int capacity; // Maximum active messages.
    };
    constexpr Entry CATALOG[] = {
        { 1112, "boa12", "Mobile board", 100 },
        { 1111, "boa11", "Object board", 100 },
        { 1110, "objects", "Zone assignment Board", 100 },
        { 1109, "zones", "Whitie mortal Board", 100 },
        { 1108, "mob", "Zone planning Board", 100 },
        { 1107, "shaping", "Creepy Bug Board", 100 },
        { 1106, "immort", "Immortal Board", 500 },
        { 1105, "dim", "Dim's Board", 100 },
        { 1104, "general", "News Board", 500 },
        { 1119, "boa13", "Uruk Board", 100 },
        { 1118, "boa14", "Flame Board", 100 },
        { 1117, "boa15", "New World board", 100 },
        { 1116, "boa16", "East board", 100 },
        { 1114, "boa17", "Bright ideas Board", 100 },
        { 1113, "boa18", "Prami Help Board", 100 },
        { 1127, "lightic", "Light Races IC Board", 100 },
        { 1128, "darkic", "Evil Races IC Board", 100 },
        { 1129, "seether", "Seether's Board", 100 },
        { 1130, "orcboard", "Orcish bulletin board", 100 },
        { 1131, "cheaters", "Cheater board", 100 },
        { 1132, "magiboard", "Magus bulletin board", 100 },
        { 1133, "magiic", "Magus IC bulletin board", 100 },
        { 1134, "coders", "Loman/Fingolfin Code Board", 100 },
        { 1135, "Alkar", "Alkar's board", 100 },
    };
    ASSERT_EQ(std::size(CATALOG), std::size(board_info));
    for (std::size_t index = 0; index < std::size(CATALOG); ++index) {
        SCOPED_TRACE(index);
        ASSERT_NE(board_info[index], nullptr);
        const board_info_type& board = *board_info[index];
        EXPECT_EQ(board.lnum, index);
        EXPECT_EQ(board.vnum, CATALOG[index].vnum);
        EXPECT_STREQ(board.short_name, CATALOG[index].name);
        EXPECT_STREQ(board.title, CATALOG[index].title);
        EXPECT_EQ(board.max_of_msgs, CATALOG[index].capacity);
    }

    // The importer's own catalogue must name the same boards in the same order.
    const std::array<codec::BoardDefinition, 24>& importer_catalog = codec::board_catalog();
    ASSERT_EQ(importer_catalog.size(), std::size(board_info));
    for (std::size_t index = 0; index < importer_catalog.size(); ++index) {
        SCOPED_TRACE(index);
        const board_info_type& board = *board_info[index];
        const codec::BoardDefinition& definition = importer_catalog[index];
        EXPECT_EQ(definition.vnum, board.vnum);
        EXPECT_EQ(definition.short_name, board.short_name);
        EXPECT_EQ(definition.title, board.title);
        EXPECT_EQ(definition.capacity, static_cast<std::size_t>(board.max_of_msgs));
    }
    EXPECT_EQ(news_board_number, 8);
    ASSERT_NE(mail_board, nullptr);
    EXPECT_STREQ(mail_board->filename, "boards/mail.boa");
    expect_files({ });
}

// One board, one connected writer and a private pool for every post created during the test.
class LegacyBoard : public testing::Test {
protected:
    void SetUp() override
    {
        testing::Test::SetUp();
        std::swap(msg_storage, saved_bodies);
        std::swap(msg_storage_taken, saved_reservations);
        ASSERT_EQ(sizeof(board_msginfo), 28u);
        clear_char(&writer, MOB_VOID);
        writer.player.name = writer_name;
        writer.player.level = LEVEL_IMPL;
        writer.in_room = 0;
        writer.desc = &descriptor;
        GET_POS(&writer) = POSITION_STANDING;
        descriptor.character = &writer;
        descriptor.connected = CON_PLYNG;
        descriptor.output = descriptor.small_outbuf;
        descriptor.bufspace = SMALL_BUFSIZE - 1;
        room.contents = &object;
        object.item_number = 0;
        room.people = &writer;
    }

    void TearDown() override
    {
        unload();
        std::swap(msg_storage, saved_bodies);
        std::swap(msg_storage_taken, saved_reservations);
        release_test_descriptor(&descriptor);
        release_cleared_character(&writer);
        testing::Test::TearDown();
    }

    // Free only live headings. Compaction can leave a second copy of a pointer past the end.
    void unload()
    {
        descriptor.str = nullptr;
        if (board) {
            for (int index = 0; index < board->num_of_msgs; ++index) {
                RELEASE(board->msg_index[index].heading);
            }
            RELEASE(board->msg_index);
            board.reset();
        }

        for (int slot = 0; slot < INDEX_SIZE; ++slot) {
            RELEASE(msg_storage[slot]);
            msg_storage_taken[slot] = 0;
        }
        board_info[0] = nullptr;
    }

    // Reconstruct the board from disk with the same cursor index and a known initial dirty flag.
    void load(int capacity = 100)
    {
        load_named("test", "Test Board", capacity);
    }

    // Do the same for a board with the given file stem and title.
    void load_named(const char* short_name, const char* title, int capacity)
    {
        unload();
        board_info_type::num_of_boards = 0;
        board.emplace(0, 0, 0, 0, capacity, short_name, title);
        board->rnum = 0;
        board->tmp_allflag = 0;
        board->is_changed = 0;
        board_info[0] = &*board;
    }

    int dispatch(int command, std::string argument, int subcommand = 0)
    {
        waiting_type request { };
        request.cmd = command;
        request.subcmd = subcommand;
        return gen_board(nullptr, &writer, command, argument.data(), SPECIAL_COMMAND, &request);
    }

    OperationalTestRoot sandbox; // Owns the temporary working directory and relative board files.
    std::optional<board_info_type> board; // Current loaded board, rebuilt on reload.
    char writer_name[16] = "Scribe"; // Storage borrowed by the character.
    char_data writer { }; // Author and reader of posts on the test board.
    descriptor_data descriptor { }; // Holds the editor and captures player messages.
    room_data room { }; // Private room searched by find_board.
    obj_data object { }; // Board object on the room floor.
    char* saved_bodies[INDEX_SIZE] { }; // Previous body pointers, restored after this test.
    int saved_reservations[INDEX_SIZE] { }; // Corresponding slot ownership bits.
    ScopedGlobal<room_data*> rooms { room_data::BASE_WORLD, &room }; // Route world[0] to the test room.
    ScopedGlobal<int> length { room_data::BASE_LENGTH, 1 }; // Keep room lookup in bounds.
    ScopedGlobal<int> last_room { top_of_world, 0 }; // Only room zero exists in this world.
    ScopedGlobal<descriptor_data*> editors { descriptor_list, &descriptor }; // Isolate editor lookup.
    ScopedGlobal<board_info_type*> registered { board_info[0], nullptr }; // First match in find_board.
    ScopedGlobal<byte> board_count { board_info_type::num_of_boards, 0 }; // Keep cursor zero in range.
    ScopedGlobal<int> release { global_release_flag, 1 }; // Enable legacy allocation cleanup.
    ScopedGlobal<void*> allocation { create_pointer, nullptr }; // Restore the allocator scratch pointer.
};

TEST_F(LegacyBoard, RegistersAllBoardNamesTitlesAndCapacitiesInCursorOrder)
{
    rots_tests::expect_world_fixture(check_catalog);
}

TEST_F(LegacyBoard, RefusesAnotherPostAtEachCapacityWithoutStartingAnEditor)
{
    ASSERT_TRUE(sandbox.enter());
    for (int capacity : { 100, 500 }) {
        SCOPED_TRACE(capacity);
        std::string bytes = word(capacity);
        bytes += word(capacity);
        for (int number = 1; number <= capacity; ++number) {
            bytes += record(number + 700, number, 5, 47, "Title", "Body", 0x77777777);
        }
        ASSERT_NO_FATAL_FAILURE(write_file(BINARY, bytes));
        load(capacity);
        ASSERT_EQ(board->num_of_msgs, capacity);
        const std::size_t start = std::string_view(descriptor.output).size();
        EXPECT_EQ(dispatch(CMD_WRITE, "No room"), 1);
        EXPECT_EQ(std::string_view(descriptor.output).substr(start), "The board is full.\n\r");
        EXPECT_EQ(board->is_changed, 1);
        EXPECT_EQ(board->num_of_msgs, capacity);
        EXPECT_EQ(board->last_message, capacity);
        EXPECT_EQ(descriptor.str, nullptr);
        EXPECT_EQ(msg_storage_taken[capacity], 0);
        EXPECT_TRUE(read_file(BINARY) == bytes);
        expect_files({ BINARY });
    }
}

TEST_F(LegacyBoard, ReassignsSlotsAndPreservesGapsAndAnEmptyStringBody)
{
    ASSERT_TRUE(sandbox.enter());
    const std::string initial = two_posts();
    ASSERT_NO_FATAL_FAILURE(write_file(BINARY, initial));
    load();
    ASSERT_EQ(board->num_of_msgs, 2);
    EXPECT_EQ(board->last_message, 8);
    EXPECT_EQ(board->msg_index[0].slot_num, 0);
    EXPECT_EQ(board->msg_index[1].slot_num, 1);
    EXPECT_EQ(msg_storage_taken[0], 1);
    EXPECT_EQ(msg_storage_taken[1], 1);
    EXPECT_EQ(msg_storage_taken[86], 0);
    EXPECT_EQ(msg_storage_taken[417], 0);
    EXPECT_STREQ(msg_storage[0], FIRST_BODY);
    EXPECT_STREQ(msg_storage[1], "");
    board->save_board();
    const std::string first = first_post();
    const std::string second = second_post();
    expect_saved(8, { first, second });
}

TEST_F(LegacyBoard, KeepsTheCounterAfterRemovingTheNewestPostAndReloading)
{
    ASSERT_TRUE(sandbox.enter());
    const std::string initial = two_posts();
    ASSERT_NO_FATAL_FAILURE(write_file(BINARY, initial));
    load();
    ASSERT_EQ(dispatch(CMD_REMOVE, "5"), 1);
    const std::string retained = first_post();
    // Never pass an unverified save to the legacy loader.
    ASSERT_NO_FATAL_FAILURE(expect_saved(8, { retained }));
    const std::string prior_index = read_file(INDEX);
    const std::string prior_html = read_file(HTML);
    EXPECT_EQ(msg_storage_taken[1], 0);
    load();
    ASSERT_EQ(board->num_of_msgs, 1);
    EXPECT_EQ(board->last_message, 8);
    ASSERT_STREQ(msg_storage[0], FIRST_BODY);
    const std::time_t before = std::time(nullptr);
    ASSERT_EQ(dispatch(CMD_WRITE, "Next"), 1);
    const std::time_t after = std::time(nullptr);
    ASSERT_EQ(board->num_of_msgs, 2);
    EXPECT_EQ(board->last_message, 9);
    const board_msginfo& post = board->msg_index[1];
    EXPECT_EQ(post.msg_num, 9);
    EXPECT_EQ(post.level, LEVEL_IMPL);
    EXPECT_GE(post.post_time, before);
    EXPECT_LE(post.post_time, after);
    ASSERT_NE(post.heading, nullptr);
    ASSERT_GE(std::string_view(post.heading).size(), 10u);
    EXPECT_EQ(std::string_view(post.heading).substr(10), " (Scribe)     :: Next");
    ASSERT_EQ(descriptor.str, &msg_storage[1]);
    ASSERT_STREQ(msg_storage[1], "\n\r");
    EXPECT_EQ(board->is_changed, 1);
    expect_saved(8, { retained });
    EXPECT_EQ(read_file(INDEX), prior_index);
    EXPECT_EQ(read_file(HTML), prior_html);
    char line[] = "Body";
    char finish[] = "%e";
    string_add(&descriptor, line);
    string_add(&descriptor, finish);
    EXPECT_EQ(descriptor.str, nullptr);
    ASSERT_STREQ(msg_storage[0], FIRST_BODY);
    ASSERT_STREQ(msg_storage[1], "\n\rBody\n\r");
    EXPECT_EQ(board->is_changed, 1);
    expect_saved(8, { retained });
    EXPECT_EQ(read_file(INDEX), prior_index);
    EXPECT_EQ(read_file(HTML), prior_html);
    ASSERT_EQ(dispatch(CMD_LOOK, "board"), 1);
    EXPECT_EQ(board->is_changed, 0);
    const std::string published = record(1, 9, LEVEL_IMPL, post.post_time, post.heading, "\n\rBody\n\r");
    expect_saved(9, { retained, published });
    EXPECT_NE(read_file(INDEX).find("test.html#Message9"), std::string::npos);
    EXPECT_NE(read_file(HTML).find("<br>Body<br>"), std::string::npos);
}

TEST_F(LegacyBoard, RemovingTheFirstPostCurrentlyLeavesItsTimestampOnTheSurvivor)
{
    ASSERT_TRUE(sandbox.enter());
    const std::string initial = two_posts();
    ASSERT_NO_FATAL_FAILURE(write_file(BINARY, initial));
    load();
    ASSERT_EQ(dispatch(CMD_REMOVE, "2"), 1);
    ASSERT_EQ(board->num_of_msgs, 1);
    EXPECT_EQ(msg_storage_taken[0], 0);
    EXPECT_EQ(msg_storage_taken[1], 1);
    const std::string survivor = record(1, 5, 31, 123456789, SECOND_HEADING, "");
    expect_saved(8, { survivor });
}

TEST_F(LegacyBoard, ExportsRawHeadingsAndAnchorsWithTheOriginalLineEndings)
{
    ASSERT_TRUE(sandbox.enter());
    const std::string initial = two_posts();
    ASSERT_NO_FATAL_FAILURE(write_file(BINARY, initial));
    load();
    expect_files({ BINARY });
    board->save_board();
    expect_files({ BINARY, INDEX, HTML });
    EXPECT_EQ(read_file(INDEX), "<HTML>\n\r<BODY>\n\r<head>\n\r<title>Test Board</title></head><br>\n\r"
                                "<A HREF=\"test.html#Message2\">Message   2, Two</a><br>\n\r"
                                "<A HREF=\"test.html#Message5\">Message   5, Five & <more></a><br>\n\r");
    EXPECT_EQ(read_file(HTML), "<HTML>\n\r<BODY>\n\r<head>\n\r<title>Test Board</title></head><br>\n\r"
                               "<dt>Test Board</dt><br><hr><br>"
                               "<b><u><A NAME=\"Message2\">Message   2, Two</A></u></b><BR>"
                               "<raw><br>\xE9!<br><br><br>"
                               "<b><u><A NAME=\"Message5\">Message   5, Five & <more></A></u></b><BR><br><br>");
}

TEST_F(LegacyBoard, BodyExportSkipsEmbeddedNulsAndContinuesToTheSpecifiedLength)
{
    ASSERT_TRUE(sandbox.enter());
    constexpr char BODY[] = "one\0two\r\n\xFF";
    std::FILE* stream = std::fopen(HTML, "wb");
    ASSERT_NE(stream, nullptr);
    write_board_message_html(stream, BODY, sizeof(BODY));
    ASSERT_EQ(std::fclose(stream), 0);
    EXPECT_EQ(read_file(HTML), "onetwo<br>\xFF");
}

TEST_F(LegacyBoard, UsesNoTitleInBothProjectionsWhenTheHeadingIsMissing)
{
    ASSERT_TRUE(sandbox.enter());
    std::string initial = word(1);
    initial += word(8);
    initial += second_post();
    ASSERT_NO_FATAL_FAILURE(write_file(BINARY, initial));
    load();
    ASSERT_EQ(board->num_of_msgs, 1);
    char* heading = std::exchange(board->msg_index[0].heading, nullptr);
    board->save_board();
    board->msg_index[0].heading = heading;
    const std::string untitled = record(0, 5, 31, 987654321, nullptr, "");
    expect_saved(8, { untitled });
    EXPECT_EQ(read_file(INDEX), "<HTML>\n\r<BODY>\n\r<head>\n\r<title>Test Board</title></head><br>\n\r"
                                "<A HREF=\"test.html#Message5\">Message   5, No title</a><br>\n\r");
    EXPECT_EQ(read_file(HTML), "<HTML>\n\r<BODY>\n\r<head>\n\r<title>Test Board</title></head><br>\n\r"
                               "<dt>Test Board</dt><br><hr><br>"
                               "<b><u><A NAME=\"Message5\">Message   5, No title</A></u></b><BR><br><br>");
}

TEST_F(LegacyBoard, RemovingTheLastPostUnlinksOnlyTheBinaryAndAnEmptyListingKeepsDirty)
{
    ASSERT_TRUE(sandbox.enter());
    std::string initial = word(1);
    initial += word(8);
    initial += first_post();
    ASSERT_NO_FATAL_FAILURE(write_file(BINARY, initial));
    load();
    board->save_board();
    const std::string index = read_file(INDEX);
    const std::string html = read_file(HTML);
    board->is_changed = 1;
    ASSERT_EQ(dispatch(CMD_REMOVE, "2"), 1);
    ASSERT_EQ(board->num_of_msgs, 0);
    EXPECT_EQ(board->is_changed, 1);
    expect_files({ INDEX, HTML });
    EXPECT_EQ(read_file(INDEX), index);
    EXPECT_EQ(read_file(HTML), html);
    ASSERT_EQ(dispatch(CMD_LOOK, "board"), 1);
    EXPECT_EQ(board->is_changed, 1);
    EXPECT_NE(std::string(descriptor.output).find("The board is empty."), std::string::npos);
}

TEST_F(LegacyBoard, OnlyAVisibleListingUpdatesDirtyFromTheActiveEditors)
{
    ASSERT_TRUE(sandbox.enter());
    const std::string initial = two_posts();
    ASSERT_NO_FATAL_FAILURE(write_file(BINARY, initial));
    load();
    char argument[] = "board";
    descriptor.str = &msg_storage[1];
    ASSERT_EQ(board->show_board(&writer, argument, UNREAD_ONLY), 1);
    EXPECT_EQ(board->is_changed, 1);
    descriptor.str = nullptr;
    writer.specials.board_point[0] = 5;
    ASSERT_EQ(board->show_board(&writer, argument, UNREAD_ONLY), 1);
    EXPECT_EQ(board->is_changed, 1);
    EXPECT_NE(std::string(descriptor.output).find("There is no unread messages."), std::string::npos);
    ASSERT_EQ(board->show_board(&writer, argument, SHOW_ALL), 1);
    EXPECT_EQ(board->is_changed, 0);
    EXPECT_TRUE(read_file(BINARY) == initial);
    expect_files({ BINARY });
}

TEST_F(LegacyBoard, DirtyExamineSavesAnAbandonedDraftWithZeroBodyLength)
{
    ASSERT_TRUE(sandbox.enter());
    const std::string initial = two_posts();
    ASSERT_NO_FATAL_FAILURE(write_file(BINARY, initial));
    load();
    // Keep the slot reserved. Do not reload or flush this null body. The synthetic character
    // in flush_board leaves the NPC flag used by remove_msg uninitialized.
    RELEASE(msg_storage[1]);
    board->is_changed = 1;
    ASSERT_EQ(dispatch(CMD_EXAMINE, "board"), 1);
    ASSERT_EQ(board->num_of_msgs, 2);
    EXPECT_EQ(board->is_changed, 0);
    const std::string first = first_post();
    const std::string draft = record(1, 5, 31, 987654321, SECOND_HEADING, nullptr);
    expect_saved(8, { first, draft });
    EXPECT_EQ(msg_storage_taken[1], 1);
}

TEST_F(LegacyBoard, DirtyLookKeepsACompletedEmptyBodyAndPublishesItsTerminator)
{
    ASSERT_TRUE(sandbox.enter());
    const std::string initial = two_posts();
    ASSERT_NO_FATAL_FAILURE(write_file(BINARY, initial));
    load();
    ASSERT_EQ(board->num_of_msgs, 2);
    ASSERT_STREQ(msg_storage[0], FIRST_BODY);
    ASSERT_STREQ(msg_storage[1], "");
    board->is_changed = 1;
    ASSERT_EQ(dispatch(CMD_LOOK, "board"), 1);
    EXPECT_EQ(board->num_of_msgs, 2);
    EXPECT_EQ(board->is_changed, 0);
    EXPECT_EQ(msg_storage_taken[1], 1);
    const std::string first = first_post();
    const std::string second = second_post();
    expect_saved(8, { first, second });
    expect_files({ BINARY, INDEX, HTML });
}

TEST_F(LegacyBoard, RefusingRemovalStillPublishesTheBoardWithoutClearingDirty)
{
    ASSERT_TRUE(sandbox.enter());
    const std::string initial = two_posts();
    ASSERT_NO_FATAL_FAILURE(write_file(BINARY, initial));
    load();
    writer.player.level = 1;
    board->is_changed = 1;
    EXPECT_EQ(dispatch(CMD_REMOVE, "5"), 1);
    EXPECT_NE(std::string(descriptor.output).find("You cannot remove that message."), std::string::npos);
    EXPECT_EQ(board->num_of_msgs, 2);
    EXPECT_EQ(board->is_changed, 1);
    const std::string first = first_post();
    const std::string second = second_post();
    expect_saved(8, { first, second });
    EXPECT_FALSE(read_file(INDEX).empty());
    EXPECT_FALSE(read_file(HTML).empty());
}

TEST_F(LegacyBoard, MissingInputAndFailedBinaryOpenLeaveBothCompanionsAlone)
{
    ASSERT_TRUE(sandbox.enter());
    ASSERT_NO_FATAL_FAILURE(write_file(INDEX, "prior index"));
    ASSERT_NO_FATAL_FAILURE(write_file(HTML, "prior html"));
    testing::internal::CaptureStderr();
    load();
    const std::string missing = testing::internal::GetCapturedStderr();
    EXPECT_NE(missing.find("Error reading board"), std::string::npos);
    EXPECT_EQ(board->num_of_msgs, 0);
    expect_files({ INDEX, HTML });
    EXPECT_EQ(read_file(INDEX), "prior index");
    EXPECT_EQ(read_file(HTML), "prior html");

    const std::string initial = two_posts();
    ASSERT_NO_FATAL_FAILURE(write_file(BINARY, initial));
    load();
    std::error_code error;
    ASSERT_TRUE(filesystem::remove(BINARY, error)) << error.message();
    ASSERT_TRUE(filesystem::create_directory(BINARY, error)) << error.message();
    testing::internal::CaptureStderr();
    board->save_board();
    const std::string failed = testing::internal::GetCapturedStderr();
    EXPECT_NE(failed.find("Error writing board"), std::string::npos);
    EXPECT_TRUE(filesystem::is_directory(BINARY, error));
    EXPECT_EQ(read_file(INDEX), "prior index");
    EXPECT_EQ(read_file(HTML), "prior html");
}

TEST_F(LegacyBoard, SavesPostsAndExportsTheImporterReproducesForEveryBoard)
{
    ASSERT_TRUE(sandbox.enter());
    std::string initial = word(3);
    initial += word(1200);
    initial += first_post();
    initial += second_post();
    initial += record(2, 1100, 40, 1, "Draft", "Not saved yet");
    for (const codec::BoardDefinition& definition : codec::board_catalog()) {
        const std::string short_name(definition.short_name);
        const std::string title(definition.title);
        SCOPED_TRACE(short_name);
        const std::string stem = "boards/" + short_name;
        ASSERT_NO_FATAL_FAILURE(write_file(stem + ".boa", initial));
        load_named(short_name.c_str(), title.c_str(), static_cast<int>(definition.capacity));
        ASSERT_EQ(board->num_of_msgs, 3);
        // A post still being written has no body yet.
        RELEASE(msg_storage[2]);
        board->save_board();

        const std::string saved = read_file(stem + ".boa");
        codec::DecodeIssues issues;
        const codec::Result<codec::BoardRecord> decoded = codec::decode_legacy_board(saved, definition.capacity, &issues);
        ASSERT_TRUE(decoded);
        ASSERT_EQ(issues.drafts.size(), 1u);
        EXPECT_EQ(issues.drafts.front().post, 3u);
        const codec::BoardRecord& posts = *decoded.value();
        EXPECT_EQ(posts.last_message, board->last_message);
        ASSERT_EQ(posts.entries.size(), 3u);
        for (std::size_t index = 0; index < posts.entries.size(); ++index) {
            SCOPED_TRACE(index);
            const rots::persistence_dto::BoardPost& post = posts.entries[index];
            const board_msginfo& expected = board->msg_index[index];
            EXPECT_EQ(post.message_number, expected.msg_num);
            EXPECT_EQ(post.level, expected.level);
            EXPECT_EQ(post.posted_at, expected.post_time);
            EXPECT_EQ(post.heading, expected.heading);
            const char* const body = msg_storage[expected.slot_num];
            const std::string expected_body = body ? body : "";
            EXPECT_EQ(post.body, expected_body);
        }

        const codec::Result<codec::BoardExports> rendered = codec::render_board(definition, posts, codec::MAX_JSON_BYTES);
        ASSERT_TRUE(rendered);
        EXPECT_EQ(rendered.value()->index, read_file(stem + ".index"));
        EXPECT_EQ(rendered.value()->html, read_file(stem + ".html"));
    }
}

TEST_F(LegacyBoard, FailedHtmlOpenLeavesATruncatedIndexAndTheNewBinary)
{
    ASSERT_TRUE(sandbox.enter());
    const std::string initial = two_posts();
    ASSERT_NO_FATAL_FAILURE(write_file(BINARY, initial));
    ASSERT_NO_FATAL_FAILURE(write_file(INDEX, "prior index"));
    load();
    std::error_code error;
    ASSERT_TRUE(filesystem::create_directory(HTML, error)) << error.message();
    board->save_board();
    EXPECT_TRUE(filesystem::is_directory(HTML, error));
    EXPECT_EQ(read_file(INDEX), "");
    const std::string first = first_post();
    const std::string second = second_post();
    expect_saved(8, { first, second });
}

TEST_F(LegacyBoard, LookingAtAnythingInTheRoomSavesAChangedBoardAndOnlyAChangedOne)
{
    ASSERT_TRUE(sandbox.enter());
    const std::string initial = two_posts();
    ASSERT_NO_FATAL_FAILURE(write_file(BINARY, initial));
    load();
    for (int command : { CMD_LOOK, CMD_EXAMINE }) {
        SCOPED_TRACE(command);
        ASSERT_NO_FATAL_FAILURE(write_file(INDEX, STALE_EXPORT));
        board->is_changed = 0;
        EXPECT_EQ(dispatch(command, "helmet"), 0) << "The command still belongs to the helmet";
        EXPECT_EQ(read_file(INDEX), STALE_EXPORT);

        board->is_changed = 1;
        EXPECT_EQ(dispatch(command, "helmet"), 0);
        EXPECT_NE(read_file(INDEX), STALE_EXPORT) << "The changed board was not saved";
        EXPECT_EQ(board->is_changed, 1) << "Only a listing of posts marks the board as saved";
    }
    const std::string first = first_post();
    const std::string second = second_post();
    expect_saved(8, { first, second });
}

TEST_F(LegacyBoard, RemovingAnythingInTheRoomSavesTheBoard)
{
    ASSERT_TRUE(sandbox.enter());
    const std::string initial = two_posts();
    ASSERT_NO_FATAL_FAILURE(write_file(BINARY, initial));
    ASSERT_NO_FATAL_FAILURE(write_file(INDEX, STALE_EXPORT));
    load();
    EXPECT_EQ(dispatch(CMD_REMOVE, "helmet"), 0) << "The command still belongs to the helmet";
    EXPECT_EQ(board->num_of_msgs, 2);
    EXPECT_NE(read_file(INDEX), STALE_EXPORT);
    const std::string first = first_post();
    const std::string second = second_post();
    expect_saved(8, { first, second });
}

TEST_F(LegacyBoard, ReadingNeverSavesAndOnlyNextMovesTheReadersPlace)
{
    ASSERT_TRUE(sandbox.enter());
    const std::string initial = two_posts();
    ASSERT_NO_FATAL_FAILURE(write_file(BINARY, initial));
    load();
    board->is_changed = 1;
    EXPECT_EQ(dispatch(CMD_READ, "5"), 1);
    EXPECT_EQ(writer.specials.board_point[0], 0);
    EXPECT_EQ(dispatch(CMD_NEXT, ""), 1);
    EXPECT_EQ(writer.specials.board_point[0], 2) << "The place is the post's number, not its position";
    EXPECT_EQ(dispatch(CMD_READ, "next"), 1);
    EXPECT_EQ(writer.specials.board_point[0], 5);
    EXPECT_EQ(dispatch(CMD_NEXT, ""), -1);
    EXPECT_EQ(writer.specials.board_point[0], 5);
    EXPECT_EQ(board->is_changed, 1);
    EXPECT_TRUE(read_file(BINARY) == initial);
    expect_files({ BINARY });
}

TEST_F(LegacyBoard, NewsSavesAChangedNewsBoardWithoutABoardInTheRoom)
{
    ASSERT_TRUE(sandbox.enter());
    const std::string initial = two_posts();
    ASSERT_NO_FATAL_FAILURE(write_file(BINARY, initial));
    load();
    room.contents = nullptr;
    const ScopedGlobal<int> news_number { news_board_number, 0 };
    for (const char* argument : { "", "all" }) {
        SCOPED_TRACE(argument);
        ASSERT_NO_FATAL_FAILURE(write_file(INDEX, STALE_EXPORT));
        board->is_changed = 1;
        EXPECT_EQ(dispatch(0, argument, SCMD_NEWS), 1);
        EXPECT_NE(read_file(INDEX), STALE_EXPORT);
        EXPECT_EQ(board->is_changed, 0);
    }
    ASSERT_NO_FATAL_FAILURE(write_file(INDEX, STALE_EXPORT));
    board->is_changed = 1;
    EXPECT_EQ(dispatch(0, "5", SCMD_NEWS), 1);
    EXPECT_EQ(read_file(INDEX), STALE_EXPORT) << "Reading one item saves nothing";
    const std::string first = first_post();
    const std::string second = second_post();
    expect_saved(8, { first, second });
}

TEST_F(LegacyBoard, AnEmptiedBoardNumbersFromOneAgainAfterALoad)
{
    ASSERT_TRUE(sandbox.enter());
    const std::string initial = two_posts();
    ASSERT_NO_FATAL_FAILURE(write_file(BINARY, initial));
    load();
    ASSERT_EQ(dispatch(CMD_REMOVE, "2"), 1);
    ASSERT_EQ(dispatch(CMD_REMOVE, "5"), 1);
    ASSERT_EQ(board->num_of_msgs, 0);
    EXPECT_EQ(board->last_message, 8);
    load();
    EXPECT_EQ(board->last_message, 0) << "The counter was only in the deleted file";
    ASSERT_EQ(dispatch(CMD_WRITE, "First again"), 1);
    EXPECT_EQ(board->msg_index[0].msg_num, 1);
}

TEST_F(LegacyBoard, ADamagedFileIsDeletedAndTheBoardStartsEmptyWithItsCounter)
{
    ASSERT_TRUE(sandbox.enter());
    const std::string no_posts = word(0) + word(8);
    const std::string too_many_posts = word(101) + word(8);
    // The second post claims a heading of length zero, after a first post that loads.
    const std::string no_heading = word(2) + word(8) + first_post() + record(1, 5, 31, 987654321, nullptr, "Body");
    for (const std::string& damaged : { no_posts, too_many_posts, no_heading }) {
        SCOPED_TRACE(damaged.size());
        ASSERT_NO_FATAL_FAILURE(write_file(BINARY, damaged));
        ASSERT_NO_FATAL_FAILURE(write_file(INDEX, "prior index"));
        ASSERT_NO_FATAL_FAILURE(write_file(HTML, "prior html"));
        load();
        EXPECT_EQ(board->num_of_msgs, 0);
        EXPECT_EQ(board->last_message, 8) << "The counter read from the damaged file is kept";
        expect_files({ INDEX, HTML });
        EXPECT_EQ(read_file(INDEX), "prior index");
        EXPECT_EQ(read_file(HTML), "prior html");
    }
}

TEST_F(LegacyBoard, ADamagedFileFreesTextsOfAnotherBoardAndForgetsEverySlot)
{
    ASSERT_TRUE(sandbox.enter());
    const std::string initial = two_posts();
    ASSERT_NO_FATAL_FAILURE(write_file(BINARY, initial));
    load();
    ASSERT_STREQ(msg_storage[0], FIRST_BODY);
    // Its first post loads into slot 2. The second names slot 1 and has a heading of length zero.
    // The entries never read name slot 0. All three slots are freed, whoever holds them.
    const std::string damaged = word(2) + word(8) + first_post() + record(1, 5, 31, 987654321, nullptr, "Body");
    ASSERT_NO_FATAL_FAILURE(write_file("boards/damaged.boa", damaged));

    testing::internal::CaptureStdout();
    testing::internal::CaptureStderr();
    board_info_type other(0, 0, 0, 0, 100, "damaged", "Damaged Board");
    const std::string logged = testing::internal::GetCapturedStderr();
    EXPECT_EQ(testing::internal::GetCapturedStdout(), "Trying to remove message #0.\n");

    EXPECT_NE(logged.find("SYSERR: Board file corrupt!(load)  Resetting.\n"), std::string::npos) << logged;
    for (int slot = 0; slot <= 2; ++slot) {
        EXPECT_EQ(msg_storage[slot], nullptr) << slot;
        EXPECT_EQ(msg_storage_taken[slot], 0) << slot;
    }
    EXPECT_EQ(board->num_of_msgs, 2);
    for (int index = 0; index < other.max_of_msgs; ++index) {
        ASSERT_EQ(other.msg_index[index].slot_num, -1) << index;
    }
    expect_files({ BINARY });
    RELEASE(other.msg_index);
}

TEST_F(LegacyBoard, ACountOutOfRangeIsLoggedAsACorruptFile)
{
    ASSERT_TRUE(sandbox.enter());
    ASSERT_NO_FATAL_FAILURE(write_file(BINARY, word(101) + word(8)));

    testing::internal::CaptureStdout();
    testing::internal::CaptureStderr();
    load();
    const std::string logged = testing::internal::GetCapturedStderr();

    EXPECT_EQ(testing::internal::GetCapturedStdout(), "");
    EXPECT_NE(logged.find("SYSERR: Board file corrupt (load).  Resetting.\n"), std::string::npos) << logged;
}

} // namespace
