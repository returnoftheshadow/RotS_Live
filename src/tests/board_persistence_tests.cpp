#include "operational_test_root.h"
#include "rots/staff_codecs/board_codec.h"
#include "scoped_global.h"
#include "test_cleanup.h"
#include "test_storage.h"
#include "world_fixture.h"

#include "../boards.h"
#include "../interpre.h"

#include <gtest/gtest.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <ostream>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

SPECIAL(gen_board);
void init_boards();
extern board_info_type* board_info[NUM_OF_BOARDS];
extern mail_info_type* mail_board;
extern int news_board_number;
extern descriptor_data* descriptor_list;
extern index_data* obj_index;
extern int top_of_objt;
extern int top_of_world;
extern void* create_pointer;

namespace {

using rots_tests::ScopedBoardRedirect;
using rots_tests::ScopedGlobal;
using rots_tests::services_with_boards;
namespace codec = rots::staff_codecs;

// Stands in for a board's file, so that a write, a reset or a deletion shows.
constexpr char UNTOUCHED[] = "This file is not a board. Only a test reads it.";
constexpr int CAPACITY = 100;
constexpr int LAST_MESSAGE = 8;
constexpr long WRITER_ID = 47;

enum class BoardAction {
    LOAD,
    SAVE
};

// One call the storage received, with what the board held at that moment.
struct BoardCall {
    BoardAction action;
    const board_info_type* board; // Only compared, never followed.
    std::string short_name;
    int post_count;
};

bool operator==(const BoardCall& left, const BoardCall& right)
{
    return left.action == right.action && left.board == right.board
        && left.short_name == right.short_name && left.post_count == right.post_count;
}

// Lets GoogleTest print a call in a failure message.
std::ostream& operator<<(std::ostream& output, const BoardCall& call)
{
    return output << (call.action == BoardAction::LOAD ? "load " : "save ") << call.short_name
                  << " (" << call.post_count << " posts, at " << call.board << ")";
}

using BoardCalls = std::vector<BoardCall>;

BoardCall load_of(const board_info_type& board)
{
    return { BoardAction::LOAD, &board, board.short_name, 0 };
}

BoardCall save_of(const board_info_type& board, int post_count)
{
    return { BoardAction::SAVE, &board, board.short_name, post_count };
}

// Notes each call and does nothing else, so a board is loaded without posts.
class BoardRecorder : public BoardPersistence {
public:
    void load(board_info_type& board) override { note(BoardAction::LOAD, board); }
    void save(board_info_type& board) override { note(BoardAction::SAVE, board); }

    BoardCalls calls; // In the order they came.

private:
    void note(BoardAction action, const board_info_type& board)
    {
        calls.push_back({ action, &board, board.short_name, board.num_of_msgs });
    }
};

// The contents of every file in boards/, by path.
using BoardFiles = std::map<std::string, std::string>;

BoardFiles read_board_files()
{
    BoardFiles files;
    std::error_code error;
    std::filesystem::directory_iterator entry("boards", error);
    const std::filesystem::directory_iterator end;
    while (!error && entry != end) {
        std::ifstream input(entry->path(), std::ios::binary);
        files[entry->path().generic_string()]
            = std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
        entry.increment(error);
    }
    EXPECT_FALSE(error) << error.message();
    return files;
}

// Puts a stand-in at each path the board's own files would have.
void write_untouched_files(const std::string& short_name)
{
    for (const char* extension : { ".boa", ".index", ".html" }) {
        const std::string path = "boards/" + short_name + extension;
        std::ofstream output(path, std::ios::binary);
        output << UNTOUCHED;
        output.close();
        ASSERT_TRUE(output) << path;
    }
}

// Appends a finished post without going through the editor.
void add_post(board_info_type& board, int number, const char* heading, const char* body)
{
    ASSERT_LT(board.num_of_msgs, board.max_of_msgs);
    const int slot = find_slot();
    ASSERT_NE(slot, -1);
    msg_storage[slot] = str_dup(body);
    board_msginfo& post = board.msg_index[board.num_of_msgs];
    post.slot_num = slot;
    post.msg_num = number;
    post.heading = str_dup(heading);
    post.level = LEVEL_IMPL;
    ++board.num_of_msgs;
}

// Gives the scope an empty pool of post texts, then frees its texts and puts the old pool back.
class ScopedEmptyPostPool {
public:
    ScopedEmptyPostPool() { swap_pools(); }

    ~ScopedEmptyPostPool()
    {
        for (char*& text : msg_storage) {
            RELEASE(text);
        }
        swap_pools();
    }

    ScopedEmptyPostPool(const ScopedEmptyPostPool&) = delete;
    ScopedEmptyPostPool& operator=(const ScopedEmptyPostPool&) = delete;

private:
    void swap_pools()
    {
        std::swap(msg_storage, other_texts);
        std::swap(msg_storage_taken, other_reservations);
    }

    char* other_texts[INDEX_SIZE] { }; // The earlier texts while the scope lasts.
    int other_reservations[INDEX_SIZE] { }; // Their reservations.
};

// Builds a board as the server does, and frees its headings and index. The pool owns the texts.
class OwnedBoard {
public:
    explicit OwnedBoard(const char* short_name)
        : board(0, 0, 0, 0, CAPACITY, short_name, "Test Board")
    {
        board.tmp_allflag = 0;
        board.is_changed = 0;
    }

    ~OwnedBoard()
    {
        for (int index = 0; index < board.num_of_msgs; ++index) {
            RELEASE(board.msg_index[index].heading);
        }
        RELEASE(board.msg_index);
    }

    OwnedBoard(const OwnedBoard&) = delete;
    OwnedBoard& operator=(const OwnedBoard&) = delete;

    board_info_type& operator*() { return board; }
    board_info_type* operator->() { return &board; }

private:
    board_info_type board; // The board under test.
};

// A room with one board object in it and one connected character who gives the commands.
class BoardRoom {
public:
    BoardRoom()
    {
        clear_char(&writer, MOB_VOID);
        writer.player.name = writer_name;
        writer.player.level = LEVEL_IMPL;
        writer.specials2.idnum = WRITER_ID;
        writer.in_room = 0;
        writer.desc = &descriptor;
        GET_POS(&writer) = POSITION_STANDING;
        descriptor.character = &writer;
        descriptor.connected = CON_PLYNG;
        descriptor.output = descriptor.small_outbuf;
        descriptor.bufspace = SMALL_BUFSIZE - 1;
        room.contents = &object;
        room.people = &writer;
    }

    BoardRoom(const BoardRoom&) = delete;
    BoardRoom& operator=(const BoardRoom&) = delete;

    // Makes the object in the room the one that shows <board>.
    void show(const board_info_type& board) { object.item_number = board.rnum; }

    // Gives a command to the special procedure that every board object has.
    int dispatch(int command, std::string argument, int subcommand = 0)
    {
        waiting_type request { };
        request.cmd = command;
        request.subcmd = subcommand;
        return gen_board(nullptr, &writer, command, argument.data(), SPECIAL_COMMAND, &request);
    }

    // Everything sent to the character so far.
    std::string output() const { return descriptor.output; }

private:
    char writer_name[16] = "Scribe"; // Borrowed by the character.
    char_data writer { }; // Gives the commands.
    descriptor_data descriptor { }; // Collects what the character is told.
    room_data room { }; // The only room of the world.
    obj_data object { }; // The board on the floor.
    ClearedCharacterRelease release_writer { &writer }; // Frees what clear_char allocated.
    TestDescriptorRelease release_descriptor { &descriptor }; // Gives back its output buffer.
    ScopedGlobal<room_data*> rooms { room_data::BASE_WORLD, &room }; // Makes it world[0].
    ScopedGlobal<int> room_count { room_data::BASE_LENGTH, 1 }; // Keeps room lookups in bounds.
    ScopedGlobal<int> last_room { top_of_world, 0 }; // No room after it.
    ScopedGlobal<descriptor_data*> descriptors { descriptor_list, &descriptor }; // No other editor.
};

// Two boards, each with two posts: one shown in the room, and one that is the news board. A
// recorder is their storage, and stand-ins lie where their files would be.
class BoardStorageCalls : public testing::Test {
protected:
    void SetUp() override
    {
        ASSERT_TRUE(sandbox.enter());
        ASSERT_NO_FATAL_FAILURE(write_untouched_files("room"));
        ASSERT_NO_FATAL_FAILURE(write_untouched_files("news"));
        files_before = read_board_files();
        redirect.emplace(recorder);

        shown_board.emplace("room");
        news_board.emplace("news");
        board_info_type& shown = **shown_board;
        board_info_type& news = **news_board;
        shown.rnum = 0;
        room.show(shown);
        registered_shown = &shown;
        registered_news = &news;
        // A load that reached the stand-in files left their bytes in the counts.
        shown.num_of_msgs = 0;
        news.num_of_msgs = 0;
        for (board_info_type* board : { &shown, &news }) {
            ASSERT_NO_FATAL_FAILURE(add_post(*board, 2, "Two", "First text"));
            ASSERT_NO_FATAL_FAILURE(add_post(*board, 5, "Five", "Second text"));
            board->last_message = LAST_MESSAGE;
        }
        recorder.calls.clear();
    }

    void expect_files_untouched()
    {
        EXPECT_EQ(read_board_files(), files_before)
            << "Board files changed although the storage only records";
    }

    OperationalTestRoot sandbox; // Owns the temporary working directory.
    ScopedGlobal<int> release { global_release_flag, 1 }; // Lets RELEASE free memory.
    ScopedGlobal<void*> allocation { create_pointer, nullptr }; // Restores CREATE's scratch pointer.
    ScopedGlobal<byte> board_count { board_info_type::num_of_boards, 0 }; // Keeps reading places in range.
    ScopedGlobal<board_info_type*> saved_first { board_info[0], nullptr }; // Restores the first entry.
    ScopedGlobal<board_info_type*> saved_second { board_info[1], nullptr }; // Restores the second entry.
    ScopedGlobal<int> news_number { news_board_number, 1 }; // The second entry is the news board.
    board_info_type*& registered_shown = board_info[0]; // What a board object in the room finds.
    board_info_type*& registered_news = board_info[1]; // What the news command finds.
    ScopedEmptyPostPool pool; // Holds the posts' texts.
    BoardRoom room; // Where the commands are given.
    BoardRecorder recorder; // The storage while the redirect lasts.
    std::optional<ScopedBoardRedirect> redirect; // Reset it to use today's files.
    BoardFiles files_before; // The stand-in files as SetUp left them.
    std::optional<OwnedBoard> shown_board; // The board in the room.
    std::optional<OwnedBoard> news_board; // The board that the news command uses.
};

TEST_F(BoardStorageCalls, BuildingABoardLoadsItOnceAndReadsNoFile)
{
    ASSERT_NO_FATAL_FAILURE(write_untouched_files("built"));
    files_before = read_board_files();

    testing::internal::CaptureStdout();
    testing::internal::CaptureStderr();
    OwnedBoard built("built");
    const std::string errors = testing::internal::GetCapturedStderr();
    const std::string printed = testing::internal::GetCapturedStdout();

    EXPECT_EQ(recorder.calls, BoardCalls { load_of(*built) });
    EXPECT_EQ(built->num_of_msgs, 0) << "Only the storage may fill the board";
    EXPECT_EQ(built->last_message, 0) << "Only the storage may set the counter";
    EXPECT_EQ(errors, "");
    EXPECT_EQ(printed, "");
    expect_files_untouched();
}

TEST_F(BoardStorageCalls, ListingSavesAChangedBoardOnceAndAnUnchangedOneNever)
{
    board_info_type& board = **shown_board;
    for (int command : { CMD_LOOK, CMD_EXAMINE }) {
        SCOPED_TRACE(command == CMD_LOOK ? "look" : "examine");
        recorder.calls.clear();
        ASSERT_EQ(room.dispatch(command, "board"), 1);
        EXPECT_EQ(recorder.calls, BoardCalls { }) << "The board had not changed";

        board.is_changed = 1;
        ASSERT_EQ(room.dispatch(command, "board"), 1);
        EXPECT_EQ(recorder.calls, BoardCalls { save_of(board, 2) });

        ASSERT_EQ(room.dispatch(command, "board"), 1);
        EXPECT_EQ(recorder.calls, BoardCalls { save_of(board, 2) }) << "The first listing had saved it";
    }
    expect_files_untouched();
}

TEST_F(BoardStorageCalls, RemoveSavesOnceAfterThePostIsGoneEvenWhenNothingIsLeft)
{
    board_info_type& board = **shown_board;
    ASSERT_EQ(room.dispatch(CMD_REMOVE, "2"), 1);
    EXPECT_EQ(recorder.calls, BoardCalls { save_of(board, 1) });

    recorder.calls.clear();
    ASSERT_EQ(room.dispatch(CMD_REMOVE, "5"), 1);
    EXPECT_EQ(recorder.calls, BoardCalls { save_of(board, 0) })
        << "The storage, not the board, decides what an empty board's record becomes";

    recorder.calls.clear();
    ASSERT_EQ(room.dispatch(CMD_REMOVE, "5"), 1);
    EXPECT_EQ(recorder.calls, BoardCalls { save_of(board, 0) }) << "A remove that finds nothing saves too";
    expect_files_untouched();
}

TEST_F(BoardStorageCalls, NewsSavesTheChangedNewsBoardAndNotTheBoardInTheRoom)
{
    board_info_type& news = **news_board;
    (*shown_board)->is_changed = 1;
    for (const char* argument : { "", "all" }) {
        SCOPED_TRACE(argument);
        recorder.calls.clear();
        news.is_changed = 1;
        ASSERT_EQ(room.dispatch(0, argument, SCMD_NEWS), 1);
        EXPECT_EQ(recorder.calls, BoardCalls { save_of(news, 2) });
    }

    recorder.calls.clear();
    news.is_changed = 1;
    ASSERT_EQ(room.dispatch(0, "5", SCMD_NEWS), 1);
    EXPECT_EQ(recorder.calls, BoardCalls { }) << "Reading one item saves nothing";
    expect_files_untouched();
}

TEST_F(BoardStorageCalls, ARefusedWriteSavesNothingUntilTheNextLook)
{
    board_info_type& board = **shown_board;
    board.write_lvl = LEVEL_IMPL + 1;
    ASSERT_EQ(room.dispatch(CMD_WRITE, "Headline"), 1);
    EXPECT_NE(room.output().find("You are not holy enough to write on this board."), std::string::npos)
        << room.output();
    EXPECT_EQ(recorder.calls, BoardCalls { });

    ASSERT_EQ(room.dispatch(CMD_LOOK, "board"), 1);
    EXPECT_EQ(recorder.calls, BoardCalls { save_of(board, 2) }) << "The refusal still marked the board as changed";
    expect_files_untouched();
}

TEST_F(BoardStorageCalls, WithoutARedirectBoardsUseTheServersFiles)
{
    redirect.reset();
    board_info_type& saved = **shown_board;
    storage().boards.save(saved);

    // A missing file reads as empty text here.
    BoardFiles files = read_board_files();
    EXPECT_NE(files["boards/room.boa"].find("Second text"), std::string::npos) << "The board was not saved";
    EXPECT_NE(files["boards/room.index"].find("room.html#Message5"), std::string::npos);
    EXPECT_NE(files["boards/room.html"].find("Second text"), std::string::npos);
    EXPECT_EQ(files["boards/news.boa"], UNTOUCHED) << "Only the saved board's files may change";

    // Built with the recorder in place, so only the explicit load can fill it.
    redirect.emplace(recorder);
    OwnedBoard loaded("room");
    redirect.reset();
    ASSERT_EQ(loaded->num_of_msgs, 0);
    storage().boards.load(*loaded);

    ASSERT_EQ(loaded->num_of_msgs, 2);
    EXPECT_EQ(loaded->last_message, LAST_MESSAGE);
    EXPECT_STREQ(loaded->msg_index[1].heading, "Five");
    EXPECT_STREQ(msg_storage[loaded->msg_index[1].slot_num], "Second text");
    EXPECT_EQ(recorder.calls, BoardCalls { load_of(*loaded) }) << "Only the build was redirected";
}

TEST_F(BoardStorageCalls, AnEndedRedirectReturnsBoardsToTheEarlierDestination)
{
    board_info_type& board = **shown_board;
    BoardRecorder inner_recorder;
    {
        const ScopedBoardRedirect inner_redirect(inner_recorder);
        storage().boards.save(board);
    }
    EXPECT_EQ(inner_recorder.calls, BoardCalls { save_of(board, 2) });
    EXPECT_EQ(recorder.calls, BoardCalls { });

    storage().boards.save(board);
    EXPECT_EQ(inner_recorder.calls, BoardCalls { save_of(board, 2) });
    EXPECT_EQ(recorder.calls, BoardCalls { save_of(board, 2) });
}

// Boots every board, then saves each through a command. Run it in a child process: init_boards()
// replaces the whole catalogue and never frees it.
void check_every_board_uses_the_storage()
{
    constexpr int FIRST_VNUM = 1104;
    constexpr int OBJECT_COUNT = 32;
    OperationalTestRoot sandbox;
    ASSERT_TRUE(sandbox.enter());
    index_data objects[OBJECT_COUNT] { };
    for (int index = 0; index < OBJECT_COUNT; ++index) {
        objects[index].virt = FIRST_VNUM + index;
    }
    obj_index = objects;
    top_of_objt = OBJECT_COUNT - 1;
    news_board_number = FIRST_VNUM;
    global_release_flag = 1;

    std::vector<std::string> expected_names;
    for (const codec::BoardDefinition& definition : codec::board_catalog()) {
        expected_names.emplace_back(definition.short_name);
    }
    expected_names.emplace_back("mail");
    for (const std::string& short_name : expected_names) {
        ASSERT_NO_FATAL_FAILURE(write_untouched_files(short_name));
    }
    const BoardFiles files_before = read_board_files();

    BoardRecorder recorder;
    const ScopedBoardRedirect redirect(recorder);
    init_boards();

    BoardCalls expected_loads;
    for (const board_info_type* board : board_info) {
        expected_loads.push_back(load_of(*board));
    }
    expected_loads.push_back(load_of(*mail_board));
    EXPECT_EQ(recorder.calls, expected_loads);
    std::vector<std::string> loaded_names;
    for (const BoardCall& call : recorder.calls) {
        loaded_names.push_back(call.short_name);
    }
    ASSERT_EQ(loaded_names, expected_names);

    BoardRoom room;
    for (board_info_type* board : board_info) {
        SCOPED_TRACE(board->short_name);
        recorder.calls.clear();
        room.show(*board);
        board->is_changed = 1;
        // A listing would read the reader's place, which boards 22 and 23 have no room for.
        EXPECT_EQ(room.dispatch(CMD_LOOK, "helmet"), 0);
        EXPECT_EQ(recorder.calls, BoardCalls { save_of(*board, 0) });
    }

    recorder.calls.clear();
    ASSERT_NO_FATAL_FAILURE(add_post(*mail_board, WRITER_ID, "First letter", "First text"));
    ASSERT_NO_FATAL_FAILURE(add_post(*mail_board, WRITER_ID, "Second letter", "Second text"));
    EXPECT_EQ(room.dispatch(0, "remove 1", SCMD_MAIL), 1);
    EXPECT_EQ(recorder.calls, BoardCalls { save_of(*mail_board, 1) });
    EXPECT_EQ(read_board_files(), files_before) << "Board files changed although the storage only records";
}

TEST(BoardStorageCallsDeathTest, EveryBoardAndTheMailBoardLoadInOrderAndSaveThroughTheStorage)
{
    rots_tests::expect_world_fixture(check_every_board_uses_the_storage);
}

// A second installation and use before the first, each on an object of the test's own.
class InstalledStorageDeathTest : public testing::Test {
protected:
    // Both mistakes end the process with this status.
    static constexpr int MISTAKE_STATUS = 1;

    BoardRecorder first_boards; // Installed first.
    BoardRecorder second_boards; // Must never be used.
};

TEST_F(InstalledStorageDeathTest, ASecondInstallationEndsTheProcess)
{
    // The marker shows that the first installation was accepted.
    EXPECT_EXIT(
        {
            InstalledStorage installed;
            installed.install(services_with_boards(first_boards));
            std::fprintf(stderr, "installed once\n");
            installed.install(services_with_boards(second_boards));
        },
        testing::ExitedWithCode(MISTAKE_STATUS),
        "installed once\n.* :: SYSERR: install_storage: the storage is already installed\\.\n");
}

TEST_F(InstalledStorageDeathTest, UseBeforeTheInstallationEndsTheProcess)
{
    EXPECT_EXIT(
        {
            const InstalledStorage installed;
            static_cast<void>(installed.get());
        },
        testing::ExitedWithCode(MISTAKE_STATUS), " :: SYSERR: storage: no storage is installed\\.\n");
}

TEST_F(InstalledStorageDeathTest, TheProcessStorageIsAlreadyInstalledAndCannotBeReplaced)
{
    EXPECT_EXIT(install_storage(services_with_boards(second_boards)), testing::ExitedWithCode(MISTAKE_STATUS),
        " :: SYSERR: install_storage: the storage is already installed\\.\n");
    EXPECT_EQ(&storage().boards, &rots_tests::forwarding_storage().services().boards);
}

TEST(InstalledStorage, KeepsACopyThatOutlivesTheInstalledValue)
{
    BoardRecorder installed_boards;
    BoardRecorder other_boards;
    InstalledStorage installed;
    std::optional<StorageServices> services;
    services.emplace(services_with_boards(installed_boards));
    installed.install(*services);
    // The same memory now names another storage, which only a borrowed value would notice.
    services.emplace(services_with_boards(other_boards));
    EXPECT_EQ(&installed.get().boards, &installed_boards);
}

} // namespace
