/* What a script row's number and room fields accept (script.cpp).
 *
 * The number fields of IF_INT_EQUAL, IF_INT_LESS, IF_INT_GREATER and the SET_INT_ math commands,
 * and the room field of the commands that act on a room, take a variable. The "Variable" tests
 * pin what those rows do with one, hit points of players and mobs included; they passed before a
 * typed number or room vnum was accepted too, which the "Typed" tests cover. The "ScriptEditor"
 * tests cover what a builder may type there and how it is listed and saved (shapescript.cpp). */
#include "scripted_room_fixture.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <iterator>

int run_script(struct info_script* info, struct script_data* position);
void shape_center_script(struct char_data* ch, char* arg);
void free_script(struct char_data* ch);
void show_command(const char_data* ch, const script_data* script);
void write_script(FILE* f, const struct char_data* ch);
char* get_param_text(int param);
int get_command(const char* command);
void continue_char_script(char_data* ch);
const char* script_type_name(int type);

extern struct player_index_element* player_table;
extern int top_of_p_table;

namespace {

using scripted_room::body_line;
using scripted_room::ScriptedRoomFixture;

constexpr int FIRST_ROOM_VNUM = scripted_room::ROOM_VNUM;
constexpr int SECOND_ROOM_VNUM = scripted_room::SECOND_ROOM_VNUM;
constexpr int SECOND_ROOM = scripted_room::SECOND_ROOM;

/* One row of a script under test. */
struct script_row {
    // The SCRIPT_ command.
    int command_type;
    // Its parameters; those not given are 0.
    std::array<int, 6> parameters;
    // Its text, or empty.
    std::string text;
};

class ScriptOperand : public ScriptedRoomFixture {
protected:
    void SetUp() override
    {
        ScriptedRoomFixture::SetUp();
        link_second_room();
        m_player.tmpabilities.con = 20;
        m_player.abilities.hit = 100;
        m_player.tmpabilities.hit = 100;
        m_mob = make_mob("guard", 0, SECOND_ROOM);
        m_info.index = 0;
        m_info.ch[0] = &m_player;
        m_info.ch[1] = m_mob;
        // The table names the script in the log; its rows are not the ones run here.
        install_harmless_script(ON_ENTER);
    }

    /* Runs these rows as one script, ended by ABORT. */
    int run(std::vector<script_row> rows)
    {
        rows.push_back({ SCRIPT_ABORT, {}, "" });
        std::vector<script_data> commands(rows.size());
        for (std::size_t row = 0; row < rows.size(); ++row) {
            commands[row].command_type = rows[row].command_type;
            commands[row].number = static_cast<int>(row) + 1;
            for (std::size_t field = 0; field < rows[row].parameters.size(); ++field) {
                commands[row].param[field] = rows[row].parameters[field];
            }
            commands[row].text = rows[row].text.empty() ? nullptr : rows[row].text.data();
            commands[row].next = row + 1 < rows.size() ? &commands[row + 1] : nullptr;
            commands[row].prev = row > 0 ? &commands[row - 1] : nullptr;
        }
        return run_script(&m_info, commands.data());
    }

    /* How an IF row ended: the guarded row ran, was skipped, or the whole script stopped. */
    enum class if_outcome { ran,
        skipped,
        script_stopped };

    /* Runs one IF row that guards a single row. Uses int3 as the marker. */
    if_outcome run_if(int command_type, int left, int right)
    {
        m_info.ints[2] = 0;
        run({ { command_type, { left, right }, "" },
            { SCRIPT_RETURN_FALSE, {}, "" },
            { SCRIPT_SET_INT_VALUE, { 9, SCRIPT_PARAM_INT3 }, "" } });
        if (m_info.ints[2] == 9) {
            return if_outcome::skipped;
        }
        // RETURN_FALSE ran, or the script stopped at the IF: only the return value differs.
        const int returned = run({ { command_type, { left, right }, "" }, { SCRIPT_RETURN_FALSE, {}, "" } });
        return returned == 0 ? if_outcome::ran : if_outcome::script_stopped;
    }

    // The mob, ch2, in the second room.
    char_data* m_mob = nullptr;
    // The variables the rows under test see.
    info_script m_info {};
};

/* ---- Numbers: variables ---- */

TEST_F(ScriptOperand, VariableComparisonsHoldForLessEqualAndGreater)
{
    struct expectation {
        int left;
        int right;
        bool equal;
        bool less;
        bool greater;
    };
    for (const expectation& expected : std::vector<expectation> {
             { 1, 2, false, true, false }, { 2, 2, true, false, false }, { 3, 2, false, false, true },
             { 0, 0, true, false, false }, { -5, 0, false, true, false }, { 0, -5, false, false, true } }) {
        m_info.ints[0] = expected.left;
        m_info.ints[1] = expected.right;
        const auto outcome = [](bool holds) { return holds ? if_outcome::ran : if_outcome::skipped; };
        EXPECT_EQ(outcome(expected.equal), run_if(SCRIPT_IF_INT_EQUAL, SCRIPT_PARAM_INT1, SCRIPT_PARAM_INT2))
            << expected.left << " = " << expected.right;
        EXPECT_EQ(outcome(expected.less), run_if(SCRIPT_IF_INT_LESS, SCRIPT_PARAM_INT1, SCRIPT_PARAM_INT2))
            << expected.left << " < " << expected.right;
        EXPECT_EQ(outcome(expected.greater), run_if(SCRIPT_IF_INT_GREATER, SCRIPT_PARAM_INT1, SCRIPT_PARAM_INT2))
            << expected.left << " > " << expected.right;
    }
}

TEST_F(ScriptOperand, VariableOfACharacterIsComparedByItsCurrentValue)
{
    m_info.ints[0] = 10;
    EXPECT_EQ(if_outcome::ran, run_if(SCRIPT_IF_INT_EQUAL, SCRIPT_PARAM_CH1_LEVEL, SCRIPT_PARAM_INT1));
    m_info.ints[0] = scripted_room::MOB_HIT_POINTS;
    EXPECT_EQ(if_outcome::ran, run_if(SCRIPT_IF_INT_EQUAL, SCRIPT_PARAM_CH2_HIT, SCRIPT_PARAM_INT1));
    EXPECT_EQ(if_outcome::ran, run_if(SCRIPT_IF_INT_LESS, SCRIPT_PARAM_CH1_HIT, SCRIPT_PARAM_CH2_HIT));
}

/* A player table of two players with these ranks, as the table holds them: one less than chN.rank. */
class ScopedPlayerRanks {
public:
    ScopedPlayerRanks(int first_rank, int second_rank)
        : m_saved_table(player_table)
        , m_saved_top(top_of_p_table)
    {
        m_table[0].rank = first_rank;
        m_table[1].rank = second_rank;
        player_table = m_table.data();
        top_of_p_table = static_cast<int>(m_table.size()) - 1;
    }

    ~ScopedPlayerRanks()
    {
        player_table = m_saved_table;
        top_of_p_table = m_saved_top;
    }

    ScopedPlayerRanks(const ScopedPlayerRanks&) = delete;
    ScopedPlayerRanks& operator=(const ScopedPlayerRanks&) = delete;

private:
    // The two players.
    std::array<player_index_element, 2> m_table {};
    // The table and its last index before the test.
    player_index_element* m_saved_table;
    int m_saved_top;
};

/* Both ranks used to be read from one place, so the second replaced the first: two characters
 * always had equal ranks. */
TEST_F(ScriptOperand, RanksOfTwoCharactersAreNotAlwaysEqual)
{
    const ScopedPlayerRanks ranks(1, 4);
    char_data second_player {};
    m_player.player_index = 0;
    second_player.player_index = 1;
    m_info.ch[1] = &second_player;

    EXPECT_EQ(if_outcome::skipped, run_if(SCRIPT_IF_INT_EQUAL, SCRIPT_PARAM_CH1_RANK, SCRIPT_PARAM_CH2_RANK));
    EXPECT_EQ(if_outcome::ran, run_if(SCRIPT_IF_INT_LESS, SCRIPT_PARAM_CH1_RANK, SCRIPT_PARAM_CH2_RANK));
    EXPECT_EQ(if_outcome::ran, run_if(SCRIPT_IF_INT_GREATER, SCRIPT_PARAM_CH2_RANK, SCRIPT_PARAM_CH1_RANK));

    run({ { SCRIPT_SET_INT_SUB, { SCRIPT_PARAM_INT1, SCRIPT_PARAM_CH2_RANK, SCRIPT_PARAM_CH1_RANK }, "" } });
    EXPECT_EQ(3, m_info.ints[0]) << "rank 5 less rank 2";

    // The same rank on both sides is still equal.
    EXPECT_EQ(if_outcome::ran, run_if(SCRIPT_IF_INT_EQUAL, SCRIPT_PARAM_CH2_RANK, SCRIPT_PARAM_CH2_RANK));
}

/* An empty field, a variable that is not a number, or one of a character who is not set. */
TEST_F(ScriptOperand, VariableThatHoldsNoNumberStopsTheScriptAtAnIf)
{
    for (const int command_type : { SCRIPT_IF_INT_EQUAL, SCRIPT_IF_INT_LESS, SCRIPT_IF_INT_GREATER }) {
        for (const int unusable : { 0, SCRIPT_PARAM_OB1, SCRIPT_PARAM_CH1_ROOM, SCRIPT_PARAM_CH3_LEVEL }) {
            EXPECT_EQ(if_outcome::script_stopped, run_if(command_type, SCRIPT_PARAM_INT1, unusable))
                << "command " << command_type << ", right field " << unusable;
            EXPECT_EQ(if_outcome::script_stopped, run_if(command_type, unusable, SCRIPT_PARAM_INT1))
                << "command " << command_type << ", left field " << unusable;
        }
    }
}

TEST_F(ScriptOperand, VariableMathGivesEachResult)
{
    struct expectation {
        int command_type;
        int first;
        int second;
        int result;
    };
    for (const expectation& expected : std::vector<expectation> {
             { SCRIPT_SET_INT_SUM, 7, 5, 12 }, { SCRIPT_SET_INT_SUB, 7, 5, 2 }, { SCRIPT_SET_INT_SUB, 5, 7, -2 },
             { SCRIPT_SET_INT_MULT, 7, 5, 35 }, { SCRIPT_SET_INT_DIV, 7, 2, 3 }, { SCRIPT_SET_INT_DIV, 7, 0, 0 },
             { SCRIPT_SET_INT_RANDOM, 4, 4, 4 } }) {
        std::fill(std::begin(m_info.ints), std::end(m_info.ints), 0);
        m_info.ints[0] = expected.first;
        m_info.ints[1] = expected.second;
        run({ { expected.command_type, { SCRIPT_PARAM_INT3, SCRIPT_PARAM_INT1, SCRIPT_PARAM_INT2 }, "" } });
        EXPECT_EQ(expected.result, m_info.ints[2])
            << "command " << expected.command_type << " of " << expected.first << " and " << expected.second;
    }
}

TEST_F(ScriptOperand, VariableRollStaysBetweenItsEndsWhicheverComesFirst)
{
    for (const std::array<int, 2>& ends : { std::array<int, 2> { 1, 3 }, std::array<int, 2> { 3, 1 } }) {
        std::array<int, 4> times_rolled {};
        for (int roll = 0; roll < 200; ++roll) {
            m_info.ints[0] = ends[0];
            m_info.ints[1] = ends[1];
            run({ { SCRIPT_SET_INT_RANDOM, { SCRIPT_PARAM_INT3, SCRIPT_PARAM_INT1, SCRIPT_PARAM_INT2 }, "" } });
            ASSERT_GE(m_info.ints[2], 1);
            ASSERT_LE(m_info.ints[2], 3);
            ++times_rolled[m_info.ints[2]];
        }
        EXPECT_GT(times_rolled[1], 0);
        EXPECT_GT(times_rolled[2], 0);
        EXPECT_GT(times_rolled[3], 0);
    }
}

TEST_F(ScriptOperand, VariableMathWithoutBothNumbersKeepsTheResultAndGoesOn)
{
    for (const int unusable : { 0, SCRIPT_PARAM_OB1, SCRIPT_PARAM_CH3_HIT }) {
        std::fill(std::begin(m_info.ints), std::end(m_info.ints), 0);
        m_info.ints[0] = 5;
        m_info.ints[2] = 77;
        run({ { SCRIPT_SET_INT_SUM, { SCRIPT_PARAM_INT3, SCRIPT_PARAM_INT1, unusable }, "" },
            { SCRIPT_SET_INT_SUM, { SCRIPT_PARAM_INT3, unusable, SCRIPT_PARAM_INT1 }, "" },
            { SCRIPT_SET_INT_VALUE, { 8, SCRIPT_PARAM_INT2 }, "" } });
        EXPECT_EQ(77, m_info.ints[2]) << "field " << unusable;
        EXPECT_EQ(8, m_info.ints[1]) << "the script goes on after field " << unusable;
    }
}

TEST_F(ScriptOperand, VariableResultThatIsReadOnlyIsNotWritten)
{
    m_info.ints[0] = 5;
    run({ { SCRIPT_SET_INT_SUM, { SCRIPT_PARAM_CH1_LEVEL, SCRIPT_PARAM_INT1, SCRIPT_PARAM_INT1 }, "" } });
    EXPECT_EQ(10, GET_LEVEL(&m_player));
}

/* ---- Hit points: chN.hit is the character's own hit points, not a copy ---- */

/* ---- Who owns the variables, and how long they last (as the script help says) ---- */

TEST_F(ScriptOperand, NumbersStayWithTheOneMobAcrossItsTriggers)
{
    const body_line add_one { SCRIPT_SET_INT_SUM, nullptr, { SCRIPT_PARAM_INT1, SCRIPT_PARAM_INT1, script_typed_number(1) } };
    install_scripts({ { scripted_room::SCRIPT_VNUM, { { ON_HEAR_SAY, { add_one } }, { ON_HEAR_SIGNAL, { add_one } } } } });
    char word[] = "word";
    char_data* const first = make_mob("first", scripted_room::SCRIPT_VNUM);
    call_trigger(ON_HEAR_SAY, first, &m_player, word);
    char_data* const second = make_mob("second", scripted_room::SCRIPT_VNUM);
    call_trigger(ON_HEAR_SAY, second, &m_player, word);
    call_trigger(ON_HEAR_SIGNAL, first, &m_player, word);
    EXPECT_EQ(2, first->specials.script_info->ints[0]) << "kept from one trigger to the next";
    EXPECT_EQ(1, second->specials.script_info->ints[0]) << "not shared with another mob";
}

TEST_F(ScriptOperand, AWaitKeepsNumbersAndTheFirstTextOnly)
{
    install_scripts({ { scripted_room::SCRIPT_VNUM,
        { { ON_HEAR_SAY,
            { { SCRIPT_SET_INT_VALUE, nullptr, { 7, SCRIPT_PARAM_INT1 } },
                { SCRIPT_ASSIGN_STR, "second text", { SCRIPT_PARAM_STR2 } } } } } } });
    char word[] = "word";
    char_data* const mob = make_mob("mob", scripted_room::SCRIPT_VNUM);
    call_trigger(ON_HEAR_SAY, mob, &m_player, word);
    info_script& info = *mob->specials.script_info;
    ASSERT_STREQ("second text", info.str[1]);
    script_data last_row {};
    last_row.command_type = SCRIPT_ABORT;
    info.next_command = &last_row;

    continue_char_script(mob);

    EXPECT_EQ(7, info.ints[0]);
    EXPECT_STREQ("word", info.str[0]);
    EXPECT_EQ(nullptr, info.str[1]);
    EXPECT_EQ(mob, info.ch[0]);
    EXPECT_EQ(nullptr, info.ch[1]);
}

/* ---- chN.side ---- */

TEST_F(ScriptOperand, SideIsReadFromTheRaceOfPlayersAndMobs)
{
    struct race_side {
        int race;
        int side;
    };
    for (const race_side& expected : std::vector<race_side> {
             { RACE_GOD, 0 }, { RACE_HUMAN, 1 }, { RACE_DWARF, 1 }, { RACE_WOOD, 1 }, { RACE_HOBBIT, 1 },
             { RACE_HIGH, 1 }, { RACE_BEORNING, 1 }, { RACE_URUK, 2 }, { RACE_HARAD, 2 }, { RACE_ORC, 2 },
             { RACE_EASTERLING, 4 }, { RACE_MAGUS, 3 }, { RACE_UNDEAD, 2 }, { RACE_OLOGHAI, 2 },
             { RACE_HARADRIM, 3 }, { RACE_TROLL, 2 } }) {
        m_player.player.race = expected.race;
        m_mob->player.race = expected.race;
        m_info.ch[2] = m_mob;
        for (const int side : { SCRIPT_PARAM_CH1_SIDE, SCRIPT_PARAM_CH2_SIDE, SCRIPT_PARAM_CH3_SIDE }) {
            EXPECT_EQ(if_outcome::ran, run_if(SCRIPT_IF_INT_EQUAL, side, script_typed_number(expected.side)))
                << "race " << expected.race << ", variable " << side;
        }
    }
}

/* The script's sides and the game's own rule must not drift apart. */
TEST_F(ScriptOperand, SidesOfTwoPlayersMatchTheGamesOwnRule)
{
    const std::vector<int> races = { RACE_GOD, RACE_HUMAN, RACE_DWARF, RACE_WOOD, RACE_HOBBIT, RACE_HIGH, RACE_BEORNING,
        RACE_URUK, RACE_HARAD, RACE_ORC, RACE_EASTERLING, RACE_MAGUS, RACE_UNDEAD, RACE_OLOGHAI, RACE_HARADRIM, RACE_TROLL };
    char_data second_player {};
    m_info.ch[1] = &second_player;
    for (const int first_race : races) {
        for (const int second_race : races) {
            if (first_race == RACE_GOD || second_race == RACE_GOD) {
                continue; // a god is on nobody's side here, and on no other side to the game
            }
            m_player.player.race = first_race;
            second_player.player.race = second_race;
            const if_outcome expected = other_side(&m_player, &second_player) ? if_outcome::skipped : if_outcome::ran;
            EXPECT_EQ(expected, run_if(SCRIPT_IF_INT_EQUAL, SCRIPT_PARAM_CH1_SIDE, SCRIPT_PARAM_CH2_SIDE))
                << "races " << first_race << " and " << second_race;
        }
    }
}

TEST_F(ScriptOperand, SideOfACharacterWhoIsNotSetStopsTheScriptAtAnIf)
{
    EXPECT_EQ(if_outcome::script_stopped, run_if(SCRIPT_IF_INT_EQUAL, SCRIPT_PARAM_CH3_SIDE, script_typed_number(0)));
}

TEST_F(ScriptOperand, SideWorksInMathAndIsNeverWritten)
{
    m_player.player.race = RACE_ORC;
    run({ { SCRIPT_SET_INT_SUM, { SCRIPT_PARAM_INT1, SCRIPT_PARAM_CH1_SIDE, script_typed_number(10) }, "" } });
    EXPECT_EQ(12, m_info.ints[0]);

    run({ { SCRIPT_SET_INT_SUM, { SCRIPT_PARAM_CH1_SIDE, script_typed_number(1), script_typed_number(0) }, "" },
        { SCRIPT_SET_INT_VALUE, { 1, SCRIPT_PARAM_CH1_SIDE }, "" } });
    EXPECT_EQ(RACE_ORC, GET_RACE(&m_player));
    EXPECT_EQ(if_outcome::ran, run_if(SCRIPT_IF_INT_EQUAL, SCRIPT_PARAM_CH1_SIDE, script_typed_number(2)));
}

/* The same writes to a player (ch1) and to a mob (ch2). */
class ScriptHitPoints : public ScriptOperand, public ::testing::WithParamInterface<bool> {
protected:
    void SetUp() override
    {
        ScriptOperand::SetUp();
        m_target = GetParam() ? &m_player : m_mob;
        m_hit = GetParam() ? SCRIPT_PARAM_CH1_HIT : SCRIPT_PARAM_CH2_HIT;
        m_target->abilities.hit = 100;
        GET_HIT(m_target) = 100;
        GET_POS(m_target) = POSITION_STANDING;
        m_target->tmpabilities.con = 20;
    }

    // The character whose hit points the rows write, and the variable that names them.
    char_data* m_target = nullptr;
    int m_hit = 0;
};

TEST_P(ScriptHitPoints, VariableMathWritesTheHitPoints)
{
    m_info.ints[0] = 30;
    run({ { SCRIPT_SET_INT_SUB, { m_hit, m_hit, SCRIPT_PARAM_INT1 }, "" } });
    EXPECT_EQ(70, GET_HIT(m_target));
    EXPECT_EQ(POSITION_STANDING, GET_POS(m_target));

    run({ { SCRIPT_SET_INT_SUM, { m_hit, m_hit, SCRIPT_PARAM_INT1 }, "" } });
    EXPECT_EQ(100, GET_HIT(m_target));

    m_info.ints[0] = 2;
    run({ { SCRIPT_SET_INT_DIV, { m_hit, m_hit, SCRIPT_PARAM_INT1 }, "" } });
    EXPECT_EQ(50, GET_HIT(m_target));

    run({ { SCRIPT_SET_INT_MULT, { m_hit, m_hit, SCRIPT_PARAM_INT1 }, "" } });
    EXPECT_EQ(100, GET_HIT(m_target));
}

TEST_P(ScriptHitPoints, VariableMathReadsTheHitPointsWithoutChangingThem)
{
    m_info.ints[0] = 30;
    run({ { SCRIPT_SET_INT_SUB, { SCRIPT_PARAM_INT2, m_hit, SCRIPT_PARAM_INT1 }, "" } });
    EXPECT_EQ(70, m_info.ints[1]);
    EXPECT_EQ(100, GET_HIT(m_target));
}

TEST_P(ScriptHitPoints, VariableMathCanGoAboveTheMaximum)
{
    m_info.ints[0] = 50;
    run({ { SCRIPT_SET_INT_SUM, { m_hit, m_hit, SCRIPT_PARAM_INT1 }, "" } });
    EXPECT_EQ(150, GET_HIT(m_target));
}

TEST_P(ScriptHitPoints, VariableMathToExactlyZeroStuns)
{
    m_info.ints[0] = 100;
    run({ { SCRIPT_SET_INT_SUB, { m_hit, m_hit, SCRIPT_PARAM_INT1 }, "" } });
    EXPECT_EQ(0, GET_HIT(m_target));
    EXPECT_EQ(POSITION_STUNNED, GET_POS(m_target));
}

/* A script could once take a character below 0, to dying or dead without a death: with constitution
 * 20, dying from -5 and dead from -10. It now stops at 0, which stuns. */
TEST_P(ScriptHitPoints, ScriptsNoLongerTakeACharacterBelowZero)
{
    for (const int taken : { 101, 104, 105, 110, 1000000 }) {
        GET_HIT(m_target) = 100;
        GET_POS(m_target) = POSITION_STANDING;
        run({ { SCRIPT_SET_INT_SUB, { m_hit, m_hit, script_typed_number(taken) }, "" } });
        EXPECT_EQ(0, GET_HIT(m_target)) << "after losing " << taken;
        EXPECT_EQ(POSITION_STUNNED, GET_POS(m_target)) << "after losing " << taken;
    }
}

TEST_P(ScriptHitPoints, EveryRowThatWritesHitPointsStopsAtZero)
{
    const std::vector<script_row> rows_below_zero = {
        { SCRIPT_SET_INT_VALUE, { -50, m_hit }, "" },
        { SCRIPT_SET_INT_SUM, { m_hit, m_hit, script_typed_number(-150) }, "" },
        { SCRIPT_SET_INT_SUB, { m_hit, m_hit, script_typed_number(150) }, "" },
        { SCRIPT_SET_INT_MULT, { m_hit, m_hit, script_typed_number(-1) }, "" },
        { SCRIPT_SET_INT_DIV, { m_hit, m_hit, script_typed_number(-2) }, "" },
        { SCRIPT_SET_INT_RANDOM, { m_hit, script_typed_number(-20), script_typed_number(-10) }, "" }
    };
    for (const script_row& row : rows_below_zero) {
        GET_HIT(m_target) = 100;
        GET_POS(m_target) = POSITION_STANDING;
        run({ row });
        EXPECT_EQ(0, GET_HIT(m_target)) << "command " << row.command_type;
        EXPECT_EQ(POSITION_STUNNED, GET_POS(m_target)) << "command " << row.command_type;
    }
}

/* Someone a fight has already taken below 0 is neither lifted to 0 nor taken further down. */
TEST_P(ScriptHitPoints, ACharacterAlreadyBelowZeroIsLeftWhereItIs)
{
    struct expectation {
        int written;
        int result;
    };
    for (const expectation& expected : std::vector<expectation> { { -9, -6 }, { -6, -6 }, { -3, -3 }, { 0, 0 }, { 10, 10 } }) {
        GET_HIT(m_target) = -6;
        GET_POS(m_target) = POSITION_INCAP;
        run({ { SCRIPT_SET_INT_VALUE, { expected.written, m_hit }, "" } });
        EXPECT_EQ(expected.result, GET_HIT(m_target)) << "writing " << expected.written << " to someone at -6";
    }
}

/* With constitution below 4 the game counts 0 as dying (below 2, as dead), so 1 is the lowest. */
TEST_P(ScriptHitPoints, ACharacterWhoWouldBeDyingAtZeroStopsAtOne)
{
    struct expectation {
        int constitution;
        int lowest;
        int position;
    };
    for (const expectation& expected : std::vector<expectation> { { 1, 1, POSITION_STANDING }, { 3, 1, POSITION_STANDING },
             { 4, 0, POSITION_STUNNED }, { 20, 0, POSITION_STUNNED } }) {
        for (const int written : { 0, -30 }) {
            m_target->tmpabilities.con = expected.constitution;
            GET_HIT(m_target) = 100;
            GET_POS(m_target) = POSITION_STANDING;
            run({ { SCRIPT_SET_INT_VALUE, { written, m_hit }, "" } });
            EXPECT_EQ(expected.lowest, GET_HIT(m_target)) << "constitution " << expected.constitution << ", writing " << written;
            EXPECT_EQ(expected.position, GET_POS(m_target)) << "constitution " << expected.constitution << ", writing " << written;
        }
    }
}

TEST_P(ScriptHitPoints, VariableMathThatHealsAStunnedCharacterStandsThemUp)
{
    GET_HIT(m_target) = -2;
    GET_POS(m_target) = POSITION_STUNNED;
    m_info.ints[0] = 12;
    run({ { SCRIPT_SET_INT_SUM, { m_hit, m_hit, SCRIPT_PARAM_INT1 }, "" } });
    EXPECT_EQ(10, GET_HIT(m_target));
    EXPECT_EQ(POSITION_STANDING, GET_POS(m_target));
}

TEST_P(ScriptHitPoints, VariableMathLeavesARestingCharacterResting)
{
    GET_POS(m_target) = POSITION_RESTING;
    m_info.ints[0] = 10;
    run({ { SCRIPT_SET_INT_SUB, { m_hit, m_hit, SCRIPT_PARAM_INT1 }, "" } });
    EXPECT_EQ(90, GET_HIT(m_target));
    EXPECT_EQ(POSITION_RESTING, GET_POS(m_target));
}

INSTANTIATE_TEST_SUITE_P(PlayerAndMob, ScriptHitPoints, ::testing::Bool(),
    [](const ::testing::TestParamInfo<bool>& target) { return target.param ? "Player" : "Mob"; });

/* ---- Rooms ---- */

/* Every row that acts on a room, aimed at room <room> by the value of its room field. */
class ScriptRoom : public ScriptOperand {
protected:
    void SetUp() override
    {
        ScriptOperand::SetUp();
        for (int room : { 0, SECOND_ROOM }) {
            m_saved_room_flags[room] = world[room].room_flags;
            m_saved_sector[room] = world[room].sector_type;
            world[room].room_flags = 0;
            world[room].sector_type = SECT_FIELD;
        }
        m_saved_sunlight = weather_info.sunlight;
        weather_info.sunlight = SUN_LIGHT;
        // The player moves to the second room to read what is sent there; the mob goes to the first.
        char_from_room(&m_player);
        char_to_room(&m_player, SECOND_ROOM);
        char_from_room(m_mob);
        char_to_room(m_mob, 0);
        // rm1 and ch1.room both name the second room.
        m_info.rm[0] = &world[SECOND_ROOM];
        // The door south of the second room, and its other side, are closed.
        world[SECOND_ROOM].dir_option[SOUTH]->exit_info = EX_ISDOOR | EX_CLOSED;
        clear_output();
    }

    void TearDown() override
    {
        weather_info.sunlight = m_saved_sunlight;
        for (int room : { 0, SECOND_ROOM }) {
            world[room].room_flags = m_saved_room_flags[room];
            world[room].sector_type = m_saved_sector[room];
        }
        ScriptOperand::TearDown();
    }

    void clear_output()
    {
        m_descriptor.output[0] = '\0';
        m_descriptor.bufptr = 0;
        m_descriptor.bufspace = SMALL_BUFSIZE - 1;
    }

    /* Runs each room row with <room_field> and says which of them acted on the second room. */
    std::vector<std::string> rows_that_reach_the_second_room(int room_field)
    {
        std::vector<std::string> reached;

        clear_output();
        run({ { SCRIPT_SEND_TO_ROOM, { room_field }, "A horn sounds." } });
        if (output_has("A horn sounds.")) {
            reached.push_back("SEND_TO_ROOM");
        }

        clear_output();
        run({ { SCRIPT_SEND_TO_ROOM_X, { room_field, SCRIPT_PARAM_CH2 }, "A drum beats." } });
        if (output_has("A drum beats.")) {
            reached.push_back("SEND_TO_ROOM_X");
        }

        obj_data* stone = make_object(scripted_room::STONE_VNUM, 0);
        m_info.ob[0] = stone;
        run({ { SCRIPT_OBJ_TO_ROOM, { SCRIPT_PARAM_OB1, room_field }, "" } });
        if (stone->in_room == SECOND_ROOM) {
            reached.push_back("OBJ_TO_ROOM");
        } else {
            obj_to_room(stone, SECOND_ROOM);
        }

        m_info.ob[1] = nullptr;
        m_info.ints[0] = 0;
        run({ { SCRIPT_ASSIGN_ROOM, { scripted_room::STONE_VNUM, SCRIPT_PARAM_OB2, room_field, SCRIPT_PARAM_INT1 }, "" } });
        if (m_info.ob[1] == stone && m_info.ints[0] == 1) {
            reached.push_back("ASSIGN_ROOM");
        }

        run({ { SCRIPT_OBJ_FROM_ROOM, { SCRIPT_PARAM_OB1, room_field }, "" } });
        if (stone->in_room == NOWHERE) {
            reached.push_back("OBJ_FROM_ROOM");
        }
        extract_obj(stone);
        std::fill(std::begin(m_info.ob), std::end(m_info.ob), nullptr);

        run({ { SCRIPT_SET_EXIT_STATE, { SOUTH, 0, room_field }, "" } });
        if (!IS_SET(world[SECOND_ROOM].dir_option[SOUTH]->exit_info, EX_CLOSED)) {
            reached.push_back("SET_EXIT_STATE");
        }
        SET_BIT(world[SECOND_ROOM].dir_option[SOUTH]->exit_info, EX_CLOSED);

        run({ { SCRIPT_CHANGE_EXIT_TO, { room_field, SOUTH, SECOND_ROOM_VNUM }, "" } });
        if (world[SECOND_ROOM].dir_option[SOUTH]->to_room == SECOND_ROOM) {
            reached.push_back("CHANGE_EXIT_TO");
        }
        world[SECOND_ROOM].dir_option[SOUTH]->to_room = 0;

        // Sun in the second room only.
        world[0].light = 0;
        SET_BIT(world[0].room_flags, DARK);
        if (run({ { SCRIPT_IF_ROOM_SUNLIT, { room_field }, "" }, { SCRIPT_RETURN_FALSE, {}, "" } }) == 0) {
            reached.push_back("IF_ROOM_SUNLIT");
        }

        run({ { SCRIPT_TELEPORT_CHAR_XL, { room_field, SCRIPT_PARAM_CH2 }, "" } });
        if (m_mob->in_room == SECOND_ROOM) {
            reached.push_back("TELEPORT_CHAR_XL");
            char_from_room(m_mob);
            char_to_room(m_mob, 0);
        }
        return reached;
    }

    // The room fields and the sun SetUp found.
    std::array<long, 2> m_saved_room_flags {};
    std::array<int, 2> m_saved_sector {};
    int m_saved_sunlight = 0;
};

const std::vector<std::string> EVERY_ROOM_ROW = { "SEND_TO_ROOM", "SEND_TO_ROOM_X", "OBJ_TO_ROOM", "ASSIGN_ROOM",
    "OBJ_FROM_ROOM", "SET_EXIT_STATE", "CHANGE_EXIT_TO", "IF_ROOM_SUNLIT", "TELEPORT_CHAR_XL" };

TEST_F(ScriptRoom, VariableNamesTheRoomInEveryRow)
{
    EXPECT_EQ(EVERY_ROOM_ROW, rows_that_reach_the_second_room(SCRIPT_PARAM_CH1_ROOM));
    EXPECT_EQ(EVERY_ROOM_ROW, rows_that_reach_the_second_room(SCRIPT_PARAM_RM1));
}

/* An empty field, a variable that is not set and one that is not a room: the row does nothing. */
TEST_F(ScriptRoom, VariableThatHoldsNoRoomReachesNone)
{
    for (const int unusable : { 0, SCRIPT_PARAM_RM2, SCRIPT_PARAM_CH3_ROOM, SCRIPT_PARAM_OB1, SCRIPT_PARAM_CH1 }) {
        EXPECT_EQ(std::vector<std::string> {}, rows_that_reach_the_second_room(unusable)) << "field " << unusable;
    }
}

/* The room of a mob LOAD_MOB made and no row has placed yet. Such a room was once the first in the
 * world: these rows are skipped and reported, and the script goes on. */
TEST_F(ScriptRoom, TheRoomOfSomeoneInNoRoomIsNoRoomToGoToOrToSignal)
{
    char_data* const unplaced = make_mob("unplaced", 0, 0);
    char_from_room(unplaced);
    unplaced->in_room = NOWHERE;
    m_info.ch[2] = unplaced;
    char_from_room(m_mob);
    char_to_room(m_mob, SECOND_ROOM);
    install_script(ON_HEAR_SIGNAL, { { SCRIPT_EXTRACT_CHAR, nullptr, { SCRIPT_PARAM_CH1 } } });
    char_data* const listener = make_mob("listener", scripted_room::SCRIPT_VNUM, 0);
    const int exit_before = world[SECOND_ROOM].dir_option[SOUTH]->to_room;
    world[SECOND_ROOM].dir_option[SOUTH]->to_room = SECOND_ROOM;
    const std::vector<script_row> rows = {
        { SCRIPT_TELEPORT_CHAR, { SCRIPT_PARAM_CH3_ROOM, SCRIPT_PARAM_CH2 }, "" },
        { SCRIPT_TELEPORT_CHAR_X, { SCRIPT_PARAM_CH3_ROOM, SCRIPT_PARAM_CH2 }, "" },
        { SCRIPT_TELEPORT_CHAR_XL, { SCRIPT_PARAM_CH3_ROOM, SCRIPT_PARAM_CH2 }, "" },
        { SCRIPT_CHANGE_EXIT_TO, { SECOND_ROOM_VNUM, SOUTH, SCRIPT_PARAM_CH3_ROOM }, "" },
        { SCRIPT_SIGNAL_ROOM, { SCRIPT_PARAM_CH1, SCRIPT_PARAM_CH3_ROOM }, "COME" },
    };
    for (const script_row& row : rows) {
        m_info.ints[2] = 0;
        testing::internal::CaptureStderr();
        run({ row, { SCRIPT_SET_INT_VALUE, { 9, SCRIPT_PARAM_INT3 }, "" } });
        const std::string logged = testing::internal::GetCapturedStderr();

        const std::size_t reported = logged.find("room not found");
        EXPECT_NE(std::string::npos, reported) << row.command_type << logged;
        EXPECT_EQ(std::string::npos, logged.find("room not found", reported + 1)) << "once: " << row.command_type << logged;
        EXPECT_EQ(std::string::npos, logged.find("negative room")) << row.command_type << logged;
        EXPECT_EQ(9, m_info.ints[2]) << "the script goes on after " << row.command_type;
        EXPECT_EQ(SECOND_ROOM, m_mob->in_room) << row.command_type;
        EXPECT_EQ(SECOND_ROOM, world[SECOND_ROOM].dir_option[SOUTH]->to_room) << row.command_type;
        EXPECT_TRUE(is_in_game(listener)) << row.command_type;
    }
    world[SECOND_ROOM].dir_option[SOUTH]->to_room = exit_before;
    char_to_room(unplaced, 0);
}

/* Every other row too: none acts on the first room in the world, and each is reported once. */
TEST_F(ScriptRoom, NoRowUsesTheFirstRoomForSomeoneInNoRoom)
{
    constexpr int UNPLACED = SCRIPT_PARAM_CH3_ROOM;
    char_data* const unplaced = make_mob("unplaced", 0, 0);
    char_from_room(unplaced);
    unplaced->in_room = NOWHERE;
    m_info.ch[2] = unplaced;
    char_from_room(&m_player);
    char_to_room(&m_player, 0);
    world[0].dir_option[SOUTH]->exit_info = EX_ISDOOR | EX_CLOSED;
    const int exit_before = world[0].dir_option[SOUTH]->to_room;
    obj_data* const on_floor = make_object(scripted_room::STONE_VNUM, 0);
    obj_to_room(on_floor, 0);
    obj_data* const carried = make_object(scripted_room::RING_VNUM, 0);
    obj_to_char(carried, &m_player);
    m_info.ob[0] = on_floor;
    m_info.ob[1] = carried;
    const std::vector<script_row> rows = {
        { SCRIPT_SEND_TO_ROOM, { UNPLACED }, "A horn sounds." },
        { SCRIPT_SEND_TO_ROOM_X, { UNPLACED, SCRIPT_PARAM_CH2 }, "A drum beats." },
        { SCRIPT_OBJ_TO_ROOM, { SCRIPT_PARAM_OB2, UNPLACED }, "" },
        { SCRIPT_OBJ_FROM_ROOM, { SCRIPT_PARAM_OB1, UNPLACED }, "" },
        { SCRIPT_ASSIGN_ROOM, { scripted_room::STONE_VNUM, SCRIPT_PARAM_OB3, UNPLACED, SCRIPT_PARAM_INT1 }, "" },
        { SCRIPT_SET_EXIT_STATE, { SOUTH, 0, UNPLACED }, "" },
        { SCRIPT_CHANGE_EXIT_TO, { UNPLACED, SOUTH, FIRST_ROOM_VNUM }, "" },
        { SCRIPT_IF_ROOM_SUNLIT, { UNPLACED }, "" },
    };
    for (const script_row& row : rows) {
        clear_output();
        m_info.ints[0] = 7;
        m_info.ints[2] = 0;
        testing::internal::CaptureStderr();
        run({ row, { SCRIPT_SET_INT_VALUE, { 9, SCRIPT_PARAM_INT3 }, "" } });
        const std::string logged = testing::internal::GetCapturedStderr();

        const std::size_t reported = logged.find("room not found");
        EXPECT_NE(std::string::npos, reported) << row.command_type << logged;
        EXPECT_EQ(std::string::npos, logged.find("room not found", reported + 1)) << "once: " << row.command_type << logged;
        EXPECT_EQ(std::string::npos, logged.find("negative room")) << row.command_type << logged;
        EXPECT_EQ("", output()) << row.command_type;
        EXPECT_EQ(on_floor, world[0].contents) << row.command_type;
        EXPECT_EQ(nullptr, on_floor->next_content) << row.command_type;
        EXPECT_EQ(&m_player, carried->carried_by) << row.command_type;
        EXPECT_EQ(nullptr, m_info.ob[2]) << row.command_type;
        EXPECT_EQ(EX_ISDOOR | EX_CLOSED, world[0].dir_option[SOUTH]->exit_info) << row.command_type;
        EXPECT_EQ(exit_before, world[0].dir_option[SOUTH]->to_room) << row.command_type;
        // An IF whose room is not set ends the script, as it always has.
        EXPECT_EQ(row.command_type == SCRIPT_IF_ROOM_SUNLIT ? 0 : 9, m_info.ints[2]) << row.command_type;
        EXPECT_EQ(row.command_type == SCRIPT_ASSIGN_ROOM ? 0 : 7, m_info.ints[0]) << "how many were found, " << row.command_type;
    }
    char_to_room(unplaced, 0);
}

/* A character variable that is not set is as quiet in these rows as it always was. */
TEST_F(ScriptRoom, AnUnsetCharactersRoomIsNotReportedByTheOlderRows)
{
    m_info.ch[2] = nullptr;
    for (const script_row& row : { script_row { SCRIPT_SEND_TO_ROOM, { SCRIPT_PARAM_CH3_ROOM }, "A horn sounds." },
             script_row { SCRIPT_ASSIGN_ROOM, { scripted_room::STONE_VNUM, SCRIPT_PARAM_OB3, SCRIPT_PARAM_CH3_ROOM, SCRIPT_PARAM_INT1 }, "" } }) {
        testing::internal::CaptureStderr();
        run({ row });
        EXPECT_EQ(std::string::npos, testing::internal::GetCapturedStderr().find("room not found")) << row.command_type;
    }
}

/* What /implement tells the builder about rows that use the room of an unplaced mob. */
class UnplacedMobRoom : public ScriptRoom {
protected:
    /* The lines the builder is warned about. */
    std::vector<int> warned_lines(const std::vector<scripted_room::body_line>& body)
    {
        install_script(ON_ENTER, body);
        clear_output();
        warn_of_unplaced_mob_rooms(0, &m_player);
        std::vector<int> lines;
        const std::string text = output();
        for (std::size_t at = text.find(", line "); at != std::string::npos; at = text.find(", line ", at + 1)) {
            // Rows are counted from the first inside the trigger's BEGIN.
            lines.push_back(std::stoi(text.substr(at + 7)) - 2);
        }
        return lines;
    }

    static scripted_room::body_line load(int character) { return { SCRIPT_LOAD_MOB, nullptr, { 1100, character } }; }
    static scripted_room::body_line tell(int room) { return { SCRIPT_SEND_TO_ROOM, "Hello.", { room } }; }
    static scripted_room::body_line teleport(int room, int character) { return { SCRIPT_TELEPORT_CHAR, nullptr, { room, character } }; }
    static scripted_room::body_line row(int command_type) { return { command_type, nullptr, {} }; }
};

using line_list = std::vector<int>;

TEST_F(UnplacedMobRoom, IsReportedOnceForEachLoad)
{
    EXPECT_EQ((line_list { 2 }), warned_lines({ load(SCRIPT_PARAM_CH3), tell(SCRIPT_PARAM_CH3_ROOM), tell(SCRIPT_PARAM_CH3_ROOM) }));
    EXPECT_TRUE(output_has("Warning: script #9950, line 4 uses ch3.room, but no line before it has")) << output();
    EXPECT_EQ((line_list { 2, 4 }),
        warned_lines({ load(SCRIPT_PARAM_CH3), tell(SCRIPT_PARAM_CH3_ROOM), load(SCRIPT_PARAM_CH3), tell(SCRIPT_PARAM_CH3_ROOM) }));
    EXPECT_EQ((line_list { 2 }),
        warned_lines({ load(SCRIPT_PARAM_CH2), teleport(SCRIPT_PARAM_CH2_ROOM, SCRIPT_PARAM_CH2) }))
        << "to its own room";
    EXPECT_EQ((line_list { 2 }),
        warned_lines({ load(SCRIPT_PARAM_CH3), { SCRIPT_ASSIGN_ROOM, nullptr, { 5, SCRIPT_PARAM_OB1, SCRIPT_PARAM_CH3_ROOM } } }));
}

/* Every row that names a room, in every field that does. */
TEST_F(UnplacedMobRoom, IsReportedForEveryRowAndFieldThatNamesARoom)
{
    constexpr int UNPLACED = SCRIPT_PARAM_CH3_ROOM;
    const std::vector<scripted_room::body_line> rows = {
        { SCRIPT_SEND_TO_ROOM, nullptr, { UNPLACED } },
        { SCRIPT_SEND_TO_ROOM_X, nullptr, { UNPLACED, SCRIPT_PARAM_CH1 } },
        { SCRIPT_CHANGE_EXIT_TO, nullptr, { UNPLACED, NORTH, 5100 } },
        { SCRIPT_CHANGE_EXIT_TO, nullptr, { 5100, NORTH, UNPLACED } },
        { SCRIPT_IF_ROOM_SUNLIT, nullptr, { UNPLACED } },
        { SCRIPT_TELEPORT_CHAR, nullptr, { UNPLACED, SCRIPT_PARAM_CH1 } },
        { SCRIPT_TELEPORT_CHAR_X, nullptr, { UNPLACED, SCRIPT_PARAM_CH1 } },
        { SCRIPT_TELEPORT_CHAR_XL, nullptr, { UNPLACED, SCRIPT_PARAM_CH1 } },
        { SCRIPT_OBJ_TO_ROOM, nullptr, { SCRIPT_PARAM_OB1, UNPLACED } },
        { SCRIPT_OBJ_FROM_ROOM, nullptr, { SCRIPT_PARAM_OB1, UNPLACED } },
        { SCRIPT_SIGNAL_ROOM, "COME", { SCRIPT_PARAM_CH1, UNPLACED } },
        { SCRIPT_ASSIGN_ROOM, nullptr, { 5, SCRIPT_PARAM_OB1, UNPLACED } },
        { SCRIPT_SET_EXIT_STATE, nullptr, { NORTH, 0, UNPLACED } },
    };
    for (std::size_t index = 0; index < rows.size(); ++index) {
        EXPECT_EQ((line_list { 2 }), warned_lines({ load(SCRIPT_PARAM_CH3), rows[index] })) << "row " << index;
    }
}

/* As live script 2101: the teleport names a room but nobody to move. */
TEST_F(UnplacedMobRoom, IsReportedAfterATeleportThatNamesNobody)
{
    EXPECT_EQ((line_list { 3 }),
        warned_lines({ load(SCRIPT_PARAM_CH2), teleport(SCRIPT_PARAM_CH1_ROOM, 0), tell(SCRIPT_PARAM_CH2_ROOM) }));
}

TEST_F(UnplacedMobRoom, IsNotReportedForAMobThatWasPlaced)
{
    EXPECT_EQ(line_list {}, warned_lines({ load(SCRIPT_PARAM_CH3), teleport(5100, SCRIPT_PARAM_CH3), tell(SCRIPT_PARAM_CH3_ROOM) }));
    EXPECT_EQ(line_list {}, warned_lines({ load(SCRIPT_PARAM_CH3), tell(SCRIPT_PARAM_CH1_ROOM), tell(302 + 1000) })) << "other rooms";
    EXPECT_EQ(line_list {}, warned_lines({ tell(SCRIPT_PARAM_CH3_ROOM) })) << "nothing loaded";
}

/* Loaded in one branch, used in the other or after the block: ch3 may be someone else there. */
TEST_F(UnplacedMobRoom, IsNotReportedOutsideTheBlockThatLoadsTheMob)
{
    EXPECT_EQ(line_list {},
        warned_lines({ row(SCRIPT_BEGIN), load(SCRIPT_PARAM_CH3), row(SCRIPT_END_ELSE_BEGIN), tell(SCRIPT_PARAM_CH3_ROOM), row(SCRIPT_END) }));
    EXPECT_EQ(line_list {}, warned_lines({ row(SCRIPT_BEGIN), load(SCRIPT_PARAM_CH3), row(SCRIPT_END), tell(SCRIPT_PARAM_CH3_ROOM) }));
    EXPECT_EQ((line_list { 3 }),
        warned_lines({ load(SCRIPT_PARAM_CH3), row(SCRIPT_BEGIN), tell(SCRIPT_PARAM_CH3_ROOM), row(SCRIPT_END) }))
        << "inside a later block";
}

/* TELEPORT_CHAR_XL used to test a number that an earlier row had left behind, and stayed put when
 * that row had found no room or no place to wear an object. */
TEST_F(ScriptRoom, TeleportXlIsNotStoppedByWhatAnEarlierRowDidNotFind)
{
    const std::vector<script_row> rows_that_find_nothing = {
        { SCRIPT_TELEPORT_CHAR, { 4999, SCRIPT_PARAM_CH2 }, "" },
        { SCRIPT_DO_WEAR, { SCRIPT_PARAM_CH2, SCRIPT_PARAM_OB3 }, "" }
    };
    for (const script_row& earlier_row : rows_that_find_nothing) {
        run({ earlier_row, { SCRIPT_TELEPORT_CHAR_XL, { SCRIPT_PARAM_RM1, SCRIPT_PARAM_CH2 }, "" } });
        EXPECT_EQ(SECOND_ROOM, m_mob->in_room) << "after command " << earlier_row.command_type;
        char_from_room(m_mob);
        char_to_room(m_mob, 0);
    }
}

TEST_F(ScriptRoom, TypedRoomMovesACharacterWithBothTeleports)
{
    for (const int command_type : { SCRIPT_TELEPORT_CHAR, SCRIPT_TELEPORT_CHAR_X }) {
        run({ { command_type, { SECOND_ROOM_VNUM, SCRIPT_PARAM_CH2 }, "" } });
        EXPECT_EQ(SECOND_ROOM, m_mob->in_room) << "command " << command_type;
        run({ { command_type, { FIRST_ROOM_VNUM, SCRIPT_PARAM_CH2 }, "" } });
        EXPECT_EQ(0, m_mob->in_room) << "command " << command_type;
        run({ { command_type, { 4999, SCRIPT_PARAM_CH2 }, "" } });
        EXPECT_EQ(0, m_mob->in_room) << "a room that does not exist, command " << command_type;
    }
}

/* ---- Typed numbers ---- */

TEST_F(ScriptOperand, TypedNumbersAreComparedOnEitherSide)
{
    m_info.ints[0] = 7;
    for (const int typed : { -3, 0, 6, 7, 8, 110, 953, SCRIPT_NUMBER_LIMIT, -SCRIPT_NUMBER_LIMIT }) {
        const auto outcome = [](bool holds) { return holds ? if_outcome::ran : if_outcome::skipped; };
        const int field = script_typed_number(typed);
        EXPECT_EQ(outcome(7 == typed), run_if(SCRIPT_IF_INT_EQUAL, SCRIPT_PARAM_INT1, field)) << "7 = " << typed;
        EXPECT_EQ(outcome(7 < typed), run_if(SCRIPT_IF_INT_LESS, SCRIPT_PARAM_INT1, field)) << "7 < " << typed;
        EXPECT_EQ(outcome(7 > typed), run_if(SCRIPT_IF_INT_GREATER, SCRIPT_PARAM_INT1, field)) << "7 > " << typed;
        EXPECT_EQ(outcome(typed == 7), run_if(SCRIPT_IF_INT_EQUAL, field, SCRIPT_PARAM_INT1)) << typed << " = 7";
        EXPECT_EQ(outcome(typed < 7), run_if(SCRIPT_IF_INT_LESS, field, SCRIPT_PARAM_INT1)) << typed << " < 7";
        EXPECT_EQ(outcome(typed > 7), run_if(SCRIPT_IF_INT_GREATER, field, SCRIPT_PARAM_INT1)) << typed << " > 7";
    }
}

/* 100 to 999 is where the variables' own numbers lie: 110 is ch1.level, 953 is int1. */
TEST_F(ScriptOperand, TypedNumberIsNeverReadAsAVariable)
{
    for (int number = 0; number <= 1000; ++number) {
        EXPECT_FALSE(get_param_text(script_typed_number(number))) << number;
        EXPECT_FALSE(is_script_number_variable(script_typed_number(number))) << number;
        EXPECT_FALSE(is_script_typed_number(number)) << number;
        run({ { SCRIPT_SET_INT_SUM, { SCRIPT_PARAM_INT2, script_typed_number(number), script_typed_number(0) }, "" } });
        ASSERT_EQ(number, m_info.ints[1]);
    }
}

TEST_F(ScriptOperand, TypedNumbersWorkInEveryMathCommand)
{
    struct expectation {
        int command_type;
        int first;
        int second;
        int result;
    };
    for (const expectation& expected : std::vector<expectation> {
             { SCRIPT_SET_INT_SUM, 7, 5, 12 }, { SCRIPT_SET_INT_SUB, 5, 7, -2 }, { SCRIPT_SET_INT_MULT, 7, -5, -35 },
             { SCRIPT_SET_INT_DIV, 7, 2, 3 }, { SCRIPT_SET_INT_DIV, 7, 0, 0 }, { SCRIPT_SET_INT_RANDOM, 4, 4, 4 } }) {
        std::fill(std::begin(m_info.ints), std::end(m_info.ints), 0);
        run({ { expected.command_type,
            { SCRIPT_PARAM_INT3, script_typed_number(expected.first), script_typed_number(expected.second) }, "" } });
        EXPECT_EQ(expected.result, m_info.ints[2])
            << "command " << expected.command_type << " of " << expected.first << " and " << expected.second;
        EXPECT_EQ(0, m_info.ints[0]) << "a typed number uses up no variable";
        EXPECT_EQ(0, m_info.ints[1]) << "a typed number uses up no variable";
    }
}

TEST_F(ScriptOperand, TypedRollUsesOnlyItsResult)
{
    m_info.ints[0] = 41;
    m_info.ints[1] = 42;
    std::array<int, 4> times_rolled {};
    for (int roll = 0; roll < 200; ++roll) {
        run({ { SCRIPT_SET_INT_RANDOM, { SCRIPT_PARAM_INT3, script_typed_number(1), script_typed_number(3) }, "" } });
        ASSERT_GE(m_info.ints[2], 1);
        ASSERT_LE(m_info.ints[2], 3);
        ++times_rolled[m_info.ints[2]];
    }
    EXPECT_GT(times_rolled[1], 0);
    EXPECT_GT(times_rolled[2], 0);
    EXPECT_GT(times_rolled[3], 0);
    EXPECT_EQ(41, m_info.ints[0]);
    EXPECT_EQ(42, m_info.ints[1]);
}

TEST_F(ScriptOperand, TypedRollOverTheWidestSpanStaysInside)
{
    for (int roll = 0; roll < 200; ++roll) {
        run({ { SCRIPT_SET_INT_RANDOM,
            { SCRIPT_PARAM_INT3, script_typed_number(-SCRIPT_NUMBER_LIMIT), script_typed_number(SCRIPT_NUMBER_LIMIT) }, "" } });
        ASSERT_GE(m_info.ints[2], -SCRIPT_NUMBER_LIMIT);
        ASSERT_LE(m_info.ints[2], SCRIPT_NUMBER_LIMIT);
    }
}

/* A world file edited by hand can hold a typed number as the result: nothing is written. */
TEST_F(ScriptOperand, TypedNumberAsTheResultWritesNothing)
{
    run({ { SCRIPT_SET_INT_SUM, { script_typed_number(111), script_typed_number(1), script_typed_number(2) }, "" },
        { SCRIPT_SET_INT_VALUE, { 8, SCRIPT_PARAM_INT2 }, "" } });
    EXPECT_EQ(100, GET_HIT(&m_player));
    EXPECT_EQ(0, m_info.ints[0]);
    EXPECT_EQ(8, m_info.ints[1]) << "the script goes on";
}

/* A bare number that is not stored as a typed one, as an old world file could hold: as before. */
TEST_F(ScriptOperand, TypedNumberIsOnlyReadInItsStoredForm)
{
    EXPECT_EQ(if_outcome::script_stopped, run_if(SCRIPT_IF_INT_EQUAL, SCRIPT_PARAM_INT1, 31));
}

TEST_F(ScriptOperand, TypedNumberLeavesAnUnsetCharacterStoppingTheScript)
{
    EXPECT_EQ(if_outcome::script_stopped, run_if(SCRIPT_IF_INT_LESS, SCRIPT_PARAM_CH3_LEVEL, script_typed_number(31)));
}

TEST_P(ScriptHitPoints, TypedMathWritesTheHitPointsWithTheSameHandling)
{
    run({ { SCRIPT_SET_INT_SUB, { m_hit, m_hit, script_typed_number(30) }, "" } });
    EXPECT_EQ(70, GET_HIT(m_target));
    EXPECT_EQ(POSITION_STANDING, GET_POS(m_target));

    run({ { SCRIPT_SET_INT_SUB, { m_hit, m_hit, script_typed_number(70) }, "" } });
    EXPECT_EQ(0, GET_HIT(m_target));
    EXPECT_EQ(POSITION_STUNNED, GET_POS(m_target)) << "the position follows a drop to 0";

    run({ { SCRIPT_SET_INT_SUM, { m_hit, script_typed_number(25), script_typed_number(0) }, "" } });
    EXPECT_EQ(25, GET_HIT(m_target));
    EXPECT_EQ(POSITION_STANDING, GET_POS(m_target)) << "and a heal";
}

/* ---- Typed rooms ---- */

TEST_F(ScriptRoom, TypedRoomIsReachedByEveryRow)
{
    EXPECT_EQ(EVERY_ROOM_ROW, rows_that_reach_the_second_room(SECOND_ROOM_VNUM));
}

TEST_F(ScriptRoom, TypedRoomThatDoesNotExistReachesNone)
{
    EXPECT_EQ(std::vector<std::string> {}, rows_that_reach_the_second_room(4999));
    EXPECT_EQ(std::vector<std::string> {}, rows_that_reach_the_second_room(-1));
}

TEST_F(ScriptRoom, TypedRoomThatDoesNotExistIsReportedWithItsLine)
{
    script_data row {};
    row.command_type = SCRIPT_SEND_TO_ROOM;
    row.number = 14;
    row.param[0] = 4999;
    char text[] = "Hello.";
    row.text = text;
    testing::internal::CaptureStderr();
    run_script(&m_info, &row);
    const std::string logged = testing::internal::GetCapturedStderr();
    EXPECT_NE(std::string::npos, logged.find("line 14 (send to room): room vnum 4999 not found")) << logged;
    EXPECT_EQ(logged.find("SCRIPT ERROR"), logged.rfind("SCRIPT ERROR")) << "reported once: " << logged;
}

TEST_F(ScriptRoom, TypedRoomThatDoesNotExistIsReportedOnceByEachTeleport)
{
    for (const int command_type : { SCRIPT_TELEPORT_CHAR, SCRIPT_TELEPORT_CHAR_X, SCRIPT_TELEPORT_CHAR_XL }) {
        testing::internal::CaptureStderr();
        run({ { command_type, { 4999, SCRIPT_PARAM_CH2 }, "" } });
        const std::string logged = testing::internal::GetCapturedStderr();
        EXPECT_NE(std::string::npos, logged.find("room vnum 4999 not found")) << logged;
        EXPECT_EQ(logged.find("SCRIPT ERROR"), logged.rfind("SCRIPT ERROR")) << "command " << command_type << ": " << logged;
        EXPECT_EQ(0, m_mob->in_room);
    }
}

/* The boot and /implement check names a typed room that does not exist, and nothing else. */
TEST_F(ScriptRoom, TypedRoomIsCheckedAtBootInEveryRow)
{
    struct room_field {
        int command_type;
        int field;
    };
    for (const room_field& checked : std::vector<room_field> {
             { SCRIPT_SEND_TO_ROOM, 0 }, { SCRIPT_SEND_TO_ROOM_X, 0 }, { SCRIPT_ASSIGN_ROOM, 2 },
             { SCRIPT_OBJ_TO_ROOM, 1 }, { SCRIPT_OBJ_FROM_ROOM, 1 }, { SCRIPT_SET_EXIT_STATE, 2 },
             { SCRIPT_CHANGE_EXIT_TO, 0 }, { SCRIPT_CHANGE_EXIT_TO, 2 }, { SCRIPT_IF_ROOM_SUNLIT, 0 },
             { SCRIPT_TELEPORT_CHAR, 0 }, { SCRIPT_TELEPORT_CHAR_X, 0 }, { SCRIPT_TELEPORT_CHAR_XL, 0 } }) {
        for (const int room : { 4999, SECOND_ROOM_VNUM, SCRIPT_PARAM_CH1_ROOM, 0 }) {
            scripted_room::body_line line { checked.command_type, nullptr, {} };
            line.parameters[checked.field] = room;
            install_script(ON_ENTER, { line });
            testing::internal::CaptureStderr();
            check_script_vnums(0, nullptr);
            const std::string logged = testing::internal::GetCapturedStderr();
            EXPECT_EQ(room == 4999, logged.find("not found") != std::string::npos)
                << "command " << checked.command_type << ", field " << checked.field << ", room " << room << ": " << logged;
        }
    }
}

TEST_F(ScriptRoom, VariableNamesTheRoomInBothTeleports)
{
    for (const int command_type : { SCRIPT_TELEPORT_CHAR, SCRIPT_TELEPORT_CHAR_X }) {
        run({ { command_type, { SCRIPT_PARAM_CH1_ROOM, SCRIPT_PARAM_CH2 }, "" } });
        EXPECT_EQ(SECOND_ROOM, m_mob->in_room) << "command " << command_type;
        run({ { command_type, { FIRST_ROOM_VNUM, SCRIPT_PARAM_CH2 }, "" } });
        run({ { command_type, { SCRIPT_PARAM_CH3_ROOM, SCRIPT_PARAM_CH2 }, "" } });
        EXPECT_EQ(0, m_mob->in_room) << "ch3 is not set, command " << command_type;
    }
}

TEST_F(ScriptRoom, VariableNamesTheRoomAnExitWillLeadTo)
{
    m_info.ch[2] = m_mob; // in the first room
    world[SECOND_ROOM].dir_option[SOUTH]->to_room = SECOND_ROOM;
    run({ { SCRIPT_CHANGE_EXIT_TO, { SCRIPT_PARAM_CH1_ROOM, SOUTH, SCRIPT_PARAM_CH3_ROOM }, "" } });
    EXPECT_EQ(0, world[SECOND_ROOM].dir_option[SOUTH]->to_room);
}

/* ---- The editor ---- */

class ScriptEditorOperand : public ScriptOperand {
protected:
    void TearDown() override
    {
        close_editor();
        ScriptOperand::TearDown();
    }

    void close_editor()
    {
        if (m_player.temp) {
            free_script(&m_player);
        }
    }

    /* Opens an editor on one row of this type and answers its /4 prompt; returns what the
     * builder is sent after the answer. */
    std::string answer(int command_type, const char* typed)
    {
        close_editor();
        shape_script* editor = nullptr;
        CREATE1(editor, shape_script);
        editor->procedure = SHAPE_EDIT;
        SET_BIT(editor->flags, SHAPE_SCRIPT_LOADED);
        editor->name = str_dup("test");
        editor->description = str_dup("test");
        CREATE1(editor->root, script_data);
        editor->root->number = 1;
        editor->root->command_type = command_type;
        editor->root->text = str_dup("text");
        editor->script = editor->root;
        m_player.temp = editor;
        return answer_again(typed);
    }

    /* Answers the /4 prompt of the row that is open. */
    std::string answer_again(const char* typed)
    {
        shape_script* const editor = SHAPE_SCRIPT(&m_player);
        REMOVE_BIT(editor->flags, SHAPE_DIGIT_ACTIVE);
        editor->editflag = 0;
        clear_output();
        char field[] = "4";
        shape_center_script(&m_player, field);
        m_prompt = output();
        clear_output();
        std::string line = typed;
        shape_center_script(&m_player, line.data());
        return output();
    }

    int stored(int field) const { return SHAPE_SCRIPT(&m_player)->root->param[field]; }

    std::string listed()
    {
        clear_output();
        show_command(&m_player, SHAPE_SCRIPT(&m_player)->root);
        return output();
    }

    void clear_output()
    {
        m_descriptor.output[0] = '\0';
        m_descriptor.bufptr = 0;
        m_descriptor.bufspace = SMALL_BUFSIZE - 1;
    }

    // What the last /4 showed before its answer.
    std::string m_prompt;
};

TEST_F(ScriptEditorOperand, StoresTypedNumbersInComparisonsAndMath)
{
    for (const int command_type : { SCRIPT_IF_INT_EQUAL, SCRIPT_IF_INT_LESS, SCRIPT_IF_INT_GREATER }) {
        answer(command_type, "ch1.level 110");
        EXPECT_EQ(SCRIPT_PARAM_CH1_LEVEL, stored(0));
        EXPECT_EQ(script_typed_number(110), stored(1));
        EXPECT_NE(std::string::npos, listed().find("ch1.level")) << listed();
        EXPECT_NE(std::string::npos, listed().find("110")) << listed();
        answer(command_type, "0 INT2");
        EXPECT_EQ(script_typed_number(0), stored(0));
        EXPECT_EQ(SCRIPT_PARAM_INT2, stored(1));
    }
    for (const int command_type : { SCRIPT_SET_INT_SUM, SCRIPT_SET_INT_SUB, SCRIPT_SET_INT_MULT, SCRIPT_SET_INT_DIV,
             SCRIPT_SET_INT_RANDOM }) {
        answer(command_type, "ch2.hit -1 100");
        EXPECT_EQ(SCRIPT_PARAM_CH2_HIT, stored(0));
        EXPECT_EQ(script_typed_number(-1), stored(1));
        EXPECT_EQ(script_typed_number(100), stored(2));
        EXPECT_NE(std::string::npos, listed().find("ch2.hit = ")) << listed();
        EXPECT_NE(std::string::npos, listed().find("-1")) << listed();
    }
}

TEST_F(ScriptEditorOperand, StoresAndListsTheSideOfEachCharacter)
{
    answer(SCRIPT_IF_INT_EQUAL, "ch1.side CH2.SIDE");
    EXPECT_EQ(SCRIPT_PARAM_CH1_SIDE, stored(0));
    EXPECT_EQ(SCRIPT_PARAM_CH2_SIDE, stored(1));
    EXPECT_NE(std::string::npos, listed().find("ch1.side")) << listed();
    EXPECT_NE(std::string::npos, listed().find("ch2.side")) << listed();
    answer(SCRIPT_IF_INT_EQUAL, "ch3.side 3");
    EXPECT_EQ(SCRIPT_PARAM_CH3_SIDE, stored(0));
    EXPECT_EQ(script_typed_number(3), stored(1));
    EXPECT_NE(std::string::npos, listed().find("ch3.side")) << listed();

    EXPECT_NE(std::string::npos, answer(SCRIPT_SET_INT_SUM, "ch1.side 1 2").find("The result must be int1-3 or chN.hit."));
}

/* Live scripts wait 120 and 220 pulses, the numbers that stand for a side in other fields. */
TEST_F(ScriptEditorOperand, ListsAWaitOf120AsANumber)
{
    answer(SCRIPT_DO_WAIT, "120");
    EXPECT_EQ(120, stored(0));
    EXPECT_NE(std::string::npos, listed().find("120")) << listed();
    EXPECT_EQ(std::string::npos, listed().find("side")) << listed();
}

/* The comparisons take typed numbers, so their prompt must not warn against one. */
TEST_F(ScriptEditorOperand, ComparisonPromptsDoNotWarnAgainstTypedNumbers)
{
    for (const int command_type : { SCRIPT_IF_INT_EQUAL, SCRIPT_IF_INT_LESS, SCRIPT_IF_INT_GREATER }) {
        answer(command_type, "int1 1");
        EXPECT_EQ(std::string::npos, m_prompt.find("a typed number stops the script")) << m_prompt;
    }
}

TEST_F(ScriptEditorOperand, ShowsTheTypedNumberAtTheNextPromptAndABlankKeepsIt)
{
    answer(SCRIPT_IF_INT_EQUAL, "int1 0");
    answer_again("");
    EXPECT_NE(std::string::npos, m_prompt.find("Current: int1 0 ")) << m_prompt;
    EXPECT_EQ(script_typed_number(0), stored(1));

    answer(SCRIPT_IF_INT_EQUAL, "int1");
    EXPECT_EQ(0, stored(1));
    answer_again("");
    EXPECT_NE(std::string::npos, m_prompt.find("Current: int1 (unset) ")) << m_prompt;
}

TEST_F(ScriptEditorOperand, RefusesWhatANumberFieldCannotUse)
{
    for (const char* const typed : { "int1 ob1", "ch1 5", "int1 str1", "int1 ch1.room", "int1 abc", "int1 5x",
             "int1 900000001", "int1 -900000001", "int1 99999999999999999999" }) {
        EXPECT_NE(std::string::npos, answer(SCRIPT_IF_INT_EQUAL, typed).find("dropped.")) << typed;
        EXPECT_EQ(0, stored(0)) << typed;
        EXPECT_EQ(0, stored(1)) << typed;
    }
}

TEST_F(ScriptEditorOperand, RefusesAResultThatCannotBeWritten)
{
    for (const char* const typed : { "5 int1 int2", "953 int1 int2", "ch1.level int1 int2", "ob1.vnum 1 2", "ch1 1 2" }) {
        EXPECT_NE(std::string::npos, answer(SCRIPT_SET_INT_SUM, typed).find("The result must be int1-3 or chN.hit."))
            << typed;
        EXPECT_EQ(0, stored(0)) << typed;
    }
}

TEST_F(ScriptEditorOperand, StoresATypedRoomInEveryRoomField)
{
    struct room_answer {
        int command_type;
        const char* typed;
        int field;
    };
    for (const room_answer& expected : std::vector<room_answer> {
             { SCRIPT_SEND_TO_ROOM, "5101 ch1.name", 0 }, { SCRIPT_SEND_TO_ROOM_X, "5101 ch1", 0 },
             { SCRIPT_ASSIGN_ROOM, "100 ob1 5101 int1", 2 }, { SCRIPT_OBJ_TO_ROOM, "ob1 5101", 1 },
             { SCRIPT_OBJ_FROM_ROOM, "ob1 5101", 1 }, { SCRIPT_SET_EXIT_STATE, "5101", 2 },
             { SCRIPT_CHANGE_EXIT_TO, "5101 0 5100", 0 }, { SCRIPT_CHANGE_EXIT_TO, "5100 0 5101", 2 },
             { SCRIPT_IF_ROOM_SUNLIT, "5101", 0 }, { SCRIPT_TELEPORT_CHAR, "5101 ch1", 0 },
             { SCRIPT_TELEPORT_CHAR_X, "5101 ch1", 0 }, { SCRIPT_TELEPORT_CHAR_XL, "5101 ch1", 0 } }) {
        answer(expected.command_type, expected.typed);
        EXPECT_EQ(SECOND_ROOM_VNUM, stored(expected.field)) << expected.typed;
        EXPECT_NE(std::string::npos, listed().find("5101")) << listed();

        std::string with_variable = expected.typed;
        with_variable.replace(with_variable.find("5101"), 4, "ch2.room");
        answer(expected.command_type, with_variable.c_str());
        EXPECT_EQ(SCRIPT_PARAM_CH2_ROOM, stored(expected.field)) << with_variable;
        EXPECT_NE(std::string::npos, listed().find("ch2.room")) << listed();
    }
}

TEST_F(ScriptEditorOperand, RefusesWhatARoomFieldCannotUse)
{
    for (const char* const typed : { "ob1 ch1", "ob1 int1", "ob1 -5", "ob1 abc" }) {
        EXPECT_NE(std::string::npos, answer(SCRIPT_OBJ_TO_ROOM, typed).find("Must be a room vnum")) << typed;
        EXPECT_EQ(0, stored(1)) << typed;
    }
    EXPECT_NE(std::string::npos,
        answer(SCRIPT_OBJ_TO_ROOM, "ob1 102").find("Room 102 cannot be used: that number means ch1.room."));
    EXPECT_EQ(0, stored(1));
}

TEST_F(ScriptEditorOperand, StoresAndListsSignals)
{
    answer(SCRIPT_SIGNAL_ROOM, "ch1 5101 ch2.name");
    EXPECT_EQ(SCRIPT_PARAM_CH1, stored(0));
    EXPECT_EQ(SECOND_ROOM_VNUM, stored(1));
    EXPECT_EQ(SCRIPT_PARAM_CH2_NAME, stored(2));
    EXPECT_NE(std::string::npos, listed().find("text from: ch1, room: 5101 (ch2.name)")) << listed();
    answer(SCRIPT_SIGNAL_ROOM, "ch1 ch2.room");
    EXPECT_EQ(SCRIPT_PARAM_CH2_ROOM, stored(1));
    EXPECT_NE(std::string::npos, answer(SCRIPT_SIGNAL_ROOM, "ch1 ch2").find("Must be a room vnum"));

    answer(SCRIPT_SIGNAL_CHAR, "ch2 ch1");
    EXPECT_EQ(SCRIPT_PARAM_CH2, stored(0));
    EXPECT_EQ(SCRIPT_PARAM_CH1, stored(1));
    EXPECT_NE(std::string::npos, listed().find("text from: ch2, to: ch1")) << listed();
}

TEST_F(ScriptEditorOperand, KnowsTheNamesOfTheSignalCommandsAndTriggers)
{
    struct named_command {
        const char* name;
        int command_type;
    };
    for (const named_command& expected : std::vector<named_command> {
             { "SIGNAL_ROOM", SCRIPT_SIGNAL_ROOM }, { "SIGNAL_CHAR", SCRIPT_SIGNAL_CHAR },
             { "ON_HEAR_SIGNAL", ON_HEAR_SIGNAL } }) {
        EXPECT_EQ(expected.command_type, get_command(expected.name)) << expected.name;
        // The /3 prompt offers it, which is also how %h finds its help page.
        EXPECT_STREQ(expected.name, script_type_name(expected.command_type));
        answer(expected.command_type, "ch1");
        EXPECT_NE(std::string::npos, listed().find(expected.name)) << listed();
    }
}

/* What /save writes, which load_scripts reads back as the same whole numbers. */
TEST_F(ScriptEditorOperand, SavesATypedNumberAsPlainDigits)
{
    answer(SCRIPT_SET_INT_RANDOM, "int3 -1 100");
    FILE* const file = std::tmpfile();
    ASSERT_NE(nullptr, file);
    write_script(file, &m_player);
    std::rewind(file);
    std::string saved;
    for (int character = std::fgetc(file); character != EOF; character = std::fgetc(file)) {
        saved.push_back(static_cast<char>(character));
    }
    std::fclose(file);
    EXPECT_NE(std::string::npos, saved.find("69 1 955 999999999 1000000100 0 0 0\n")) << saved;
}

} // namespace
