#include "login_test_fixtures.h"
#include "owned_character.h"
#include "profession_points.h"
#include "scoped_global.h"
#include "scoped_test_rooms.h"
#include "standard_classes.h"
#include "temporary_working_directory.h"
#include "test_random_utils.h"

#include "account_management.h"
#include "char_utils.h"
#include "db.h"
#include "handler.h"
#include "interpre.h"
#include "limits.h"
#include "profs.h"
#include "spells.h"
#include "structs.h"
#include "utils.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <iterator>
#include <numeric>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

extern struct descriptor_data* descriptor_list;
extern int r_mortal_start_room[];
extern long top_idnum;
extern int top_of_p_table;
extern int top_of_world;

namespace {

// The name every created character gets.
constexpr std::string_view CHARACTER_NAME = "Aragorn";
// The highest player id before a character is created, and the id the character gets.
constexpr long PREVIOUS_IDNUM = 41;
constexpr long NEW_IDNUM = 42;
// The player table's last index once the new character is in it: five others play already, or the
// character is the first player ever.
constexpr int TABLE_TOP_WITH_OTHER_PLAYERS = 5;
constexpr int TABLE_TOP_FOR_FIRST_PLAYER = 0;

// What the player chose in the creation dialogue.
struct CreationChoice {
    // A RACE_ constant the creation menu offers.
    int race;
    // SEX_MALE or SEX_FEMALE.
    int sex;
    // The creation points per profession.
    ProfessionPoints::Split points;
};

// A character the server has just created.
struct NewCharacter {
    // What the server saves.
    char_file_u stored { };
    // The character's affect bits, which are not saved.
    long affect_bits = 0;
};

ProfessionPoints::Split make_split(int mage, int mystic, int ranger, int warrior)
{
    ProfessionPoints::Split split { };
    split[PROF_MAGE] = mage;
    split[PROF_CLERIC] = mystic;
    split[PROF_RANGER] = ranger;
    split[PROF_WARRIOR] = warrior;
    return split;
}

// The points of the standard class with this name.
ProfessionPoints::Split class_points(std::string_view class_name)
{
    const StandardClass* const standard_class = find_standard_class_named(class_name);
    if (standard_class == nullptr) {
        ADD_FAILURE() << "No standard class is named " << class_name;
        return { };
    }
    const ProfessionPoints& points = standard_class->points;
    return make_split(points.points(PROF_MAGE), points.points(PROF_CLERIC), points.points(PROF_RANGER),
        points.points(PROF_WARRIOR));
}

// Every race's mortal start room for the life of the scope: the test load room for one race and
// the other test room for the rest.
class ScopedStartRooms {
public:
    explicit ScopedStartRooms(int race)
    {
        std::copy_n(r_mortal_start_room, MAX_RACES, saved_rooms.begin());
        std::fill_n(r_mortal_start_room, MAX_RACES, 0);
        r_mortal_start_room[race] = login_tests::LOAD_ROOM_RNUM;
    }

    ~ScopedStartRooms()
    {
        std::copy(saved_rooms.begin(), saved_rooms.end(), r_mortal_start_room);
    }

    ScopedStartRooms(const ScopedStartRooms&) = delete;
    ScopedStartRooms& operator=(const ScopedStartRooms&) = delete;

private:
    // The start rooms before the scope, restored when it ends.
    std::array<int, MAX_RACES> saved_rooms { };
};

// Connects character to the creation dialogue of an account for the life of the scope, where
// the server neither saves it nor writes its exploits.
class ScopedCreationConnection {
public:
    explicit ScopedCreationConnection(char_data& character)
        : connected_character(character)
    {
        std::snprintf(connection.account_name, sizeof(connection.account_name), "%s", login_tests::ACCOUNT_NAME);
        connection.connected = CON_LATIN;
        connection.character = &connected_character;
        connected_character.desc = &connection;
    }

    ~ScopedCreationConnection()
    {
        connected_character.desc = nullptr;
    }

    ScopedCreationConnection(const ScopedCreationConnection&) = delete;
    ScopedCreationConnection& operator=(const ScopedCreationConnection&) = delete;

private:
    // The character in creation, owned by the test.
    char_data& connected_character;
    // The connection the character is on.
    descriptor_data connection { };
};

// A named character with the chosen race, sex and points, before the server fills in the rest.
owned_character make_chosen_character(const CreationChoice& choice)
{
    owned_character character;
    character->player.name = login_tests::copy_for_game(CHARACTER_NAME);
    GET_RACE(character) = choice.race;
    GET_SEX(character) = choice.sex;
    std::string error_message;
    const std::optional<ProfessionPoints> points = ProfessionPoints::create(choice.points, error_message);
    if (!points) {
        ADD_FAILURE() << error_message;
        return character;
    }
    points->apply_to(*character);
    return character;
}

// Runs the server's init_char and finalize_new_character_start_state for choice and returns the
// record it saves. The latin-1 preference and the wimp level are set by the dialogue, not here.
NewCharacter create_on_server(const CreationChoice& choice, int player_table_top = TABLE_TOP_WITH_OTHER_PLAYERS)
{
    const login_tests::ScopedTestRooms test_rooms;
    const ScopedStartRooms start_rooms(choice.race);
    const rots_tests::ScopedGlobal<int> table_top(top_of_p_table, player_table_top);
    const rots_tests::ScopedGlobal<long> highest_idnum(top_idnum, PREVIOUS_IDNUM);
    const rots_tests::ScopedGlobal<descriptor_data*> no_connections(descriptor_list, nullptr);

    const owned_character character = make_chosen_character(choice);
    const ScopedCreationConnection connection(*character);
    init_char(character);
    finalize_new_character_start_state(character);

    NewCharacter created;
    created.affect_bits = character->specials.affected_by;
    char_to_store(character, &created.stored);
    return created;
}

// The record the server saves for a character created from this seed of its random stream. The
// stream is left where creation stopped drawing.
char_file_u create_on_server_from_seed(int race, int sex, const ProfessionPoints::Split& points, unsigned int seed)
{
    clear_test_random_values();
    std::srand(seed);
    return create_on_server({ race, sex, points }).stored;
}

// Queues the results of the server's draws in order, and empties the queue when it goes out of
// scope.
class DrawScript {
public:
    DrawScript()
    {
        clear_test_random_values();
    }

    ~DrawScript()
    {
        clear_test_random_values();
    }

    DrawScript(const DrawScript&) = delete;
    DrawScript& operator=(const DrawScript&) = delete;

    // Makes the next draw, number(from, to), return result. A draw from another range returns
    // something else for most results.
    void add_integer(int result, int from, int to)
    {
        push_test_random_value((result - from + 0.5) / (to - from + 1));
    }

    // Makes the next draw, number(), return value.
    void add_unit(double value)
    {
        push_test_random_value(value);
    }

    // Ends the script with values only used_up() may draw.
    void finish()
    {
        add_integer(FIRST_LEFTOVER, 0, LEFTOVER_RANGE);
        add_integer(SECOND_LEFTOVER, 0, LEFTOVER_RANGE);
    }

    // Whether the code under test drew every scripted value and nothing more.
    static ::testing::AssertionResult used_up()
    {
        const int next_draw = number(0, LEFTOVER_RANGE);
        if (next_draw == FIRST_LEFTOVER) {
            return ::testing::AssertionSuccess();
        }
        if (next_draw == SECOND_LEFTOVER) {
            return ::testing::AssertionFailure() << "one draw too many";
        }
        return ::testing::AssertionFailure() << "the next draw gave " << next_draw;
    }

private:
    // The range and results of the two values finish() adds.
    static constexpr int LEFTOVER_RANGE = 99999;
    static constexpr int FIRST_LEFTOVER = 63704;
    static constexpr int SECOND_LEFTOVER = 21459;
};

// Six ability rolls, before they are sorted.
using StatRolls = std::array<int, 6>;

// Distinct rolls that sum to 83, so a test can tell which ability got which.
constexpr StatRolls DISTINCT_ROLLS = { 14, 18, 10, 16, 12, 13 };

// Queues the four dice that make roll, whose lowest is dropped. The lowest equals another die,
// and comes first or last by turns.
void add_stat_dice(DrawScript& script, int roll)
{
    constexpr int die_faces = 6;
    const int first = std::min(die_faces, roll - 2);
    const int second = std::min(die_faces, roll - first - 1);
    const int third = roll - first - second;
    const int lowest = std::min({ first, second, third });
    std::array<int, 4> dice = { lowest, first, second, third };
    if (roll % 2 == 0) {
        dice = { first, second, third, lowest };
    }
    for (const int die : dice) {
        script.add_integer(die, 1, die_faces);
    }
}

void add_stat_dice(DrawScript& script, const StatRolls& rolls)
{
    for (const int roll : rolls) {
        add_stat_dice(script, roll);
    }
}

// A draw among equal professions: number(0, highest) returning result.
struct TieDraw {
    // How far past the current profession the chosen one stands.
    int result;
    // One less than the number of equal professions.
    int highest;
};

// Every draw of one character creation, in the order the server makes them.
struct CreationDraws {
    // The hometown, 1 to 4.
    int hometown = 3;
    // The percentage over 85, 0 to 30, of the race's weight and height the character gets.
    int weight_percent_over_85 = 7;
    int height_percent_over_85 = 22;
    // The draws among equal professions, none for a class without ties.
    std::vector<TieDraw> tie_draws { };
    // Sets of ability rolls; the server stops at the first whose sum is in range.
    std::vector<StatRolls> ability_rolls { DISTINCT_ROLLS };
    // 0 gives one more base hit point.
    int hit_point_coin = 1;
    // The starting gold, 200 to 300.
    int gold = 257;
    // Of the mini-level draws, how many are just high enough for a base hit point; the others fall
    // just short.
    int lucky_mini_levels = 0;
};

// The mini-level draws of a creation: one for level 1 and one for each mini-level up to 141.
constexpr int MINI_LEVEL_DRAWS = 42;
// The lowest mini-level draw that gives a base hit point.
constexpr double LUCKY_DRAW = 0.98;

void add_creation_draws(DrawScript& script, const CreationDraws& draws)
{
    script.add_integer(draws.hometown, 1, 4);
    script.add_integer(draws.weight_percent_over_85, 0, 30);
    script.add_integer(draws.height_percent_over_85, 0, 30);
    for (const TieDraw& tie_draw : draws.tie_draws) {
        script.add_integer(tie_draw.result, 0, tie_draw.highest);
    }
    for (const StatRolls& rolls : draws.ability_rolls) {
        add_stat_dice(script, rolls);
    }
    script.add_integer(draws.hit_point_coin, 0, 1);
    script.add_integer(draws.gold, 200, 300);
    for (int draw = 0; draw < MINI_LEVEL_DRAWS; ++draw) {
        script.add_unit(draw < draws.lucky_mini_levels ? LUCKY_DRAW : LUCKY_DRAW - 0.000001);
    }
    script.finish();
}

// Creates a character with these draws and checks that creation made exactly them.
NewCharacter create_with_draws(const CreationChoice& choice, const CreationDraws& draws)
{
    DrawScript script;
    add_creation_draws(script, draws);
    const NewCharacter created = create_on_server(choice);
    EXPECT_TRUE(DrawScript::used_up());
    return created;
}

// The six ability names from the lowest value to the highest.
std::string abilities_from_lowest(const char_ability_data& abilities)
{
    std::vector<std::pair<int, std::string>> named_values = { { abilities.str, "str" }, { abilities.intel, "int" },
        { abilities.wil, "wil" }, { abilities.dex, "dex" }, { abilities.con, "con" }, { abilities.lea, "lea" } };
    std::sort(named_values.begin(), named_values.end());
    std::string names;
    for (const auto& [value, name] : named_values) {
        names += (names.empty() ? "" : " ") + name;
    }
    return names;
}

template <typename Values>
int count_nonzero(const Values& values)
{
    return static_cast<int>(
        std::count_if(std::begin(values), std::end(values), [](const auto& value) { return value != 0; }));
}

std::string describe_abilities(const char_ability_data& abilities)
{
    std::ostringstream text;
    text << "str " << int(abilities.str) << " int " << int(abilities.intel) << " wil " << int(abilities.wil)
         << " dex " << int(abilities.dex) << " con " << int(abilities.con) << " lea " << int(abilities.lea);
    return text.str();
}

std::string describe_levels(const char_prof_data& professions)
{
    std::ostringstream text;
    text << professions.prof_level[PROF_MAGE] << " " << professions.prof_level[PROF_CLERIC] << " "
         << professions.prof_level[PROF_RANGER] << " " << professions.prof_level[PROF_WARRIOR];
    return text.str();
}

// What the abilities, the race and the class decide in a saved character.
std::string describe_scores(const char_file_u& stored)
{
    std::ostringstream text;
    text << describe_abilities(stored.tmpabilities) << "\n"
         << "hit " << stored.tmpabilities.hit << " mana " << stored.tmpabilities.mana << " move "
         << stored.tmpabilities.move << " energy " << stored.points.ENE_regen << " willpower "
         << stored.points.willpower << " perception " << stored.specials2.rawPerception << "/"
         << stored.specials2.perception << "\n"
         << "profession levels " << describe_levels(stored.profs) << " practices "
         << stored.specials2.spells_to_learn << "\n";
    return text.str();
}

// What the race, the sex and the first draws decide in a saved character.
std::string describe_person(const char_file_u& stored)
{
    std::ostringstream text;
    text << stored.name << " " << stored.title << "\n"
         << "race " << int(stored.race) << " sex " << int(stored.sex) << " body type " << int(stored.bodytype)
         << " language " << int(stored.language) << " level " << int(stored.level) << "\n"
         << "hometown " << stored.hometown << " weight " << stored.weight << " height " << stored.height << "\n";
    return text.str();
}

// Everything about a saved character that differs between new characters, but its times.
std::string describe_start_state(const char_file_u& stored)
{
    std::ostringstream text;
    text << describe_person(stored) << describe_scores(stored) << "base hit " << stored.constabilities.hit << " gold "
         << stored.points.gold << "\n";
    return text.str();
}

// What a race decides about a new character's body.
struct RaceBody {
    // The race these values belong to.
    int race;
    // The title creation gives.
    const char* title;
    // Weight and height at 92 and 107 percent of the race's own, by sex.
    int male_weight;
    int male_height;
    int female_weight;
    int female_height;
    // The body that armour and blows use.
    int body_type;
    // The language the character speaks.
    int language;
    // The affect bits the race is born with.
    long affect_bits;
};

constexpr std::array<RaceBody, 10> RACE_BODIES = { {
    { RACE_HUMAN, "the Human", 15640, 192, 12512, 173, 1, LANG_HUMAN, 0 },
    { RACE_DWARF, "the Dwarf", 18400, 139, 14720, 125, 1, LANG_HUMAN, 0 },
    { RACE_WOOD, "the Elf", 11040, 214, 8832, 192, 1, LANG_HUMAN, AFF_MOONVISION },
    { RACE_HOBBIT, "the Hobbit", 6440, 117, 5152, 105, 1, LANG_HUMAN, 0 },
    { RACE_BEORNING, "the Beorning", 73600, 240, 58880, 216, 15, LANG_ANIMAL, AFF_INFRARED },
    { RACE_URUK, "the Uruk-hai", 14720, 181, 11776, 163, 1, LANG_ORC, AFF_INFRARED },
    { RACE_ORC, "the Orc", 8280, 128, 6624, 115, 1, LANG_ORC, AFF_INFRARED },
    { RACE_MAGUS, "the Uruk-lhuth", 14720, 181, 11776, 163, 1, LANG_ORC, AFF_INFRARED },
    { RACE_OLOGHAI, "the Olog-hai", 36800, 214, 29440, 192, 1, LANG_ORC, AFF_INFRARED },
    { RACE_HARADRIM, "the Haradrim", 15640, 192, 12512, 173, 1, LANG_ORC, AFF_MOONVISION },
} };

// The scores a race and class start with when the ability rolls are DISTINCT_ROLLS.
struct StartScores {
    // The character's race.
    int race;
    // The character's standard class.
    const char* class_name;
    // As describe_scores writes them.
    const char* scores;
};

constexpr std::array<StartScores, 30> START_SCORES = { {
    { RACE_HUMAN, "Mage",
        "str 11 int 19 wil 17 dex 14 con 13 lea 15\n"
        "hit 23 mana 69 move 113 energy 130 willpower 17 perception 30/30\n"
        "profession levels 1 0 0 0 practices 16\n" },
    { RACE_HUMAN, "Healer",
        "str 14 int 17 wil 19 dex 11 con 13 lea 15\n"
        "hit 24 mana 66 move 113 energy 115 willpower 20 perception 32/32\n"
        "profession levels 0 1 0 0 practices 16\n" },
    { RACE_HUMAN, "Wizard",
        "str 11 int 19 wil 17 dex 14 con 13 lea 15\n"
        "hit 21 mana 69 move 113 energy 130 willpower 17 perception 30/30\n"
        "profession levels 1 0 0 0 practices 16\n" },
    { RACE_DWARF, "Mage",
        "str 13 int 19 wil 15 dex 11 con 17 lea 14\n"
        "hit 25 mana 68 move 117 energy 115 willpower 15 perception 0/0\n"
        "profession levels 1 0 0 0 practices 15\n" },
    { RACE_DWARF, "Healer",
        "str 16 int 17 wil 17 dex 8 con 17 lea 14\n"
        "hit 27 mana 65 move 117 energy 100 willpower 18 perception 2/2\n"
        "profession levels 0 1 0 0 practices 15\n" },
    { RACE_DWARF, "Wizard",
        "str 13 int 19 wil 15 dex 11 con 17 lea 14\n"
        "hit 24 mana 68 move 117 energy 115 willpower 15 perception 0/0\n"
        "profession levels 1 0 0 0 practices 15\n" },
    { RACE_WOOD, "Mage",
        "str 10 int 20 wil 17 dex 16 con 11 lea 15\n"
        "hit 21 mana 70 move 126 energy 140 willpower 17 perception 50/50\n"
        "profession levels 1 0 0 0 practices 16\n" },
    { RACE_WOOD, "Healer",
        "str 13 int 18 wil 19 dex 13 con 11 lea 15\n"
        "hit 23 mana 67 move 126 energy 125 willpower 20 perception 52/52\n"
        "profession levels 0 1 0 0 practices 16\n" },
    { RACE_WOOD, "Wizard",
        "str 10 int 20 wil 17 dex 16 con 11 lea 15\n"
        "hit 20 mana 70 move 126 energy 140 willpower 17 perception 50/50\n"
        "profession levels 1 0 0 0 practices 16\n" },
    { RACE_HOBBIT, "Mage",
        "str 8 int 18 wil 17 dex 16 con 15 lea 15\n"
        "hit 24 mana 68 move 115 energy 140 willpower 17 perception 30/30\n"
        "profession levels 1 0 0 0 practices 16\n" },
    { RACE_HOBBIT, "Healer",
        "str 11 int 16 wil 19 dex 13 con 15 lea 15\n"
        "hit 26 mana 65 move 115 energy 125 willpower 20 perception 32/32\n"
        "profession levels 0 1 0 0 practices 16\n" },
    { RACE_HOBBIT, "Wizard",
        "str 8 int 18 wil 17 dex 16 con 15 lea 15\n"
        "hit 22 mana 68 move 115 energy 140 willpower 17 perception 30/30\n"
        "profession levels 1 0 0 0 practices 16\n" },
    { RACE_BEORNING, "Mage",
        "str 15 int 15 wil 15 dex 14 con 17 lea 13\n"
        "hit 25 mana 64 move 167 energy 130 willpower 15 perception 30/30\n"
        "profession levels 1 0 0 0 practices 15\n" },
    { RACE_BEORNING, "Healer",
        "str 18 int 13 wil 17 dex 11 con 17 lea 13\n"
        "hit 27 mana 61 move 167 energy 115 willpower 18 perception 32/32\n"
        "profession levels 0 1 0 0 practices 15\n" },
    { RACE_BEORNING, "Wizard",
        "str 15 int 15 wil 15 dex 14 con 17 lea 13\n"
        "hit 24 mana 64 move 167 energy 130 willpower 15 perception 30/30\n"
        "profession levels 1 0 0 0 practices 15\n" },
    { RACE_URUK, "Mage",
        "str 11 int 15 wil 14 dex 14 con 15 lea 12\n"
        "hit 24 mana 64 move 115 energy 130 willpower 14 perception 30/30\n"
        "profession levels 1 0 0 0 practices 15\n" },
    { RACE_URUK, "Healer",
        "str 14 int 13 wil 16 dex 11 con 15 lea 12\n"
        "hit 26 mana 61 move 115 energy 115 willpower 17 perception 32/32\n"
        "profession levels 0 1 0 0 practices 15\n" },
    { RACE_URUK, "Wizard",
        "str 11 int 15 wil 14 dex 14 con 15 lea 12\n"
        "hit 22 mana 64 move 115 energy 130 willpower 14 perception 30/30\n"
        "profession levels 1 0 0 0 practices 15\n" },
    { RACE_ORC, "Mage",
        "str 10 int 16 wil 14 dex 13 con 12 lea 10\n"
        "hit 21 mana 63 move 112 energy 125 willpower 14 perception 10/10\n"
        "profession levels 0 0 0 0 practices 15\n" },
    { RACE_ORC, "Healer",
        "str 13 int 14 wil 16 dex 10 con 12 lea 10\n"
        "hit 22 mana 62 move 112 energy 110 willpower 17 perception 12/12\n"
        "profession levels 0 1 0 0 practices 15\n" },
    { RACE_ORC, "Wizard",
        "str 10 int 16 wil 14 dex 13 con 12 lea 10\n"
        "hit 20 mana 65 move 112 energy 125 willpower 14 perception 10/10\n"
        "profession levels 1 0 0 0 practices 15\n" },
    { RACE_MAGUS, "Mage",
        "str 10 int 18 wil 14 dex 14 con 14 lea 13\n"
        "hit 24 mana 67 move 114 energy 130 willpower 14 perception 30/30\n"
        "profession levels 1 0 0 0 practices 15\n" },
    { RACE_MAGUS, "Healer",
        "str 13 int 16 wil 16 dex 11 con 14 lea 13\n"
        "hit 25 mana 64 move 114 energy 115 willpower 17 perception 32/32\n"
        "profession levels 0 1 0 0 practices 15\n" },
    { RACE_MAGUS, "Wizard",
        "str 10 int 18 wil 14 dex 14 con 14 lea 13\n"
        "hit 22 mana 67 move 114 energy 130 willpower 14 perception 30/30\n"
        "profession levels 1 0 0 0 practices 15\n" },
    { RACE_OLOGHAI, "Mage",
        "str 15 int 15 wil 13 dex 11 con 17 lea 12\n"
        "hit 25 mana 63 move 117 energy 115 willpower 13 perception 30/30\n"
        "profession levels 1 0 0 0 practices 15\n" },
    { RACE_OLOGHAI, "Healer",
        "str 18 int 13 wil 15 dex 8 con 17 lea 12\n"
        "hit 27 mana 60 move 117 energy 100 willpower 16 perception 32/32\n"
        "profession levels 0 1 0 0 practices 15\n" },
    { RACE_OLOGHAI, "Wizard",
        "str 15 int 15 wil 13 dex 11 con 17 lea 12\n"
        "hit 24 mana 63 move 117 energy 115 willpower 13 perception 30/30\n"
        "profession levels 1 0 0 0 practices 15\n" },
    { RACE_HARADRIM, "Mage",
        "str 11 int 17 wil 15 dex 16 con 13 lea 12\n"
        "hit 23 mana 66 move 113 energy 140 willpower 15 perception 30/30\n"
        "profession levels 1 0 0 0 practices 15\n" },
    { RACE_HARADRIM, "Healer",
        "str 14 int 15 wil 17 dex 13 con 13 lea 12\n"
        "hit 24 mana 63 move 113 energy 125 willpower 18 perception 32/32\n"
        "profession levels 0 1 0 0 practices 15\n" },
    { RACE_HARADRIM, "Wizard",
        "str 11 int 17 wil 15 dex 16 con 13 lea 12\n"
        "hit 21 mana 66 move 113 energy 140 willpower 15 perception 30/30\n"
        "profession levels 1 0 0 0 practices 15\n" },
} };

// Checks every field that holds the same value for every new character.
void expect_fixed_start_values(const char_file_u& stored)
{
    EXPECT_EQ(stored.level, 1);
    EXPECT_EQ(stored.prof, 0);
    EXPECT_STREQ(stored.name, std::string(CHARACTER_NAME).c_str());
    EXPECT_STREQ(stored.description, "");
    EXPECT_EQ(count_nonzero(stored.talks), 0);
    EXPECT_EQ(count_nonzero(stored.skills), 0);
    for (const affected_type& affect : stored.affected) {
        EXPECT_EQ(affect.type, 0);
    }

    EXPECT_EQ(stored.player_index, 0);
    EXPECT_STREQ(stored.host, "");
    EXPECT_STREQ(stored.pwd, "");

    EXPECT_EQ(describe_abilities(stored.constabilities), describe_abilities(stored.tmpabilities));
    EXPECT_EQ(stored.constabilities.mana, 40);
    EXPECT_EQ(stored.constabilities.move, 80);

    const char_point_data& points = stored.points;
    EXPECT_EQ(count_nonzero(points.bodypart_hit), 0);
    EXPECT_EQ(points.exp, 3000);
    EXPECT_EQ(points.spirit, 9);
    for (const int bonus : { points.mana_regen, points.health_regen, points.move_regen, int(points.OB),
             int(points.damage), int(points.parry), int(points.dodge), int(points.encumb), int(points.spell_pen),
             int(points.spell_power) }) {
        EXPECT_EQ(bonus, 0);
    }

    const char_special2_data& specials = stored.specials2;
    EXPECT_EQ(specials.idnum, NEW_IDNUM);
    EXPECT_EQ(specials.load_room, login_tests::LOAD_ROOM_VNUM);
    EXPECT_EQ(specials.pref,
        PRF_SPAM | PRF_NARRATE | PRF_CHAT | PRF_WIZ | PRF_SING | PRF_PROMPT | PRF_ECHO | PRF_SPINNER | PRF_MSDP
            | PRF_MSDP_STANDARD);
    EXPECT_EQ(specials.conditions[DRUNK], 0);
    EXPECT_EQ(specials.conditions[FULL], 48);
    EXPECT_EQ(specials.conditions[THIRST], 48);
    EXPECT_EQ(specials.mini_level, 141);
    EXPECT_EQ(specials.max_mini_level, 141);
    EXPECT_EQ(specials.tactics, TACTICS_NORMAL);
    EXPECT_EQ(specials.shooting, SHOOTING_NORMAL);
    EXPECT_EQ(specials.casting, CASTING_NORMAL);
    for (const long unset_value : { long(specials.act), long(specials.alignment), long(specials.wimp_level),
             long(specials.freeze_level), long(specials.bad_pws), long(specials.saving_throw), long(specials.morale),
             long(specials.owner), long(specials.rerolls), long(specials.leg_encumb), long(specials.rp_flag),
             long(specials.retiredon), long(specials.hide_flags), specials.will_teach, long(specials.two_handed) }) {
        EXPECT_EQ(unset_value, 0);
    }

    const char_prof_data& professions = stored.profs;
    EXPECT_EQ(professions.prof_level[PROF_GENERAL], 0);
    EXPECT_EQ(professions.specialization, game_types::PS_None);
    EXPECT_EQ(professions.color_mask, 0);
    EXPECT_EQ(count_nonzero(professions.prof_exp), 0);
    EXPECT_EQ(count_nonzero(professions.specializations), 0);
    EXPECT_EQ(count_nonzero(professions.colors), 0);
    for (const color_slot_data& colour : professions.color_settings) {
        EXPECT_EQ(colour.foreground.mode, COLOR_VALUE_DEFAULT);
        EXPECT_EQ(colour.background.mode, COLOR_VALUE_DEFAULT);
    }
}

// A mage whose mystic, ranger and warrior points all differ, so no draw settles a tie.
CreationChoice human_wizard()
{
    return { RACE_HUMAN, SEX_MALE, class_points("Wizard") };
}

// The ability order creation gives points when the ability rolls are DISTINCT_ROLLS and equal
// professions draw tie_draws. The character is a Human, whose abilities have no race modifiers.
std::string ability_order(const ProfessionPoints::Split& points, std::vector<TieDraw> tie_draws)
{
    CreationDraws draws;
    draws.tie_draws = std::move(tie_draws);
    const NewCharacter created = create_with_draws({ RACE_HUMAN, SEX_MALE, points }, draws);
    return abilities_from_lowest(created.stored.constabilities);
}

// A character at level, with the points and profession levels of a trained warrior, for
// recalc_abilities.
owned_character make_trained_warrior(int race, int level)
{
    owned_character character = make_chosen_character({ race, SEX_MALE, class_points("Warrior") });
    GET_BODYTYPE(character) = 1;
    GET_LEVEL(character) = level;
    GET_MINI_LEVEL(character) = level * 100;
    SET_PROF_LEVEL(PROF_MAGE, character, 3);
    SET_PROF_LEVEL(PROF_RANGER, character, 5);
    character->constabilities.hit = 30;
    character->constabilities.mana = 40;
    character->constabilities.move = 80;
    character->tmpabilities.intel = 12;
    character->tmpabilities.wil = 9;
    character->tmpabilities.dex = 15;
    character->tmpabilities.con = 14;
    return character;
}

// A character created from a fixed seed of the server's random stream.
struct SeededCharacter {
    // The race, sex and standard class chosen for the character.
    int race;
    int sex;
    const char* class_name;
    // The seed std::srand() gets just before creation.
    unsigned int seed;
    // What std::rand() returns after creation, which shows how many values creation drew.
    int next_random_value;
    // As describe_start_state writes it.
    const char* start_state;
};

// One character per race, each with another standard class.
constexpr std::array<SeededCharacter, 10> SEEDED_CHARACTERS = { {
    { RACE_HUMAN, SEX_MALE, "Mystic", 1001, 1030928416,
        "Aragorn the Human\n"
        "race 1 sex 1 body type 1 language 122 level 1\n"
        "hometown 1 weight 19550 height 160\n"
        "str 14 int 18 wil 18 dex 9 con 13 lea 15\n"
        "hit 26 mana 67 move 113 energy 105 willpower 19 perception 32/32\n"
        "profession levels 0 1 0 0 practices 16\n"
        "base hit 12 gold 258\n" },
    { RACE_DWARF, SEX_FEMALE, "Warrior", 1002, 1746530863,
        "Aragorn the Dwarf\n"
        "race 2 sex 2 body type 1 language 122 level 1\n"
        "hometown 3 weight 17920 height 100\n"
        "str 19 int 11 wil 12 dex 14 con 21 lea 11\n"
        "hit 39 mana 57 move 121 energy 130 willpower 12 perception 0/0\n"
        "profession levels 0 0 0 1 practices 15\n"
        "base hit 13 gold 267\n" },
    { RACE_WOOD, SEX_MALE, "Ranger", 1003, 1509167787,
        "Aragorn the Elf\n"
        "race 3 sex 1 body type 1 language 122 level 1\n"
        "hometown 1 weight 13800 height 200\n"
        "str 16 int 15 wil 9 dex 20 con 15 lea 14\n"
        "hit 30 mana 59 move 131 energy 160 willpower 9 perception 50/50\n"
        "profession levels 0 0 1 0 practices 15\n"
        "base hit 11 gold 215\n" },
    { RACE_HOBBIT, SEX_FEMALE, "Healer", 1004, 1957370570,
        "Aragorn the Hobbit\n"
        "race 4 sex 2 body type 1 language 122 level 1\n"
        "hometown 1 weight 6216 height 112\n"
        "str 11 int 14 wil 15 dex 16 con 16 lea 15\n"
        "hit 27 mana 61 move 116 energy 140 willpower 16 perception 32/32\n"
        "profession levels 0 1 0 0 practices 16\n"
        "base hit 11 gold 221\n" },
    { RACE_BEORNING, SEX_MALE, "Barbarian", 1005, 1473674695,
        "Aragorn the Beorning\n"
        "race 6 sex 1 body type 15 language 121 level 1\n"
        "hometown 2 weight 84000 height 245\n"
        "str 22 int 5 wil 12 dex 16 con 20 lea 12\n"
        "hit 38 mana 51 move 170 energy 140 willpower 12 perception 30/30\n"
        "profession levels 0 0 0 1 practices 15\n"
        "base hit 11 gold 223\n" },
    { RACE_URUK, SEX_FEMALE, "Mage", 1006, 738446778,
        "Aragorn the Uruk-hai\n"
        "race 11 sex 2 body type 1 language 123 level 1\n"
        "hometown 3 weight 13184 height 146\n"
        "str 11 int 13 wil 13 dex 14 con 15 lea 12\n"
        "hit 25 mana 61 move 115 energy 130 willpower 13 perception 30/30\n"
        "profession levels 1 0 0 0 practices 15\n"
        "base hit 11 gold 206\n" },
    { RACE_ORC, SEX_MALE, "Adventurer", 1007, 1710403329,
        "Aragorn the Orc\n"
        "race 13 sex 1 body type 1 language 123 level 1\n"
        "hometown 1 weight 8010 height 106\n"
        "str 16 int 13 wil 11 dex 10 con 12 lea 10\n"
        "hit 25 mana 58 move 112 energy 110 willpower 11 perception 10/10\n"
        "profession levels 0 0 0 0 practices 15\n"
        "base hit 12 gold 288\n" },
    { RACE_MAGUS, SEX_FEMALE, "Conjurer", 1008, 1724226705,
        "Aragorn the Uruk-lhuth\n"
        "race 15 sex 2 body type 1 language 123 level 1\n"
        "hometown 2 weight 12800 height 172\n"
        "str 13 int 15 wil 11 dex 14 con 15 lea 12\n"
        "hit 27 mana 62 move 115 energy 130 willpower 12 perception 32/32\n"
        "profession levels 1 1 0 0 practices 15\n"
        "base hit 12 gold 279\n" },
    { RACE_OLOGHAI, SEX_MALE, "Swashbuckler", 1009, 1638240727,
        "Aragorn the Olog-hai\n"
        "race 17 sex 1 body type 1 language 123 level 1\n"
        "hometown 4 weight 39200 height 172\n"
        "str 21 int 7 wil 11 dex 13 con 19 lea 10\n"
        "hit 36 mana 52 move 120 energy 125 willpower 11 perception 30/30\n"
        "profession levels 0 0 1 1 practices 15\n"
        "base hit 12 gold 285\n" },
    { RACE_HARADRIM, SEX_FEMALE, "Wizard", 1010, 1696062709,
        "Aragorn the Haradrim\n"
        "race 18 sex 2 body type 1 language 123 level 1\n"
        "hometown 4 weight 14144 height 173\n"
        "str 10 int 16 wil 15 dex 17 con 13 lea 13\n"
        "hit 22 mana 65 move 113 energy 145 willpower 15 perception 30/30\n"
        "profession levels 1 0 0 0 practices 15\n"
        "base hit 11 gold 222\n" },
} };

// Gives the process random stream a fresh seed drawn from itself when it goes out of scope, so a
// test that seeds the stream does not fix what later tests draw.
class ScopedRandomStream {
public:
    ScopedRandomStream()
        : restore_seed(static_cast<unsigned int>(std::rand()))
    {
    }

    ~ScopedRandomStream()
    {
        std::srand(restore_seed);
    }

    ScopedRandomStream(const ScopedRandomStream&) = delete;
    ScopedRandomStream& operator=(const ScopedRandomStream&) = delete;

private:
    // The seed the stream gets at the end of the scope.
    unsigned int restore_seed;
};

// Whether std::rand() is glibc's. The seeded records depend on that generator: the C++ standard
// leaves the sequence open, so they can only be compared where it is the server's.
bool random_stream_is_glibc()
{
    constexpr int first_glibc_value_after_seed_1 = 1804289383;
    const ScopedRandomStream random_stream;
    std::srand(1);
    return std::rand() == first_glibc_value_after_seed_1;
}

// Hit, mana and move as one line.
std::string describe_pools(const char_ability_data& abilities)
{
    return std::to_string(abilities.hit) + " " + std::to_string(abilities.mana) + " " + std::to_string(abilities.move);
}

// The rolls of one roll_abilities call on a level 0 character, as its base abilities.
char_ability_data roll_on_server(int race, const ProfessionPoints::Split& points, int lowest_sum, int highest_sum,
    const std::vector<StatRolls>& ability_rolls)
{
    DrawScript script;
    for (const StatRolls& rolls : ability_rolls) {
        add_stat_dice(script, rolls);
    }
    script.finish();
    const owned_character character = make_chosen_character({ race, SEX_MALE, points });
    roll_abilities(character, lowest_sum, highest_sum);
    EXPECT_TRUE(DrawScript::used_up());
    return character->constabilities;
}

// The first player ever, created on an account that does not list the character yet, for whom the
// server writes no exploits.
class FirstPlayerTest : public ::testing::Test {
protected:
    void SetUp() override
    {
        std::string error_message;
        ASSERT_TRUE(account::create_account(".", login_tests::ACCOUNT_NAME, login_tests::ACCOUNT_EMAIL,
            login_tests::ACCOUNT_PASSWORD, login_tests::ACCOUNT_CREATED_AT, nullptr, &error_message))
            << error_message;
    }

    // Creates a Beorning warrior while the player table holds nobody else.
    static char_file_u create_first_player()
    {
        return create_on_server({ RACE_BEORNING, SEX_FEMALE, class_points("Warrior") }, TABLE_TOP_FOR_FIRST_PLAYER)
            .stored;
    }

    // Where the account is stored.
    rots_tests::TemporaryWorkingDirectory working_directory;
};

} // namespace

TEST(NewCharacterDraws, AClassWithoutTiesDrawsNothingBetweenTheHeightAndTheAbilities)
{
    const NewCharacter created = create_with_draws(human_wizard(), { });
    EXPECT_EQ(created.stored.hometown, 3);
    EXPECT_EQ(created.stored.weight, 15640);
    EXPECT_EQ(created.stored.height, 192);
    EXPECT_EQ(created.stored.points.gold, 257);
    EXPECT_EQ(created.stored.constabilities.hit, 10);
    EXPECT_EQ(describe_abilities(created.stored.constabilities), "str 11 int 19 wil 17 dex 14 con 13 lea 15");
}

TEST(NewCharacterDraws, EachDrawReachesTheLowEndOfItsRange)
{
    CreationDraws draws;
    draws.hometown = 1;
    draws.weight_percent_over_85 = 0;
    draws.height_percent_over_85 = 0;
    draws.hit_point_coin = 0;
    draws.gold = 200;
    const NewCharacter created = create_with_draws(human_wizard(), draws);
    EXPECT_EQ(created.stored.hometown, 1);
    EXPECT_EQ(created.stored.weight, 14450);
    EXPECT_EQ(created.stored.height, 153);
    EXPECT_EQ(created.stored.points.gold, 200);
    EXPECT_EQ(created.stored.constabilities.hit, 11);
}

TEST(NewCharacterDraws, EachDrawReachesTheHighEndOfItsRange)
{
    CreationDraws draws;
    draws.hometown = 4;
    draws.weight_percent_over_85 = 30;
    draws.height_percent_over_85 = 30;
    draws.hit_point_coin = 1;
    draws.gold = 300;
    const NewCharacter created = create_with_draws(human_wizard(), draws);
    EXPECT_EQ(created.stored.hometown, 4);
    EXPECT_EQ(created.stored.weight, 19550);
    EXPECT_EQ(created.stored.height, 207);
    EXPECT_EQ(created.stored.points.gold, 300);
    EXPECT_EQ(created.stored.constabilities.hit, 10);
}

// The smallest and largest random values show both ends of every range, which the middle values
// DrawScript queues do not.
TEST(NewCharacterDraws, TheRangesHoldForTheSmallestAndLargestRandomValues)
{
    constexpr double smallest = 0.0;
    constexpr double largest = 0.999999;
    // Dice showing only ones and sixes that sum to 83: 18, 18, 18, 13, 13 and 3.
    constexpr std::string_view dice = "666666666666661166111111";
    for (const double value : { smallest, largest }) {
        DrawScript script;
        for (int draw = 0; draw < 3; ++draw) {
            script.add_unit(value);
        }
        // The Conjurer's mage and mystic points tie.
        script.add_unit(value);
        for (const char die : dice) {
            script.add_unit(die == '6' ? largest : smallest);
        }
        script.add_unit(value);
        script.add_unit(value);
        for (int draw = 0; draw < MINI_LEVEL_DRAWS; ++draw) {
            script.add_unit(value);
        }
        script.finish();

        const NewCharacter created = create_on_server({ RACE_HUMAN, SEX_MALE, class_points("Conjurer") });
        EXPECT_TRUE(DrawScript::used_up());
        const bool is_smallest = value == smallest;
        EXPECT_EQ(created.stored.hometown, is_smallest ? 1 : 4);
        EXPECT_EQ(created.stored.weight, is_smallest ? 14450 : 19550);
        EXPECT_EQ(created.stored.height, is_smallest ? 153 : 207);
        EXPECT_EQ(created.stored.points.gold, is_smallest ? 200 : 300);
        EXPECT_EQ(created.stored.constabilities.hit, is_smallest ? 11 : 10 + MINI_LEVEL_DRAWS);
        EXPECT_EQ(describe_abilities(created.stored.constabilities), "str 14 int 19 wil 19 dex 4 con 14 lea 19");
    }
}

TEST(NewCharacterDraws, EachLuckyMiniLevelGivesOneBaseHitPoint)
{
    for (const int lucky_mini_levels : { 1, 5, MINI_LEVEL_DRAWS }) {
        CreationDraws draws;
        draws.lucky_mini_levels = lucky_mini_levels;
        const NewCharacter created = create_with_draws(human_wizard(), draws);
        EXPECT_EQ(created.stored.constabilities.hit, 10 + lucky_mini_levels);
    }
}

TEST(NewCharacterDraws, AbilityRollsRepeatUntilTheirSumIsFrom80To85)
{
    constexpr StatRolls sum_of_79 = { 18, 18, 18, 10, 8, 7 };
    constexpr StatRolls sum_of_80 = { 18, 18, 18, 10, 9, 7 };
    constexpr StatRolls sum_of_85 = { 8, 11, 12, 18, 18, 18 };
    constexpr StatRolls sum_of_86 = { 9, 11, 12, 18, 18, 18 };

    CreationDraws draws;
    draws.ability_rolls = { sum_of_79, sum_of_86, sum_of_80 };
    NewCharacter created = create_with_draws(human_wizard(), draws);
    EXPECT_EQ(describe_abilities(created.stored.constabilities), "str 8 int 19 wil 19 dex 11 con 10 lea 19");
    EXPECT_EQ(created.stored.points.gold, 257);

    draws.ability_rolls = { sum_of_86, sum_of_85 };
    created = create_with_draws(human_wizard(), draws);
    EXPECT_EQ(describe_abilities(created.stored.constabilities), "str 9 int 19 wil 19 dex 13 con 12 lea 19");
}

// A second set of ability rolls repeats only the dice, not the draws among equal professions.
TEST(NewCharacterDraws, RepeatedAbilityRollsDoNotRepeatTheTieDraw)
{
    constexpr StatRolls sum_of_79 = { 18, 18, 18, 10, 8, 7 };
    CreationDraws draws;
    draws.tie_draws = { { 1, 1 } };
    draws.ability_rolls = { sum_of_79, DISTINCT_ROLLS };
    const NewCharacter created = create_with_draws({ RACE_HUMAN, SEX_MALE, class_points("Conjurer") }, draws);
    EXPECT_EQ(abilities_from_lowest(created.stored.constabilities), "dex con str lea wil int");
}

TEST(NewCharacterAbilityOrder, FollowsTheProfessionsFromFewestPointsToMost)
{
    EXPECT_EQ(ability_order(class_points("Wizard"), { }), "str con dex lea wil int");
    EXPECT_EQ(ability_order(class_points("Mage"), { }), "str con dex lea wil int");
    EXPECT_EQ(ability_order(class_points("Healer"), { }), "dex con str lea int wil");
    EXPECT_EQ(ability_order(class_points("Mystic"), { }), "dex con str lea int wil");
    EXPECT_EQ(ability_order(class_points("Ranger"), { }), "wil lea int con str dex");
    EXPECT_EQ(ability_order(class_points("Warrior"), { }), "int lea wil con dex str");
    EXPECT_EQ(ability_order(class_points("Barbarian"), { }), "int lea wil con dex str");
}

TEST(NewCharacterAbilityOrder, ATwoWayTieDrawsOnce)
{
    const ProfessionPoints::Split conjurer = class_points("Conjurer");
    EXPECT_EQ(ability_order(conjurer, { { 0, 1 } }), "dex con str lea int wil");
    EXPECT_EQ(ability_order(conjurer, { { 1, 1 } }), "dex con str lea wil int");

    const ProfessionPoints::Split swashbuckler = class_points("Swashbuckler");
    EXPECT_EQ(ability_order(swashbuckler, { { 0, 1 } }), "int lea wil con dex str");
    EXPECT_EQ(ability_order(swashbuckler, { { 1, 1 } }), "int lea wil con str dex");
}

TEST(NewCharacterAbilityOrder, TwoTiesDrawOnceEachTheLowerPairFirst)
{
    // Ranger and mystic tie for fewest points, warrior and mage for most.
    const ProfessionPoints::Split points = make_split(25, 9, 9, 25);
    EXPECT_EQ(ability_order(points, { { 0, 1 }, { 0, 1 } }), "wil con dex lea int str");
    EXPECT_EQ(ability_order(points, { { 1, 1 }, { 0, 1 } }), "dex con wil lea int str");
    EXPECT_EQ(ability_order(points, { { 0, 1 }, { 1, 1 } }), "wil con dex lea str int");
}

// std::sort leaves the order of equal elements open. These orders show that libstdc++ keeps mage,
// mystic, ranger, warrior among equals before the draws swap them.
TEST(NewCharacterAbilityOrder, AThreeWayTieDrawsFromThreeThenFromTwo)
{
    const ProfessionPoints::Split adventurer = class_points("Adventurer");
    EXPECT_EQ(ability_order(adventurer, { { 0, 2 }, { 0, 1 } }), "int lea wil con dex str");
    EXPECT_EQ(ability_order(adventurer, { { 0, 2 }, { 1, 1 } }), "int lea dex con wil str");
    EXPECT_EQ(ability_order(adventurer, { { 1, 2 }, { 0, 1 } }), "wil lea int con dex str");
    EXPECT_EQ(ability_order(adventurer, { { 1, 2 }, { 1, 1 } }), "wil lea dex con int str");
    EXPECT_EQ(ability_order(adventurer, { { 2, 2 }, { 0, 1 } }), "dex lea wil con int str");
    EXPECT_EQ(ability_order(adventurer, { { 2, 2 }, { 1, 1 } }), "dex lea int con wil str");
}

TEST(NewCharacterAbilityOrder, AFourWayTieDrawsFromFourThenThreeThenTwo)
{
    // One order for each result of the three draws, the first draw changing slowest.
    const std::array<const char*, 24> expected_orders = { {
        "int con wil lea dex str",
        "int con wil lea str dex",
        "int con dex lea wil str",
        "int con dex lea str wil",
        "int con str lea dex wil",
        "int con str lea wil dex",
        "wil con int lea dex str",
        "wil con int lea str dex",
        "wil con dex lea int str",
        "wil con dex lea str int",
        "wil con str lea dex int",
        "wil con str lea int dex",
        "dex con wil lea int str",
        "dex con wil lea str int",
        "dex con int lea wil str",
        "dex con int lea str wil",
        "dex con str lea int wil",
        "dex con str lea wil int",
        "str con wil lea dex int",
        "str con wil lea int dex",
        "str con dex lea wil int",
        "str con dex lea int wil",
        "str con int lea dex wil",
        "str con int lea wil dex",
    } };
    const ProfessionPoints::Split equal_points = make_split(37, 37, 37, 37);
    std::size_t order_index = 0;
    for (int first = 0; first <= 3; ++first) {
        for (int second = 0; second <= 2; ++second) {
            for (int third = 0; third <= 1; ++third) {
                EXPECT_EQ(ability_order(equal_points, { { first, 3 }, { second, 2 }, { third, 1 } }),
                    expected_orders[order_index])
                    << first << second << third;
                ++order_index;
            }
        }
    }
}

// Ties compare the race's scaled points: an Uruk's 16 mage points count as much as 9 of any other
// profession, so classes that tie for others do not for an Uruk, and the reverse.
TEST(NewCharacterAbilityOrder, AnUruksMagePenaltyMovesTheTies)
{
    const NewCharacter uruk_conjurer = create_with_draws({ RACE_URUK, SEX_MALE, class_points("Conjurer") }, { });
    EXPECT_EQ(describe_levels(uruk_conjurer.stored.profs), "0 1 0 0");

    for (const char* class_name : { "Mystic", "Ranger", "Adventurer" }) {
        CreationDraws one_tie;
        one_tie.tie_draws = { { 1, 1 } };
        SCOPED_TRACE(class_name);
        create_with_draws({ RACE_URUK, SEX_MALE, class_points(class_name) }, one_tie);
    }
    // With the tie drawn the other way, the Mystic's intelligence and strength trade places.
    CreationDraws strength_first;
    strength_first.tie_draws = { { 1, 1 } };
    CreationDraws intelligence_first;
    intelligence_first.tie_draws = { { 0, 1 } };
    const CreationChoice uruk_mystic { RACE_URUK, SEX_MALE, class_points("Mystic") };
    EXPECT_EQ(describe_abilities(create_with_draws(uruk_mystic, intelligence_first).stored.constabilities),
        "str 17 int 10 wil 16 dex 11 con 15 lea 12");
    EXPECT_EQ(describe_abilities(create_with_draws(uruk_mystic, strength_first).stored.constabilities),
        "str 14 int 13 wil 16 dex 11 con 15 lea 12");
}

// Three points of warrior, two of ranger and one of mystic count the same towards hit points; from
// 225 of them up, learning gets the lower roll and constitution the higher.
TEST(NewCharacterAbilityOrder, ConstitutionBeatsLearningFrom225HitPointPoints)
{
    EXPECT_EQ(ability_order(make_split(5, 0, 1, 74), { }), "wil con dex lea int str") << "224 points";
    EXPECT_EQ(ability_order(make_split(5, 0, 3, 73), { }), "wil lea dex con int str") << "225 points";
    EXPECT_EQ(ability_order(make_split(5, 4, 1, 73), { }), "dex lea wil con int str") << "225 points";
}

TEST(NewCharacterStart, EveryRaceAndSexGetsItsBody)
{
    for (const RaceBody& body : RACE_BODIES) {
        for (const int sex : { SEX_MALE, SEX_FEMALE }) {
            const std::string trace = std::string(body.title) + " sex " + std::to_string(sex);
            SCOPED_TRACE(trace);
            const NewCharacter created = create_with_draws({ body.race, sex, class_points("Wizard") }, { });
            EXPECT_EQ(created.stored.race, body.race);
            EXPECT_EQ(created.stored.sex, sex);
            EXPECT_STREQ(created.stored.title, body.title);
            EXPECT_EQ(created.stored.weight, sex == SEX_MALE ? body.male_weight : body.female_weight);
            EXPECT_EQ(created.stored.height, sex == SEX_MALE ? body.male_height : body.female_height);
            EXPECT_EQ(created.stored.bodytype, body.body_type);
            EXPECT_EQ(created.stored.language, body.language);
            EXPECT_EQ(created.affect_bits, body.affect_bits);
        }
    }
}

TEST(NewCharacterStart, EveryRaceAndSexGetsItsScores)
{
    for (const StartScores& start : START_SCORES) {
        for (const int sex : { SEX_MALE, SEX_FEMALE }) {
            const std::string trace = "race " + std::to_string(start.race) + " " + start.class_name + " sex "
                + std::to_string(sex);
            SCOPED_TRACE(trace);
            const ProfessionPoints::Split points = class_points(start.class_name);
            const NewCharacter created = create_with_draws({ start.race, sex, points }, { });
            EXPECT_EQ(describe_scores(created.stored), start.scores);
            EXPECT_EQ(created.stored.constabilities.hit, 10);
            EXPECT_EQ(created.stored.points.gold, 257);
            EXPECT_TRUE(std::equal(points.begin(), points.end(), std::begin(created.stored.profs.prof_coof)));
            expect_fixed_start_values(created.stored);
        }
    }
}

TEST(NewCharacterStart, TheTimesComeFromTheClock)
{
    clear_test_random_values();
    const std::time_t before = std::time(nullptr);
    const NewCharacter created = create_on_server(human_wizard());
    const std::time_t after = std::time(nullptr);
    EXPECT_GE(created.stored.birth, before);
    EXPECT_LE(created.stored.birth, after);
    EXPECT_GE(created.stored.last_logon, created.stored.birth);
    EXPECT_LE(created.stored.last_logon, after);
    EXPECT_GE(created.stored.played, 0);
    EXPECT_LE(created.stored.played, after - before);
}

// The records another implementation must match seed for seed.
TEST(NewCharacterStart, SeededCharactersMatchTheirRecords)
{
    if (!random_stream_is_glibc()) {
        GTEST_SKIP() << "std::rand() is not glibc's, so the recorded characters do not apply.";
    }
    const ScopedRandomStream random_stream;
    for (const SeededCharacter& seeded : SEEDED_CHARACTERS) {
        const std::string trace = "seed " + std::to_string(seeded.seed) + " " + seeded.class_name;
        SCOPED_TRACE(trace);
        const char_file_u stored
            = create_on_server_from_seed(seeded.race, seeded.sex, class_points(seeded.class_name), seeded.seed);
        EXPECT_EQ(std::rand(), seeded.next_random_value);
        EXPECT_EQ(describe_start_state(stored), seeded.start_state);
        expect_fixed_start_values(stored);
    }
}

TEST(NewCharacterFinalize, LeavesNoCharacterAndACharacterWithALevelAlone)
{
    DrawScript script;
    script.finish();
    const login_tests::ScopedTestRooms test_rooms;
    const ScopedStartRooms start_rooms(RACE_HUMAN);
    const owned_character character = make_chosen_character(human_wizard());
    GET_LEVEL(character) = 1;
    character->specials2.load_room = 77;

    finalize_new_character_start_state(nullptr);
    finalize_new_character_start_state(character);

    EXPECT_EQ(GET_EXP(character), 0);
    EXPECT_EQ(GET_GOLD(character), 0);
    EXPECT_EQ(character->specials2.load_room, 77);
    EXPECT_TRUE(DrawScript::used_up());
}

TEST(NewCharacterFinalize, KeepsTheLoadRoomWhenTheStartRoomIsNotInTheWorld)
{
    clear_test_random_values();
    const login_tests::ScopedTestRooms test_rooms;
    const ScopedStartRooms start_rooms(RACE_HUMAN);
    const rots_tests::ScopedGlobal<int> table_top(top_of_p_table, TABLE_TOP_WITH_OTHER_PLAYERS);
    const rots_tests::ScopedGlobal<descriptor_data*> no_connections(descriptor_list, nullptr);
    for (const int start_room : { -1, top_of_world + 1 }) {
        const rots_tests::ScopedGlobal<int> missing_start_room(r_mortal_start_room[RACE_HUMAN], start_room);
        const owned_character character = make_chosen_character(human_wizard());
        const ScopedCreationConnection connection(*character);
        character->specials2.load_room = 77;
        finalize_new_character_start_state(character);
        EXPECT_EQ(GET_LEVEL(character), 1) << start_room;
        EXPECT_EQ(character->specials2.load_room, 77) << start_room;
    }
}

TEST_F(FirstPlayerTest, BecomesAnImplementor)
{
    clear_test_random_values();
    testing::internal::CaptureStderr();
    const char_file_u stored = create_first_player();
    const std::string log_output = testing::internal::GetCapturedStderr();

    EXPECT_NE(log_output.find("Player table was empty: creating new implementor."), std::string::npos);
    EXPECT_EQ(stored.level, LEVEL_IMPL);
    EXPECT_EQ(stored.points.exp, 15003000);
    EXPECT_EQ(stored.specials2.mini_level, 10001);
    EXPECT_EQ(stored.specials2.max_mini_level, 10001);
    // The experience arrives at once, so the levels come one per mini-level, and each from 6 to 100
    // rolls the abilities again.
    EXPECT_EQ(int(stored.specials2.rerolls), 95);
    // Reaching the immortal levels makes the character a god with no hunger, thirst or drink, but
    // the title, the body and the language keep the chosen race.
    EXPECT_EQ(stored.race, RACE_GOD);
    EXPECT_STREQ(stored.title, "the Beorning");
    EXPECT_EQ(stored.bodytype, 15);
    EXPECT_EQ(stored.language, LANG_ANIMAL);
    for (const int condition : stored.specials2.conditions) {
        EXPECT_EQ(condition, 255);
    }
    // The start room is the gods', not the chosen race's.
    EXPECT_EQ(stored.specials2.load_room, login_tests::OTHER_ROOM_VNUM);
}

TEST_F(FirstPlayerTest, ASeedGivesItsRecord)
{
    if (!random_stream_is_glibc()) {
        GTEST_SKIP() << "std::rand() is not glibc's, so the recorded character does not apply.";
    }
    clear_test_random_values();
    const ScopedRandomStream random_stream;
    std::srand(2001);
    testing::internal::CaptureStderr();
    const char_file_u stored = create_first_player();
    testing::internal::GetCapturedStderr();
    EXPECT_EQ(std::rand(), 33848694);
    EXPECT_EQ(describe_start_state(stored),
        "Aragorn the Beorning\n"
        "race 0 sex 2 body type 15 language 121 level 100\n"
        "hometown 1 weight 60800 height 197\n"
        "str 18 int 10 wil 14 dex 16 con 15 lea 14\n"
        "hit 481 mana 58 move 116 energy 140 willpower 26 perception 24/24\n"
        "profession levels 9 12 15 30 practices 590\n"
        "base hit 207 gold 204\n");
}

TEST(NewCharacterFinalize, TheSecondPlayerEverStartsAtLevelOne)
{
    clear_test_random_values();
    const NewCharacter created = create_on_server(human_wizard(), TABLE_TOP_FOR_FIRST_PLAYER + 1);
    EXPECT_EQ(created.stored.level, 1);
    EXPECT_EQ(created.stored.race, RACE_HUMAN);
}

TEST(AbilityReroll, RepeatsUntilTheSumIsFrom80To93)
{
    constexpr StatRolls sum_of_79 = { 18, 18, 18, 10, 8, 7 };
    constexpr StatRolls sum_of_80 = { 18, 18, 18, 10, 9, 7 };
    constexpr StatRolls sum_of_93 = { 18, 18, 18, 18, 12, 9 };
    constexpr StatRolls sum_of_94 = { 18, 18, 18, 18, 12, 10 };
    const ProfessionPoints::Split wizard = class_points("Wizard");
    EXPECT_EQ(describe_abilities(roll_on_server(RACE_HUMAN, wizard, 80, 93, { sum_of_79, sum_of_80 })),
        "str 8 int 19 wil 19 dex 11 con 10 lea 19");
    EXPECT_EQ(describe_abilities(roll_on_server(RACE_HUMAN, wizard, 80, 93, { sum_of_94, sum_of_93 })),
        "str 10 int 19 wil 19 dex 19 con 13 lea 19");
}

// The lowest roll is 3, so a race penalty of 4 would leave 0.
TEST(AbilityReroll, NoAbilityFallsBelowOne)
{
    constexpr StatRolls lowest_roll_of_three = { 18, 18, 18, 18, 5, 3 };
    const ProfessionPoints::Split warrior = class_points("Warrior");
    EXPECT_EQ(describe_abilities(roll_on_server(RACE_OLOGHAI, warrior, 80, 93, { lowest_roll_of_three })),
        "str 23 int 1 wil 15 dex 16 con 23 lea 3");
    EXPECT_EQ(describe_abilities(roll_on_server(RACE_HUMAN, warrior, 80, 93, { lowest_roll_of_three })),
        "str 19 int 4 wil 19 dex 19 con 19 lea 6");
}

TEST(AbilityReroll, HealsToTheNewMaximumsAndLogsTheRollsAboveLevelOne)
{
    DrawScript script;
    add_stat_dice(script, DISTINCT_ROLLS);
    add_stat_dice(script, DISTINCT_ROLLS);
    script.finish();
    const owned_character character = make_trained_warrior(RACE_HUMAN, 10);
    character->tmpabilities.hit = 1;
    character->tmpabilities.mana = 1;
    character->tmpabilities.move = 1;

    testing::internal::CaptureStderr();
    roll_abilities(character, 80, 93);
    const std::string log_output = testing::internal::GetCapturedStderr();
    EXPECT_NE(log_output.find("STATS: Aragorn rolled  19 11 14 17 15 13"), std::string::npos) << log_output;
    EXPECT_EQ(describe_abilities(character->tmpabilities), "str 19 int 11 wil 14 dex 17 con 15 lea 13");
    EXPECT_EQ(describe_pools(character->tmpabilities), describe_pools(character->abilities));

    GET_LEVEL(character) = 1;
    testing::internal::CaptureStderr();
    roll_abilities(character, 80, 93);
    EXPECT_EQ(testing::internal::GetCapturedStderr(), "");
    EXPECT_TRUE(DrawScript::used_up());
}

TEST(UnarmedAbilities, ComeFromTheBaseThePointsAndTheCurrentAbilities)
{
    const owned_character character = make_trained_warrior(RACE_HUMAN, 10);
    recalc_abilities(character);
    EXPECT_EQ(describe_pools(character->abilities), "133 62 119");
    EXPECT_EQ(GET_ENE_REGEN(character), 135);
}

TEST(UnarmedAbilities, MaximumAbilitiesCopyTheBaseOnes)
{
    const owned_character character = make_trained_warrior(RACE_HUMAN, 10);
    character->constabilities.str = 11;
    character->constabilities.intel = 12;
    character->constabilities.wil = 13;
    character->constabilities.dex = 14;
    character->constabilities.con = 15;
    character->constabilities.lea = 16;
    recalc_abilities(character);
    EXPECT_EQ(describe_abilities(character->abilities), "str 11 int 12 wil 13 dex 14 con 15 lea 16");
    EXPECT_EQ(describe_abilities(character->tmpabilities), "str 0 int 12 wil 9 dex 15 con 14 lea 0");
}

TEST(UnarmedAbilities, HitPointsStopGrowingAtLevel30)
{
    const owned_character level_30 = make_trained_warrior(RACE_HUMAN, 30);
    const owned_character level_50 = make_trained_warrior(RACE_HUMAN, 50);
    recalc_abilities(level_30);
    recalc_abilities(level_50);
    EXPECT_EQ(GET_MAX_HIT(level_30), 339);
    EXPECT_EQ(GET_MAX_HIT(level_50), 339);
}

TEST(UnarmedAbilities, RacesChangeTheHitPointsAndTheMovement)
{
    const std::array<std::pair<int, std::string_view>, 4> expected_pools = { {
        { RACE_WOOD, "133 62 134" },
        { RACE_HIGH, "133 62 134" },
        { RACE_BEORNING, "133 62 169" },
        { RACE_ORC, "111 62 119" },
    } };
    for (const auto& [race, pools] : expected_pools) {
        const owned_character character = make_trained_warrior(race, 10);
        recalc_abilities(character);
        EXPECT_EQ(describe_pools(character->abilities), pools) << race;
    }
}

TEST(UnarmedAbilities, SkillsAndTheDefenderSpecializationChangeThePools)
{
    const owned_character defender = make_trained_warrior(RACE_HUMAN, 10);
    utils::set_specialization(*defender, game_types::PS_Defender);
    recalc_abilities(defender);
    EXPECT_EQ(describe_pools(defender->abilities), "146 62 119");

    const owned_character stealthy = make_trained_warrior(RACE_HUMAN, 10);
    stealthy->knowledge[SKILL_STEALTH] = 50;
    stealthy->knowledge[SKILL_TRAVELLING] = 41;
    recalc_abilities(stealthy);
    EXPECT_EQ(describe_pools(stealthy->abilities), "114 62 129");
}

TEST(UnarmedAbilities, HitPointsNeverFallBelowTen)
{
    const owned_character character = make_trained_warrior(RACE_HUMAN, 1);
    character->constabilities.hit = 0;
    character->knowledge[SKILL_STEALTH] = 100;
    GET_MINI_LEVEL(character) = 0;
    recalc_abilities(character);
    EXPECT_EQ(GET_MAX_HIT(character), 10);
}

TEST(UnarmedAbilities, CurrentPoolsAreCappedButNotRaised)
{
    const owned_character character = make_trained_warrior(RACE_HUMAN, 10);
    character->tmpabilities.hit = 500;
    character->tmpabilities.mana = 5;
    character->tmpabilities.move = 500;
    recalc_abilities(character);
    EXPECT_EQ(describe_pools(character->tmpabilities), "133 5 119");
}
