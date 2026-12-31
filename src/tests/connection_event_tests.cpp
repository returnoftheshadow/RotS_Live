// Plays a small game in processes of their own, so that one crash hides no other.
//
// One test plays out the things that can happen to a player's connection, in every order, and checks
// after each one the rules that must hold between connections, characters and snoops. A new command
// or way to leave belongs in event_list(): it is then tried before and after every other.
//
// The other types very long words after every command. Most of what it finds shows only under
// AddressSanitizer: elsewhere a word that overruns its buffer often does no visible harm.
#include "login_test_fixtures.h"
#include "login_world_test.h"
#include "server_log.h"
#include "scripted_socket.h"

#include "boards.h"
#include "comm.h"
#include "freed_watch.h"
#include "handler.h"
#include "rots/typed_commands/input_command_list.h"
#include "interpre.h"
#include "note_writing.h"
#include "object_text.h"
#include "skill_timer.h"
#include "structs.h"
#include "utils.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <sys/wait.h>
#include <system_error>
#include <unistd.h>
#include <utility>
#include <vector>

ACMD(do_dc);
ACMD(do_follow);
ACMD(do_force);
ACMD(do_group);
ACMD(do_look);
ACMD(do_purge);
ACMD(do_quit);
ACMD(do_return);
ACMD(do_ride);
ACMD(do_say);
ACMD(do_shape);
ACMD(do_snoop);
ACMD(do_switch);
ACMD(do_users);
SPECIAL(receptionist);
void assign_command_pointers();
int check_idling(char_data* character);
void close_sockets(SocketType listening_socket);
int gen_receptionist(char_data* player, int command, const char* argument, int mode);
int get_from_q(struct txt_q* queue, char* out_line);
int process_input(struct descriptor_data* connection);
int register_npc_char(char_data* mob);
void set_fighting(char_data* fighter, char_data* opponent);
void string_add(struct descriptor_data* connection, char* line);
void string_add_init(struct descriptor_data* connection, char** text);
extern char* credits;
extern char* handbook;
extern char* immlist;
extern char* info;
extern char* news;
extern char* policies;
extern char* wizlist;
extern board_info_type* board_info[];
extern int news_board_number;
extern board_info_type* mail_board;
extern board_info_type* news_board;
extern char_data* mob_proto;
extern int top_of_mobt;
extern char_data* combat_list;
extern index_data* mob_index;
extern index_data* obj_index;
extern obj_data* obj_proto;
extern int top_of_objt;
extern obj_data* object_list;
extern char_data* waiting_list;
extern int r_immort_start_room;

namespace {

using namespace login_tests;

// Everyone who takes part. The immortal watches and removes people; the player is the one things
// happen to; the bystander is someone else to snoop.
constexpr const char* IMMORTAL = "elrond";
constexpr const char* PLAYER = "legolas";
constexpr int PLAYER_LEVEL = 45;
constexpr long PLAYER_ID = 5252;
// For a login without an account; the game compares it in plain text.
constexpr const char* PLAYER_PASSWORD = "LegacyPw1";
constexpr const char* BYSTANDER = "arwen";
constexpr const char* MOB = "warg";
// The innkeeper, who only takes in those who rent.
constexpr const char* INNKEEPER = "clerk";

// Something that can happen, or nothing when it cannot happen just then.
struct GameEvent {
    std::string name;
    std::function<void()> happen;
    // Nothing is played afterwards.
    bool ends_the_game = false;
};

// Events that change nothing. The first reads through everything.
const std::string TALKING = "everyone types, talks and looks";
// "users" shows this number for every link-dead player.
const std::string DISCONNECTING_NOBODY = "the immortal disconnects number -1";

// How long one event may take before it counts as an endless loop.
constexpr unsigned int SECONDS_PER_EVENT = 5;

// How a process ends that has done all it had to. The game itself exits with 0 on some errors.
constexpr int FINISHED = 42;

// How a child process ended.
enum class ChildEnd { Finished,
    Crashed,
    Hung,
    NeverStarted };

// Has action happen in a process of its own and waits for it to end.
ChildEnd run_in_child(const std::function<void()>& action)
{
    const pid_t child = fork();
    if (child < 0) {
        return ChildEnd::NeverStarted;
    }
    if (child == 0) {
        action();
        _exit(FINISHED);
    }
    int status = 0;
    if (waitpid(child, &status, 0) != child) {
        return ChildEnd::NeverStarted;
    }
    if (WIFSIGNALED(status) && WTERMSIG(status) == SIGALRM) {
        return ChildEnd::Hung;
    }
    return WIFEXITED(status) && WEXITSTATUS(status) == FINISHED ? ChildEnd::Finished : ChildEnd::Crashed;
}

class ConnectionEventTest : public LoginWorldTest {
protected:
    void SetUp() override
    {
        LoginWorldTest::SetUp();
        if (!m_has_no_account) {
            ASSERT_TRUE(link_character(make_stored_character(PLAYER, PLAYER_LEVEL, PLAYER_ID)));
        }
        r_immort_start_room = LOAD_ROOM_RNUM;
        assign_command_pointers();
        // Where renting and quitting save, and the room file that shaping loads.
        std::error_code error;
        for (const char* folder : { "players/A-E", "plrobjs/A-E", "plrobjs/K-O" }) {
            std::filesystem::create_directories(folder, error);
            ASSERT_FALSE(error) << error.message();
        }
        std::filesystem::create_directories("world/wld", error);
        ASSERT_FALSE(error) << error.message();
        std::ofstream("world/wld/30.wld") << "#3001\nThe Testing Meadow~\nA quiet room.\n~\n30 0 0 0\nS\n#99999\n$~\n";
        // Someone who is not in the index cannot be saved, and so cannot quit.
        for (const char* name : { IMMORTAL, BYSTANDER }) {
            ASSERT_GE(create_entry(name), 0);
        }
    }

    // Puts everyone in the load room, each player on a connection of their own. Only a child process
    // calls this: nothing here is given back.
    void enter_the_game()
    {
        log_in_player();
        join_game(IMMORTAL, LEVEL_IMPL, 9797);
        join_game(BYSTANDER, 30, 3030);
        static index_data mob_kinds[2] {};
        mob_index = mob_kinds;
        add_mob(MOB, MOB_MOUNT)->nr = 0;
        mob_kinds[1].func = receptionist;
        add_mob(INNKEEPER, 0)->nr = 1;
        static index_data object_index {};
        static obj_data object_prototype;
        clear_object(&object_prototype);
        object_text::fields text;
        text.name = "stone";
        text.short_description = "a stone";
        object_prototype.set_text(create_object_text(std::move(text)));
        add_what_other_commands_read();
        obj_index = &object_index;
        obj_proto = &object_prototype;
        top_of_objt = 0;
        watch_characters();
    }

    // What boot gives the game and only some commands ask for.
    static void add_what_other_commands_read()
    {
        game_timer::skill_timer::create(weather_info, &world);
        static char some_text[] = "Some text.\n\r";
        for (char** text : { &credits, &news, &info, &wizlist, &immlist, &policies, &handbook }) {
            *text = some_text;
        }
        mail_board = news_board;
        board_info[0] = news_board;
        news_board_number = 0;
        static char zone_name[] = "The Testing Zone";
        zone_table[0].name = zone_name;
        static char_data mob_prototypes[2];
        for (char_data& prototype : mob_prototypes) {
            clear_char(&prototype, MOB_ISNPC);
            prototype.player.name = copy_for_game("prototype");
            prototype.player.short_descr = copy_for_game("a prototype");
        }
        mob_proto = mob_prototypes;
        top_of_mobt = 1;
        for (char_data* character = character_list; character != nullptr; character = character->next) {
            if (character->player.title == nullptr) {
                character->player.title = copy_for_game("the Tester");
            }
            for (char_ability_data* abilities :
                { &character->abilities, &character->tmpabilities, &character->constabilities }) {
                abilities->str = 15;
                abilities->dex = 15;
                abilities->con = 15;
                abilities->intel = 15;
                abilities->wil = 15;
                abilities->lea = 15;
            }
        }
    }

    std::vector<GameEvent> event_list()
    {
        return {
            { "the player loses link", [this] { lose_link(PLAYER); } },
            { "the player logs in", [this] { log_in_player(); } },
            { "the player quits", [this] { command(PLAYER, do_quit, "", SCMD_QUIT); } },
            { "the player leaves the menu", [this] { leave_menu(PLAYER); } },
            { "the player dies", [this] { die_and_return(PLAYER); } },
            { "the player switches into a mob", [this] { command(PLAYER, do_switch, MOB); } },
            { "the player returns", [this] { command(PLAYER, do_return, ""); } },
            { "the player snoops the bystander", [this] { command(PLAYER, do_snoop, BYSTANDER); } },
            { "the player waits on an action", [this] { wait_on_action(PLAYER); } },
            { "the player starts a note", [this] { start_note(PLAYER); } },
            { "the player edits their description", [this] { edit_description(PLAYER); } },
            { "the player shapes a room", [this] { command(PLAYER, do_shape, "room current"); } },
            { "the player rents", [this] { rent(PLAYER); } },
            { "the player rides the mob", [this] { ride_mob(); } },
            { "the player follows the immortal", [this] { command(PLAYER, do_follow, IMMORTAL); } },
            { "the immortal groups the player", [this] { command(IMMORTAL, do_group, PLAYER); } },
            { "the bystander follows the player", [this] { command(BYSTANDER, do_follow, PLAYER); } },
            { "the player groups the bystander", [this] { command(PLAYER, do_group, BYSTANDER); } },
            { "the player and the mob fight", [this] { fight(); } },
            { "the player idles out", [this] { idle_out(PLAYER); } },
            { "the mob dies", [this] { remove_mob(); } },
            { "the immortal snoops the player", [this] { command(IMMORTAL, do_snoop, PLAYER); } },
            { "the immortal snoops the mob", [this] { command(IMMORTAL, do_snoop, MOB); } },
            { "the immortal snoops the bystander", [this] { command(IMMORTAL, do_snoop, BYSTANDER); } },
            { "the immortal stops snooping", [this] { command(IMMORTAL, do_snoop, IMMORTAL); } },
            { "the immortal disconnects the player", [this] { disconnect_player(); } },
            { DISCONNECTING_NOBODY, [this] { command(IMMORTAL, do_dc, "-1"); } },
            { "the immortal purges the player", [this] { command(IMMORTAL, do_purge, PLAYER); } },
            { "the immortal purges the mob", [this] { command(IMMORTAL, do_purge, MOB); } },
            { "the player is forced to quit", [this] { force(PLAYER, "quit"); } },
            { "the mob is forced to return", [this] { force(MOB, "return"); } },
            { "the immortal quits and leaves",
                [this] { command(IMMORTAL, do_quit, "", SCMD_QUIT); leave_menu(IMMORTAL); } },
            { "the bystander quits and leaves",
                [this] { command(BYSTANDER, do_quit, "", SCMD_QUIT); leave_menu(BYSTANDER); } },
            { "the pulse ends", [this] { end_pulse(); } },
            { TALKING, [this] { everyone_acts(); } },
            { "the game stops", [] { close_sockets(rots_net::INVALID_SOCKET_HANDLE); }, true },
        };
    }

    // The first rule that does not hold, or an empty string.
    std::string broken_rule()
    {
        // What has been freed first: nothing after this may be read through it.
        std::vector<const char_data*> freed;
        for (const auto& [character, watch] : m_watches) {
            if (watch->freed()) {
                freed.push_back(character);
            }
        }
        const auto is_freed = [&freed](const char_data* character) {
            return std::find(freed.begin(), freed.end(), character) != freed.end();
        };
        std::vector<const char_data*> in_game;
        for (const char_data* character = character_list; character != nullptr; character = character->next) {
            if (is_freed(character)) {
                return "a freed character is still in the game";
            }
            in_game.push_back(character);
        }
        const auto is_in_game = [&in_game](const char_data* character) {
            return std::find(in_game.begin(), in_game.end(), character) != in_game.end();
        };
        for (int room = 0; room <= LOAD_ROOM_RNUM; ++room) {
            for (const char_data* person = world[room].people; person != nullptr; person = person->next_in_room) {
                if (!is_in_game(person)) {
                    return "someone in a room is not in the game";
                }
            }
        }
        for (const char_data* fighter = combat_list; fighter != nullptr; fighter = fighter->next_fighting) {
            if (!is_in_game(fighter)) {
                return "someone who is not in the game is fighting";
            }
            // One who has just lost their opponent stays in the list for a moment.
            if (fighter->specials.fighting != nullptr && !is_in_game(fighter->specials.fighting)) {
                return "someone fights a person who is not in the game";
            }
        }
        for (const char_data* waiting = waiting_list; waiting != nullptr; waiting = waiting->delay.next) {
            if (!is_in_game(waiting)) {
                return "someone who is not in the game is waiting on an action";
            }
        }

        for (const char_data* character : in_game) {
            if (character->master != nullptr
                && (!is_in_game(character->master) || !has_follower(*character->master, character))) {
                return "someone follows a person who does not lead them";
            }
            for (const follow_type* entry = character->followers; entry != nullptr; entry = entry->next) {
                if (!is_in_game(entry->follower) || entry->follower->master != character) {
                    return "someone leads a person who does not follow them";
                }
            }
            const char_data* mount = character->mount_data.mount;
            if (mount != nullptr && (!is_in_game(mount) || mount->mount_data.rider != character)) {
                return "someone rides a mount that does not carry them";
            }
            const char_data* rider = character->mount_data.rider;
            if (rider != nullptr && (!is_in_game(rider) || rider->mount_data.mount != character)) {
                return "a mount carries someone who does not ride it";
            }
            if (character->group != nullptr) {
                for (const char_data* member : *character->group) {
                    if (!is_in_game(member) || member->group != character->group) {
                        return "a group has a member who is not in it";
                    }
                }
            }
        }

        std::vector<const descriptor_data*> connections;
        for (const descriptor_data* connection = descriptor_list; connection != nullptr; connection = connection->next) {
            connections.push_back(connection);
        }
        const auto is_connection = [&connections](const descriptor_data* connection) {
            return std::find(connections.begin(), connections.end(), connection) != connections.end();
        };
        for (const char_data* character : in_game) {
            if (character->desc != nullptr && !is_connection(character->desc)) {
                return "a character in the game uses a freed connection";
            }
            if (character->desc != nullptr && character->desc->character != character) {
                return "a character's connection plays someone else";
            }
        }
        for (const descriptor_data* connection : connections) {
            const bool is_playing = connection->connected == CON_PLYNG || connection->connected == CON_LINKLS;
            if (connection->character != nullptr && is_freed(connection->character)) {
                return "a connection plays a freed character";
            }
            if (is_playing && !is_in_game(connection->character)) {
                return "a connection plays someone who is not in the game";
            }
            if (connection->character != nullptr && connection->character->desc != connection) {
                return "a connection's character does not use it";
            }
            if (connection->original != nullptr && !is_in_game(connection->original)) {
                return "a switched player's own body is not in the game";
            }
            if (connection->descriptor == 0 && connection->input.head != nullptr) {
                return "commands wait on a lost connection";
            }

            const char_data* snooped = connection->snoop.snooping;
            if (snooped != nullptr
                && (!is_in_game(snooped) || snooped->desc == nullptr
                    || snooped->desc->snoop.snoop_by != connection->character)) {
                return "a snooper snoops someone who is not snooped by them";
            }
            const char_data* snooper = connection->snoop.snoop_by;
            if (snooper != nullptr
                && (!is_in_game(snooper) || snooper->desc == nullptr
                    || snooper->desc->snoop.snooping != connection->character)) {
                return "someone is snooped by a person who does not snoop them";
            }
        }
        watch_characters();
        return {};
    }

    // Tries every order of events up to depth of them, each in a process of its own, and returns the
    // orders that break a rule or stop the game. An order that starts with one of those is not tried.
    std::vector<std::string> find_broken_orders(int depth)
    {
        std::vector<std::string> broken_orders;
        for (const std::string& line : play_in_workers(event_list().size(),
                 [this, depth](std::size_t first_event) { try_event(first_event, "", depth); })) {
            if (line.rfind(CHANGE_MARK, 0) == 0) {
                m_events_with_an_effect.insert(line.substr(CHANGE_MARK.size()));
            } else {
                broken_orders.push_back(line);
            }
        }
        return broken_orders;
    }

    // Runs play in worker_count processes at once, each with its number, in a game of its own.
    // Returns the lines they wrote with write_result(), in alphabetical order.
    std::vector<std::string> play_in_workers(std::size_t worker_count, const std::function<void(std::size_t)>& play)
    {
        int results[2];
        if (pipe(results) != 0) {
            return { "could not make a pipe" };
        }
        std::vector<pid_t> workers;
        for (std::size_t worker_number = 0; worker_number < worker_count; ++worker_number) {
            const pid_t worker = fork();
            if (worker == 0) {
                close(results[0]);
                m_results = results[1];
                become_quiet();
                enter_own_folder(worker_number);
                start_last_commands_over();
                enter_the_game();
                play(worker_number);
                _exit(FINISHED);
            }
            workers.push_back(worker);
        }
        close(results[1]);

        std::string text;
        char chunk[4096];
        ssize_t length = 0;
        while ((length = read(results[0], chunk, sizeof(chunk))) > 0) {
            text.append(chunk, static_cast<std::size_t>(length));
        }
        close(results[0]);
        for (std::size_t worker_number = 0; worker_number < workers.size(); ++worker_number) {
            int status = 0;
            const bool has_ended = workers[worker_number] > 0 && waitpid(workers[worker_number], &status, 0) > 0;
            std::error_code error;
            std::filesystem::remove_all(worker_folder(getpid(), worker_number), error);
            if (!has_ended || !WIFEXITED(status) || WEXITSTATUS(status) != FINISHED) {
                text += "a worker stopped before it was done\n";
            }
        }
        std::vector<std::string> lines;
        for (std::size_t start = 0; start < text.size();) {
            // A worker that dies while writing leaves a last line without its end.
            const std::size_t end = std::min(text.find('\n', start), text.size());
            lines.push_back(text.substr(start, end - start));
            start = end + 1;
        }
        std::sort(lines.begin(), lines.end());
        return lines;
    }

    // Set before SetUp() has run: whether the player logs in with a password of their own.
    bool m_has_no_account = false;
    // The player's place in the player table, for that login.
    int m_player_index = -1;
    // The events that changed something in at least one order. One that never does tests nothing.
    std::set<std::string> m_events_with_an_effect;

    // Starts the line a child process writes when its event changed the game.
    static constexpr std::string_view CHANGE_MARK = "changed the game: ";

    // Everything the rules are about, as text, to tell whether an event did anything.
    static std::string describe_game()
    {
        std::ostringstream text;
        for (const char_data* character = character_list; character != nullptr; character = character->next) {
            text << character << character->desc << character->master << character->group << character->mount_data.mount
                 << character->specials.fighting << character->delay.wait_value << character->temp
                 << static_cast<int>(GET_POS(character)) << character->in_room << ','
                 << character->specials2.act << ' ';
        }
        for (const descriptor_data* connection = descriptor_list; connection != nullptr; connection = connection->next) {
            text << connection << connection->character << connection->connected << connection->snoop.snooping
                 << connection->snoop.snoop_by << connection->str << ' ';
        }
        return text.str();
    }

    static bool has_follower(const char_data& leader, const char_data* follower)
    {
        for (const follow_type* entry = leader.followers; entry != nullptr; entry = entry->next) {
            if (entry->follower == follower) {
                return true;
            }
        }
        return false;
    }

    static char_data* add_mob(const char* name, long flags)
    {
        char_data* mob = nullptr;
        CREATE(mob, struct char_data, 1);
        clear_char(mob, MOB_ISNPC);
        SET_BIT(mob->specials2.act, MOB_ISNPC | flags);
        mob->player.name = copy_for_game(name);
        mob->player.short_descr = copy_for_game(name);
        mob->player.race = RACE_HUMAN;
        GET_POS(mob) = POSITION_STANDING;
        GET_HIT(mob) = 10;
        register_npc_char(mob);
        place_in_room(*mob, LOAD_ROOM_RNUM);
        return mob;
    }

    // Has the event happen in a child process, then every event after it while depth lasts.
    void try_event(std::size_t event_index, const std::string& earlier_events, int depth)
    {
        const std::vector<GameEvent> events = event_list();
        const std::string order = earlier_events + (earlier_events.empty() ? "" : ", then ") + events[event_index].name;
        const ChildEnd end = run_in_child([&] {
            alarm(SECONDS_PER_EVENT);
            const std::string game_before = describe_game();
            events[event_index].happen();
            const std::string problem = broken_rule();
            alarm(0);
            if (!problem.empty()) {
                report(problem, order);
                return;
            }
            // After an event that changed nothing, the order goes on as a shorter one does.
            if (describe_game() == game_before) {
                return;
            }
            write_result(std::string(CHANGE_MARK) + events[event_index].name);
            if (depth > 1 && !events[event_index].ends_the_game) {
                for (std::size_t next_event = 0; next_event < events.size(); ++next_event) {
                    try_event(next_event, order, depth - 1);
                }
            }
        });
        if (end != ChildEnd::Finished) {
            report(end == ChildEnd::Hung       ? "the game hangs"
                    : end == ChildEnd::Crashed ? "the game crashes"
                                               : "the event was never played",
                order);
        }
    }

    void report(const std::string& problem, const std::string& order) const
    {
        write_result(problem + ": " + order);
    }

    void write_result(std::string line) const
    {
        line += "\n";
        if (write(m_results, line.data(), line.size()) < 0) {
            _exit(1);
        }
    }

    // The game logs every event, thousands of times over.
    static void become_quiet()
    {
        const int nowhere = open("/dev/null", O_WRONLY);
        dup2(nowhere, STDOUT_FILENO);
        dup2(nowhere, STDERR_FILENO);
    }

    // Works on a copy of the player files, as the other workers save theirs at the same time.
    static void enter_own_folder(std::size_t worker_number)
    {
        const std::filesystem::path folder = worker_folder(getppid(), worker_number);
        std::filesystem::copy(".", folder, std::filesystem::copy_options::recursive);
        std::filesystem::current_path(folder);
    }

    static std::filesystem::path worker_folder(pid_t test_process, std::size_t worker_number)
    {
        return std::filesystem::temp_directory_path()
            / ("rots-events-" + std::to_string(test_process) + "-" + std::to_string(worker_number));
    }

    // Watches the characters that are new since the last event. A watch must outlive every one made
    // after it, so these are never given back; the process ends with its last event.
    void watch_characters()
    {
        for (auto known = m_watches.begin(); known != m_watches.end();) {
            known = known->second->freed() ? m_watches.erase(known) : std::next(known);
        }
        for (char_data* character = character_list; character != nullptr; character = character->next) {
            if (m_watches.count(character) == 0) {
                m_watches[character] = new freed_watch(character);
            }
        }
        for (const descriptor_data* connection = descriptor_list; connection != nullptr; connection = connection->next) {
            if (connection->character != nullptr && m_watches.count(connection->character) == 0) {
                m_watches[connection->character] = new freed_watch(connection->character);
            }
        }
    }

    // A new connection from the outside, at the head of the game's list.
    static descriptor_data* connect(int state)
    {
        static int last_number = 0;
        descriptor_data* connection = nullptr;
        CREATE1(connection, descriptor_data);
        connection->descriptor = (new socket_test_support::ScriptedSocket)->handle();
        connection->desc_num = ++last_number;
        connection->pos = -1;
        connection->connected = state;
        connection->output = connection->small_outbuf;
        connection->bufspace = SMALL_BUFSIZE - 1;
        connection->last_input_time = time(nullptr);
        std::snprintf(connection->host, sizeof(connection->host), "%s", CONNECTION_HOST);
        connection->next = descriptor_list;
        descriptor_list = connection;
        return connection;
    }

    static void join_game(const char* name, int level, long idnum)
    {
        char_data* character = create_character_in_game(name, level, idnum);
        GET_POS(character) = POSITION_STANDING;
        GET_HIT(character) = 10;
        character->desc = connect(CON_PLYNG);
        character->desc->character = character;
        place_in_room(*character, LOAD_ROOM_RNUM);
    }

    // The player's login, whether they are in the game already or not.
    void log_in_player()
    {
        if (m_has_no_account) {
            log_in_without_account();
            return;
        }
        descriptor_data* connection = connect(CON_ACCTSLCT);
        std::snprintf(connection->account_name, sizeof(connection->account_name), "%s", ACCOUNT_NAME);
        type_at_menu(connection, PLAYER);
        if (connection->connected == CON_SLCT) {
            type_at_menu(connection, "1");
        }
    }

    // The login of a character that belongs to no account: by its own password.
    void log_in_without_account()
    {
        descriptor_data* connection = connect(CON_PWDNRM);
        connection->pos = m_player_index;
        std::snprintf(connection->pwd, sizeof(connection->pwd), "%s", PLAYER_PASSWORD);
        const char_file_u stored = make_stored_character(PLAYER, PLAYER_LEVEL, PLAYER_ID);
        CREATE(connection->character, struct char_data, 1);
        clear_char(connection->character, MOB_VOID);
        register_pc_char(connection->character);
        store_to_char(&stored, connection->character);
        connection->character->desc = connection;
        type_at_menu(connection, PLAYER_PASSWORD);
        if (connection->connected == CON_SLCT) {
            type_at_menu(connection, "1");
        }
    }

    static void type_at_menu(descriptor_data* connection, std::string line) { nanny(connection, line.data()); }

    // The connection the named player uses: in their own body, switched into a mob or at the menu.
    // Null when there is none with a socket.
    static descriptor_data* connection_of(const std::string& name)
    {
        for (descriptor_data* connection = descriptor_list; connection != nullptr; connection = connection->next) {
            const char_data* own_body = connection->original != nullptr ? connection->original : connection->character;
            if (connection->descriptor != 0 && own_body != nullptr && own_body->player.name != nullptr
                && name == own_body->player.name) {
                return connection;
            }
        }
        return nullptr;
    }

    // The named player's or mob's body in the game, or null.
    static char_data* body_of(const std::string& name)
    {
        for (char_data* character = character_list; character != nullptr; character = character->next) {
            if (character->player.name != nullptr && name == character->player.name) {
                return character;
            }
        }
        return nullptr;
    }

    // Runs a command as whoever the named player plays, as if they had typed it in the game.
    template <typename Command>
    static void command(const char* name, Command run, std::string argument, int subcommand = 0)
    {
        descriptor_data* connection = connection_of(name);
        // What someone who is writing types goes to their text.
        if (connection != nullptr && connection->connected == CON_PLYNG
            && !PLR_FLAGGED(connection->character, PLR_WRITING)) {
            run(connection->character, argument.data(), nullptr, 0, subcommand);
        }
    }

    static void lose_link(const char* name)
    {
        if (descriptor_data* connection = connection_of(name)) {
            close_socket(connection, FALSE);
        }
    }

    // Closes the connection of someone who has left the game.
    static void leave_menu(const char* name)
    {
        descriptor_data* connection = connection_of(name);
        if (connection != nullptr && connection->connected != CON_PLYNG) {
            close_socket(connection, FALSE);
        }
    }

    // What raw_kill() does with a dead player: they stay in the game when they have a link.
    static void die_and_return(const char* name)
    {
        if (char_data* body = body_of(name)) {
            extract_char(body, LOAD_ROOM_RNUM);
        }
    }

    static void wait_on_action(const char* name)
    {
        descriptor_data* connection = connection_of(name);
        if (connection != nullptr && connection->connected == CON_PLYNG
            && !IS_AFFECTED(connection->character, AFF_WAITING)) {
            (void)WAIT_STATE_BRIEF(connection->character, 10, 0, 0, 50, AFF_WAITING);
        }
    }

    static void force(const char* name, const char* forced_command)
    {
        command(IMMORTAL, do_force, std::string(name) + " " + forced_command);
    }

    static void ride_mob()
    {
        if (char_data* player = body_of(PLAYER)) {
            GET_BODYTYPE(player) = 1; // Only people ride.
            command(PLAYER, do_ride, MOB);
        }
    }

    static void rent(const char* name)
    {
        descriptor_data* connection = connection_of(name);
        if (connection != nullptr && connection->connected == CON_PLYNG
            && !PLR_FLAGGED(connection->character, PLR_WRITING)) {
            constexpr int ORDINARY_RENT = 1;
            give_object(*connection->character, "stone"); // Nobody rents with empty hands.
            gen_receptionist(connection->character, CMD_RENT, "", ORDINARY_RENT);
        }
    }

    // As "set description" does.
    static void edit_description(const char* name)
    {
        descriptor_data* connection = connection_of(name);
        if (connection != nullptr && connection->connected == CON_PLYNG && connection->str == nullptr) {
            string_add_init(connection, &connection->character->player.description);
        }
    }

    // As the write command does with a note the player carries.
    static void start_note(const char* name)
    {
        descriptor_data* connection = connection_of(name);
        if (connection != nullptr && connection->connected == CON_PLYNG && connection->str == nullptr) {
            start_writing_note(*connection, *give_object(*connection->character, "note"));
        }
    }

    static obj_data* give_object(char_data& owner, const char* name)
    {
        obj_data* object = new obj_data; // free_obj deletes it.
        clear_object(object);
        object->item_number = 0;
        object_text::fields text;
        text.name = name;
        text.short_description = name;
        object->set_text(create_object_text(std::move(text)));
        object->next = object_list;
        object_list = object;
        obj_to_char(object, &owner);
        return object;
    }

    static void fight()
    {
        char_data* player = body_of(PLAYER);
        char_data* mob = body_of(MOB);
        if (player != nullptr && mob != nullptr) {
            set_fighting(player, mob);
            set_fighting(mob, player);
        }
    }

    static void idle_out(const char* name)
    {
        if (char_data* body = body_of(name)) {
            constexpr int PAST_THE_LAST_IDLE_HOUR = 40;
            body->specials.timer = PAST_THE_LAST_IDLE_HOUR;
            check_idling(body);
        }
    }

    static void remove_mob()
    {
        if (char_data* mob = body_of(MOB)) {
            extract_char(mob);
        }
    }

    static void disconnect_player()
    {
        if (const descriptor_data* connection = connection_of(PLAYER)) {
            command(IMMORTAL, do_dc, std::to_string(connection->desc_num));
        }
    }

    // As the game loop ends a pulse: finished connections close.
    static void end_pulse()
    {
        descriptor_data* next_connection = nullptr;
        for (descriptor_data* connection = descriptor_list; connection != nullptr; connection = next_connection) {
            next_connection = connection->next;
            if (connection->descriptor != 0 && connection->connected == CON_CLOSE) {
                close_socket(connection, FALSE);
            }
        }
    }

    // Reads through everything that points from one player to another.
    static void everyone_acts()
    {
        for (const char* name : { IMMORTAL, PLAYER, BYSTANDER }) {
            descriptor_data* connection = connection_of(name);
            if (connection == nullptr || connection->connected != CON_PLYNG) {
                continue;
            }
            socket_test_support::ScriptedSocket::find(connection->descriptor)->queue_input("hello\n");
            process_input(connection);
            char line[MAX_INPUT_LENGTH];
            while (get_from_q(&connection->input, line)) {
                if (connection->str != nullptr) {
                    string_add(connection, line);
                }
            }
            command(name, do_say, "hello");
            command(name, do_look, "");
            command(name, do_users, "");
        }
    }

    // Tells which of the characters known after the last event the game has freed since.
    std::map<const char_data*, freed_watch*> m_watches;
    // Where a child process writes the orders that break a rule.
    int m_results = -1;
};

// The orders in a form that reads well in a failure.
std::string as_list(const std::vector<std::string>& broken_orders)
{
    std::string text = std::to_string(broken_orders.size()) + " found:\n";
    for (const std::string& order : broken_orders) {
        text += "  " + order + "\n";
    }
    return text;
}

int order_length(int usual_length)
{
    const char* setting = std::getenv("ROTS_EVENT_DEPTH");
    return setting != nullptr ? std::atoi(setting) : usual_length;
}

TEST_F(ConnectionEventTest, EveryOrderOfEventsKeepsTheRules)
{
    const std::vector<std::string> broken_orders = find_broken_orders(order_length(3));

    EXPECT_TRUE(broken_orders.empty()) << as_list(broken_orders);
    for (const GameEvent& event : event_list()) {
        if (event.name != TALKING && event.name != DISCONNECTING_NOBODY) {
            EXPECT_EQ(m_events_with_an_effect.count(event.name), 1u) << "never did anything: " << event.name;
        }
    }
}

// The same with a character that belongs to no account.
class ConnectionEventWithoutAccountTest : public ConnectionEventTest {
protected:
    ConnectionEventWithoutAccountTest() { m_has_no_account = true; }

    void SetUp() override
    {
        ConnectionEventTest::SetUp();
        std::error_code error;
        std::filesystem::create_directories("players/K-O", error);
        ASSERT_FALSE(error) << error.message();
        m_player_index = create_entry(PLAYER);
        player_table[m_player_index].level = PLAYER_LEVEL;
        player_table[m_player_index].race = RACE_HUMAN;
        player_table[m_player_index].idnum = PLAYER_ID;
    }
};

TEST_F(ConnectionEventWithoutAccountTest, EveryOrderOfEventsKeepsTheRules)
{
    const std::vector<std::string> broken_orders = find_broken_orders(order_length(2));

    EXPECT_TRUE(broken_orders.empty()) << as_list(broken_orders);
    EXPECT_EQ(m_events_with_an_effect.count("the player rents"), 1u) << "the player never got into the game";
}

// Everything that may be typed after a command to put a very long word, #, where it is copied.
const std::vector<std::string> LONG_WORD_FORMS = {
    "#",
    "# #",
    "# # #",
    "'#' #",
    "# hi",
    "hi #",
    "-n #",
    "-h #",
    "1 #",
    "1 # #",
    "all #",
    "on #",
    "file #",
    "player #",
    "mob #",
    "obj #",
    "room #",
    "zone #",
    "name #",
    "title #",
    "legolas #",
    "legolas # #",
    "legolas name #",
    "legolas title #",
    "file legolas # #",
    "stone # clerk",
};

class LongWordTest : public ConnectionEventTest {
protected:
    // form with each # as long as makes the whole typed line the longest one the game keeps.
    static std::string fill_line(const std::string& command_name, const std::string& form)
    {
        constexpr std::size_t LONGEST_LINE = MAX_INPUT_LENGTH - 2;
        const std::size_t word_count = std::count(form.begin(), form.end(), '#');
        const std::size_t other_length = command_name.size() + 1 + form.size() - word_count;
        return replace_words(form, std::string((LONGEST_LINE - other_length) / word_count, 'a'));
    }

    static std::string replace_words(const std::string& form, const std::string& word)
    {
        std::string line;
        for (const char character : form) {
            line += character == '#' ? word : std::string(1, character);
        }
        return line;
    }

    // How the game ends when the named player types the line in a process of its own.
    ChildEnd type_line(const char* name, const std::string& line)
    {
        return run_in_child([&] {
            alarm(SECONDS_PER_EVENT);
            std::string typed = line;
            command_interpreter(connection_of(name)->character, typed.data());
        });
    }

    // Types the command with every form, as each kind of player. A line that fails with short words
    // too asks something of the game that this one does not have, so nothing is known about it.
    void try_command(const std::string& command_name)
    {
        for (const char* name : { IMMORTAL, PLAYER }) {
            for (const std::string& form : LONG_WORD_FORMS) {
                const std::string start = command_name + " ";
                if (type_line(name, start + fill_line(command_name, form)) == ChildEnd::Finished) {
                    continue;
                }
                const bool works_with_short_words = type_line(name, start + replace_words(form, "a")) == ChildEnd::Finished;
                write_result((works_with_short_words ? "broken by long words: " : "not tried: ") + std::string(name)
                    + " types " + start + form);
            }
        }
    }
};

TEST_F(LongWordTest, NoCommandIsBrokenByAVeryLongWord)
{
    std::vector<std::string> command_names;
    for (const char* name : rots::typed_commands::COMMAND_NAMES) {
        if (*name != '\0' && *name != '\n') {
            command_names.push_back(name);
        }
    }
    ASSERT_GT(command_names.size(), 200u);
    constexpr std::size_t WORKER_COUNT = 16;

    const std::vector<std::string> broken_lines = play_in_workers(WORKER_COUNT, [&](std::size_t worker_number) {
        for (std::size_t index = worker_number; index < command_names.size(); index += WORKER_COUNT) {
            try_command(command_names[index]);
        }
    });

    EXPECT_TRUE(broken_lines.empty()) << as_list(broken_lines);
}

} // namespace
