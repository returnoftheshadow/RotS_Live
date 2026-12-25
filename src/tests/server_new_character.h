/* server_new_character.h */

#ifndef SERVER_NEW_CHARACTER_H
#define SERVER_NEW_CHARACTER_H

#include "login_test_fixtures.h"
#include "owned_character.h"
#include "profession_points.h"
#include "scoped_global.h"
#include "scoped_test_rooms.h"
#include "standard_classes.h"
#include "test_random_utils.h"

#include "char_utils.h"
#include "db.h"
#include "interpre.h"
#include "limits.h"
#include "structs.h"
#include "utils.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>

extern struct descriptor_data* descriptor_list;
extern int r_mortal_start_room[];
extern long top_idnum;
extern int top_of_p_table;

// Creates characters as the server does, without the creation dialogue.
namespace new_character_tests {

// The name every created character gets.
inline constexpr std::string_view CHARACTER_NAME = "Aragorn";
// The highest player id before a character is created, and the id the character gets.
inline constexpr long PREVIOUS_IDNUM = 41;
inline constexpr long NEW_IDNUM = 42;
// The player table's last index once the new character is in it: five others play already, or the
// character is the first player ever.
inline constexpr int TABLE_TOP_WITH_OTHER_PLAYERS = 5;
inline constexpr int TABLE_TOP_FOR_FIRST_PLAYER = 0;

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

inline ProfessionPoints::Split make_split(int mage, int mystic, int ranger, int warrior)
{
    ProfessionPoints::Split split { };
    split[PROF_MAGE] = mage;
    split[PROF_CLERIC] = mystic;
    split[PROF_RANGER] = ranger;
    split[PROF_WARRIOR] = warrior;
    return split;
}

// The points of the standard class with this name.
inline ProfessionPoints::Split class_points(std::string_view class_name)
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
inline owned_character make_chosen_character(const CreationChoice& choice)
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
    set_profession_points(*character, *points);
    return character;
}

// Runs the server's init_char and finalize_new_character_start_state for choice and returns the
// record it saves. The latin-1 preference and the wimp level are set by the dialogue, not here.
inline NewCharacter create_on_server(const CreationChoice& choice, int player_table_top = TABLE_TOP_WITH_OTHER_PLAYERS)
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
inline char_file_u create_on_server_from_seed(int race, int sex, const ProfessionPoints::Split& points, unsigned int seed)
{
    clear_test_random_values();
    std::srand(seed);
    return create_on_server({ race, sex, points }).stored;
}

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

} // namespace new_character_tests

#endif /* SERVER_NEW_CHARACTER_H */
