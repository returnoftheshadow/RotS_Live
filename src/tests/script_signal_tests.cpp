/* Signals that mob scripts hear (script.cpp).
 *
 * SIGNAL_ROOM and SIGNAL_CHAR set off ON_HEAR_SIGNAL as a say sets off ON_HEAR_SAY: ch1 is the mob,
 * ch2 who it is from and str1 the text. */
#include "scripted_room_fixture.h"

#include <array>
#include <string>
#include <vector>

ACMD(do_say);
int run_script(struct info_script* info, struct script_data* position);
void continue_char_script(char_data* ch);

namespace {

using scripted_room::body_line;
using scripted_room::OTHER_SCRIPT_VNUM;
using scripted_room::SCRIPT_VNUM;
using scripted_room::ScriptedRoomFixture;
using scripted_room::SECOND_ROOM;
using scripted_room::SECOND_ROOM_VNUM;
using scripted_room::THIRD_SCRIPT_VNUM;

/* What the listener's script tells the player, with the text it heard. */
constexpr const char* HEARD_MESSAGE = "Heard <%s>.";

class ScriptSignal : public ScriptedRoomFixture {
protected:
    void SetUp() override
    {
        ScriptedRoomFixture::SetUp();
        link_second_room();
    }

    /* A block that tells ch2, who the words are from, what str1 holds. */
    static scripted_room::trigger_block reports_to_ch2(int trigger_type)
    {
        return { trigger_type, { { SCRIPT_SEND_TO_CHAR, HEARD_MESSAGE, { SCRIPT_PARAM_CH2, SCRIPT_PARAM_STR1 } } } };
    }

    /* A block that tells the player's room what str1 holds, whoever it is from. */
    static scripted_room::trigger_block reports_to_the_room(int trigger_type)
    {
        return { trigger_type, { { SCRIPT_SEND_TO_ROOM, HEARD_MESSAGE, { scripted_room::ROOM_VNUM, SCRIPT_PARAM_STR1 } } } };
    }

    /* Runs one row as a script of <sender>, with <target> as ch2 and <name_source> as ch3. */
    int send(int command_type, const std::array<int, 3>& parameters, const char* text, char_data* sender,
        char_data* target = nullptr, char_data* name_source = nullptr)
    {
        std::string row_text = text ? text : "";
        std::array<script_data, 2> rows {};
        rows[0].command_type = command_type;
        rows[0].number = 1;
        for (std::size_t field = 0; field < parameters.size(); ++field) {
            rows[0].param[field] = parameters[field];
        }
        rows[0].text = text ? row_text.data() : nullptr;
        rows[0].next = &rows[1];
        // Reached only when the script goes on after the row.
        rows[1].command_type = SCRIPT_RETURN_FALSE;
        rows[1].number = 2;
        rows[1].prev = &rows[0];
        info_script info {};
        info.ch[0] = sender;
        info.ch[1] = target;
        info.ch[2] = name_source;
        return run_script(&info, rows.data());
    }

    int signal_room(const char* text, char_data* sender, int room = SECOND_ROOM_VNUM)
    {
        return send(SCRIPT_SIGNAL_ROOM, { SCRIPT_PARAM_CH1, room, 0 }, text, sender);
    }

    int signal_char(const char* text, char_data* sender, char_data* target)
    {
        return send(SCRIPT_SIGNAL_CHAR, { SCRIPT_PARAM_CH1, SCRIPT_PARAM_CH2, 0 }, text, sender, target);
    }
};

/* What send() returns when the script went on after the row. */
constexpr int SCRIPT_WENT_ON = 0;

/* ---- SIGNAL_ROOM ---- */

TEST_F(ScriptSignal, RoomSignalReachesEveryScriptedMobInThatRoomOnly)
{
    install_scripts({ { SCRIPT_VNUM, { reports_to_ch2(ON_HEAR_SIGNAL) } } });
    make_mob("first", SCRIPT_VNUM, SECOND_ROOM);
    make_mob("second", SCRIPT_VNUM, SECOND_ROOM);
    make_mob("unscripted", 0, SECOND_ROOM);
    make_mob("elsewhere", SCRIPT_VNUM, 0);

    EXPECT_EQ(SCRIPT_WENT_ON, signal_room("LEVER_PULLED", &m_player));

    EXPECT_EQ(2, count_in_output("Heard <LEVER_PULLED>.")) << output();
}

TEST_F(ScriptSignal, RoomSignalTakesARoomVariable)
{
    install_scripts({ { SCRIPT_VNUM, { reports_to_ch2(ON_HEAR_SIGNAL) } } });
    make_mob("listener", SCRIPT_VNUM, 0);

    signal_room("HERE", &m_player, SCRIPT_PARAM_CH1_ROOM);

    EXPECT_EQ(1, count_in_output("Heard <HERE>."));
}

TEST_F(ScriptSignal, NobodySeesOrHearsASignal)
{
    install_scripts({ { SCRIPT_VNUM, { { ON_HEAR_SIGNAL, {} } } } });
    char_data* const listener = make_mob("listener", SCRIPT_VNUM, 0);

    signal_room("SECRET", &m_player, scripted_room::ROOM_VNUM);
    signal_char("SECRET", &m_player, listener);
    signal_char("SECRET", listener, &m_player);

    EXPECT_EQ("", output());
}

/* As with a say: a mob does not hear itself. */
TEST_F(ScriptSignal, ASenderDoesNotHearItsOwnSignal)
{
    install_scripts({ { SCRIPT_VNUM, { reports_to_the_room(ON_HEAR_SIGNAL) } } });
    char_data* const sender = make_mob("sender", SCRIPT_VNUM, SECOND_ROOM);

    signal_room("ECHO", sender);
    signal_char("ECHO", sender, sender);
    EXPECT_EQ(0, count_in_output("Heard"));

    make_mob("other", SCRIPT_VNUM, SECOND_ROOM);
    signal_room("ECHO", sender);
    EXPECT_EQ(1, count_in_output("Heard <ECHO>."));
}

/* do_say turns away a mob with intelligence below 6; a signal is not speech. */
TEST_F(ScriptSignal, AMobTooStupidToTalkCanSignal)
{
    install_scripts({ { SCRIPT_VNUM, { reports_to_the_room(ON_HEAR_SIGNAL) } } });
    char_data* const sender = make_mob("sender", 0, 0);
    sender->tmpabilities.intel = 1;
    make_mob("listener", SCRIPT_VNUM, SECOND_ROOM);

    signal_room("GRUNT", sender);

    EXPECT_EQ(1, count_in_output("Heard <GRUNT>."));
}

/* Scripts use a wait as a lock: what a waiting mob is sent is lost, as a say is. */
TEST_F(ScriptSignal, AWaitingMobMissesSignalsForGood)
{
    install_scripts({ { SCRIPT_VNUM, { reports_to_ch2(ON_HEAR_SIGNAL) } } });
    char_data* const listener = make_mob("listener", SCRIPT_VNUM, 0);
    SET_BIT(listener->specials.affected_by, AFF_WAITING);

    signal_room("NOW", &m_player, scripted_room::ROOM_VNUM);
    signal_char("NOW", &m_player, listener);
    EXPECT_EQ(0, count_in_output("Heard"));

    REMOVE_BIT(listener->specials.affected_by, AFF_WAITING);
    signal_char("AGAIN", &m_player, listener);
    EXPECT_EQ(1, count_in_output("Heard <AGAIN>."));
    EXPECT_EQ(1, count_in_output("Heard"));
}

TEST_F(ScriptSignal, ASayAndASignalEachRunOnlyTheirOwnBlock)
{
    for (const int listens_to : { ON_HEAR_SAY, ON_HEAR_SIGNAL }) {
        install_scripts({ { SCRIPT_VNUM, { reports_to_ch2(listens_to) } } });
        char_data* const listener = make_mob("listener", SCRIPT_VNUM, 0);
        const int before = count_in_output("Heard");
        signal_char("word", &m_player, listener);
        EXPECT_EQ(listens_to == ON_HEAR_SIGNAL ? 1 : 0, count_in_output("Heard") - before) << "signal, block " << listens_to;
        const int after_signal = count_in_output("Heard");
        run_command(do_say, "word");
        EXPECT_EQ(listens_to == ON_HEAR_SAY ? 1 : 0, count_in_output("Heard") - after_signal) << "say, block " << listens_to;
        extract_char(listener);
    }
}

TEST_F(ScriptSignal, TheTextTakesANameAndLosesLeadingSpacesAsASayDoes)
{
    install_scripts({ { SCRIPT_VNUM, { reports_to_ch2(ON_HEAR_SIGNAL) } } });
    char_data* const listener = make_mob("listener", SCRIPT_VNUM, SECOND_ROOM);
    char_data* const named = make_mob("Balin", 0, 0);

    send(SCRIPT_SIGNAL_ROOM, { SCRIPT_PARAM_CH1, SECOND_ROOM_VNUM, SCRIPT_PARAM_CH3_NAME }, "  %s is here", &m_player, nullptr, named);
    send(SCRIPT_SIGNAL_CHAR, { SCRIPT_PARAM_CH1, SCRIPT_PARAM_CH2, SCRIPT_PARAM_CH3_NAME }, "  %s is here", &m_player, listener, named);

    EXPECT_EQ(2, count_in_output("Heard <Balin is here>.")) << output();
}

TEST_F(ScriptSignal, ARowThatLacksSomethingSendsNothingAndTheScriptGoesOn)
{
    install_scripts({ { SCRIPT_VNUM, { reports_to_the_room(ON_HEAR_SIGNAL) } } });
    char_data* const listener = make_mob("listener", SCRIPT_VNUM, SECOND_ROOM);

    EXPECT_EQ(SCRIPT_WENT_ON, signal_room("X", nullptr)) << "nobody it is from";
    EXPECT_EQ(SCRIPT_WENT_ON, signal_char("X", nullptr, listener)) << "nobody it is from";
    EXPECT_EQ(SCRIPT_WENT_ON, signal_char("X", &m_player, nullptr)) << "nobody to hear it";
    EXPECT_EQ(SCRIPT_WENT_ON, signal_room("X", &m_player, 0)) << "no room";
    EXPECT_EQ(SCRIPT_WENT_ON, signal_room("X", &m_player, SCRIPT_PARAM_CH3_ROOM)) << "a room variable that is not set";
    for (const char* const no_text : { static_cast<const char*>(nullptr), "", "   " }) {
        EXPECT_EQ(SCRIPT_WENT_ON, signal_room(no_text, &m_player)) << "no text";
        EXPECT_EQ(SCRIPT_WENT_ON, signal_char(no_text, &m_player, listener)) << "no text";
    }

    EXPECT_EQ("", output());
}

TEST_F(ScriptSignal, ARoomThatDoesNotExistIsReportedWhenTheRowRunsAndAtBoot)
{
    install_scripts({ { SCRIPT_VNUM, { { ON_ENTER, { { SCRIPT_SIGNAL_ROOM, "X", { SCRIPT_PARAM_CH1, 4999 } } } } } } });
    testing::internal::CaptureStderr();
    EXPECT_EQ(SCRIPT_WENT_ON, signal_room("X", &m_player, 4999));
    std::string logged = testing::internal::GetCapturedStderr();
    EXPECT_NE(std::string::npos, logged.find("(signal room): room vnum 4999 not found")) << logged;

    testing::internal::CaptureStderr();
    check_script_vnums(0, nullptr);
    logged = testing::internal::GetCapturedStderr();
    EXPECT_NE(std::string::npos, logged.find("(signal room): room vnum 4999 not found")) << logged;
}

/* ---- SIGNAL_CHAR ---- */

TEST_F(ScriptSignal, CharSignalReachesOnlyThatMobWhereverItIs)
{
    install_scripts({ { SCRIPT_VNUM, { reports_to_ch2(ON_HEAR_SIGNAL) } } });
    char_data* const target = make_mob("target", SCRIPT_VNUM, SECOND_ROOM);
    make_mob("neighbour", SCRIPT_VNUM, SECOND_ROOM);

    EXPECT_EQ(SCRIPT_WENT_ON, signal_char("READY", &m_player, target));

    EXPECT_EQ(1, count_in_output("Heard <READY>."));
}

/* ---- Scripts that remove someone, and scripts that answer ---- */

/* The witness hears the words from nobody: a comparison with an unset ch2 stops its script. */
TEST_F(ScriptSignal, LaterListenersStillHearASenderAListenerRemoved)
{
    install_scripts({ { SCRIPT_VNUM, { { ON_HEAR_SIGNAL, { { SCRIPT_EXTRACT_CHAR, nullptr, { SCRIPT_PARAM_CH2 } } } } } },
        { OTHER_SCRIPT_VNUM,
            { { ON_HEAR_SIGNAL,
                { { SCRIPT_SEND_TO_ROOM, HEARD_MESSAGE, { scripted_room::ROOM_VNUM, SCRIPT_PARAM_STR1 } },
                    { SCRIPT_IF_INT_EQUAL, nullptr, { SCRIPT_PARAM_CH2_LEVEL, SCRIPT_PARAM_CH2_LEVEL } },
                    { SCRIPT_SEND_TO_ROOM, "It is from somebody.", { scripted_room::ROOM_VNUM } } } } } } });
    char_data* const sender = make_mob("sender", 0, SECOND_ROOM);
    make_mob("remover", SCRIPT_VNUM, SECOND_ROOM);
    make_mob("witness", OTHER_SCRIPT_VNUM, SECOND_ROOM);

    signal_room("BYE", sender);

    EXPECT_EQ(1, count_in_output("Heard <BYE>.")) << output();
    EXPECT_EQ(0, count_in_output("It is from somebody."));
}

TEST_F(ScriptSignal, EveryMobThatRemovesItselfOnASignalHearsIt)
{
    install_scripts({ { SCRIPT_VNUM,
        { { ON_HEAR_SIGNAL,
            { { SCRIPT_SEND_TO_CHAR, HEARD_MESSAGE, { SCRIPT_PARAM_CH2, SCRIPT_PARAM_STR1 } },
                { SCRIPT_EXTRACT_CHAR, nullptr, { SCRIPT_PARAM_CH1 } } } } } } });
    make_mob("first", SCRIPT_VNUM, SECOND_ROOM);
    make_mob("second", SCRIPT_VNUM, SECOND_ROOM);
    make_mob("third", SCRIPT_VNUM, SECOND_ROOM);

    signal_room("LEAVE", &m_player);

    EXPECT_EQ(3, count_in_output("Heard <LEAVE>."));
    EXPECT_EQ(nullptr, world[SECOND_ROOM].people);
}

/* Each listener teleports itself away, so the room's list no longer leads on from it. */
TEST_F(ScriptSignal, EveryMobThatTeleportsItselfOnASignalHearsIt)
{
    install_scripts({ { SCRIPT_VNUM,
        { { ON_HEAR_SIGNAL,
            { { SCRIPT_SEND_TO_CHAR, HEARD_MESSAGE, { SCRIPT_PARAM_CH2, SCRIPT_PARAM_STR1 } },
                { SCRIPT_TELEPORT_CHAR, nullptr, { scripted_room::ROOM_VNUM, SCRIPT_PARAM_CH1 } } } } } } });
    const std::array<char_data*, 4> guards = { make_mob("first", SCRIPT_VNUM, SECOND_ROOM),
        make_mob("second", SCRIPT_VNUM, SECOND_ROOM), make_mob("third", SCRIPT_VNUM, SECOND_ROOM),
        make_mob("fourth", SCRIPT_VNUM, SECOND_ROOM) };
    // Someone who was never in the room the signal went to, but is where the listeners go.
    make_mob("bystander", SCRIPT_VNUM, 0);

    signal_room("COME", &m_player);

    EXPECT_EQ(4, count_in_output("Heard <COME>.")) << output();
    for (const char_data* const guard : guards) {
        EXPECT_EQ(0, guard->in_room) << guard->player.name;
    }
}

/* Going out and back in puts a mob at the end of the room's list, where it is not told again. */
TEST_F(ScriptSignal, AMobThatLeavesAndComesBackHearsASignalOnce)
{
    install_scripts({ { SCRIPT_VNUM,
        { { ON_HEAR_SIGNAL,
            { { SCRIPT_SEND_TO_CHAR, HEARD_MESSAGE, { SCRIPT_PARAM_CH2, SCRIPT_PARAM_STR1 } },
                { SCRIPT_TELEPORT_CHAR, nullptr, { scripted_room::ROOM_VNUM, SCRIPT_PARAM_CH1 } },
                { SCRIPT_TELEPORT_CHAR, nullptr, { SECOND_ROOM_VNUM, SCRIPT_PARAM_CH1 } } } } } } });
    make_mob("first", SCRIPT_VNUM, SECOND_ROOM);
    make_mob("second", SCRIPT_VNUM, SECOND_ROOM);
    make_mob("third", SCRIPT_VNUM, SECOND_ROOM);

    signal_room("BOUNCE", &m_player);

    EXPECT_EQ(3, count_in_output("Heard <BOUNCE>.")) << output();
}

/* The first listener sends the sender away, who is next in the room: the one after still hears. */
TEST_F(ScriptSignal, AMobAfterOneThatAListenerSentAwayStillHears)
{
    install_scripts({ { SCRIPT_VNUM,
                          { { ON_HEAR_SIGNAL,
                              { { SCRIPT_TELEPORT_CHAR, nullptr, { scripted_room::ROOM_VNUM, SCRIPT_PARAM_CH2 } },
                                  { SCRIPT_TELEPORT_CHAR, nullptr, { scripted_room::ROOM_VNUM, SCRIPT_PARAM_CH1 } } } } } },
        { OTHER_SCRIPT_VNUM, { reports_to_the_room(ON_HEAR_SIGNAL) } } });
    make_mob("mover", SCRIPT_VNUM, SECOND_ROOM);
    char_data* const sender = make_mob("sender", 0, SECOND_ROOM);
    make_mob("witness", OTHER_SCRIPT_VNUM, SECOND_ROOM);

    signal_room("GO", sender);

    EXPECT_EQ(1, count_in_output("Heard <GO>.")) << output();
}

/* The mob whose script signals is removed by the listener: the rest of its script has no ch1. */
TEST_F(ScriptSignal, AScriptWhoseOwnMobTheListenerRemovedGoesOnWithoutIt)
{
    install_scripts({ { SCRIPT_VNUM,
                          { { ON_HEAR_SAY,
                              { { SCRIPT_SIGNAL_CHAR, "DONE", { SCRIPT_PARAM_CH1, SCRIPT_PARAM_CH2 } },
                                  { SCRIPT_SIGNAL_ROOM, "DONE", { SCRIPT_PARAM_CH1, SECOND_ROOM_VNUM } },
                                  { SCRIPT_SIGNAL_ROOM, "AFTER", { SCRIPT_PARAM_CH1, scripted_room::ROOM_VNUM } },
                                  { SCRIPT_SEND_TO_ROOM, "The script went on.", { scripted_room::ROOM_VNUM } } } } } },
        { OTHER_SCRIPT_VNUM, { { ON_HEAR_SIGNAL, { { SCRIPT_EXTRACT_CHAR, nullptr, { SCRIPT_PARAM_CH2 } } } } } },
        { THIRD_SCRIPT_VNUM, { reports_to_the_room(ON_HEAR_SIGNAL) } } });
    make_mob("sender", SCRIPT_VNUM, 0);
    make_mob("bystander", THIRD_SCRIPT_VNUM, 0);
    make_mob("remover", OTHER_SCRIPT_VNUM, SECOND_ROOM);

    run_command(do_say, "go");

    EXPECT_EQ(0, count_in_output("Heard <AFTER>."));
    EXPECT_EQ(1, count_in_output("The script went on."));
}

/* The listener answers whoever it is from. */
TEST_F(ScriptSignal, AListenerCanAnswerTheSender)
{
    install_scripts({ { SCRIPT_VNUM,
                          { { ON_HEAR_SIGNAL, { { SCRIPT_SIGNAL_CHAR, "PONG", { SCRIPT_PARAM_CH1, SCRIPT_PARAM_CH2 } } } } } },
        { OTHER_SCRIPT_VNUM, { reports_to_the_room(ON_HEAR_SIGNAL) } } });
    char_data* const asker = make_mob("asker", OTHER_SCRIPT_VNUM, 0);
    make_mob("answerer", SCRIPT_VNUM, SECOND_ROOM);

    signal_room("PING", asker);

    EXPECT_EQ(1, count_in_output("Heard <PONG>."));
}

/* Two mobs that answer each other for ever are stopped by the limit on scripts inside scripts. */
TEST_F(ScriptSignal, TwoMobsThatAnswerEachOtherForEverAreStopped)
{
    install_scripts({ { SCRIPT_VNUM,
        { { ON_HEAR_SIGNAL, { { SCRIPT_SIGNAL_CHAR, "PONG", { SCRIPT_PARAM_CH1, SCRIPT_PARAM_CH2 } } } } } } });
    char_data* const first = make_mob("first", SCRIPT_VNUM, 0);
    char_data* const second = make_mob("second", SCRIPT_VNUM, SECOND_ROOM);

    testing::internal::CaptureStderr();
    signal_char("PING", first, second);
    const std::string logged = testing::internal::GetCapturedStderr();

    EXPECT_NE(std::string::npos, logged.find("not run: too many scripts are running")) << logged;
}

/* ---- A mob that is answered in the middle of its own script ---- */

/* Guard is given a stone by the visitor (ch2, ob1), signals Captain in the second room and then
 * reports its variables. Captain answers at once, so Guard's ON_HEAR_SIGNAL rows run in the middle
 * of Guard's first script, which then goes on with its own variables. */
class ScriptSignalAnswer : public ScriptSignal {
protected:
    void SetUp() override
    {
        ScriptSignal::SetUp();
        m_guard = make_mob("guard", SCRIPT_VNUM, 0);
        m_captain = make_mob("captain", OTHER_SCRIPT_VNUM, SECOND_ROOM);
        m_visitor = make_mob("visitor", THIRD_SCRIPT_VNUM, 0);
    }

    static body_line tell_room(const char* text, int text_value = 0)
    {
        return { SCRIPT_SEND_TO_ROOM, text, { scripted_room::ROOM_VNUM, text_value } };
    }

    /* Installs the three scripts, with <when_answered> as Guard's ON_HEAR_SIGNAL rows, and has
     * the visitor give Guard the stone. */
    void run_guard(std::vector<body_line> when_answered, std::vector<body_line> after_the_answer = {})
    {
        std::vector<body_line> guard_rows = { { SCRIPT_ASSIGN_STR, "my own text", { SCRIPT_PARAM_STR2 } },
            { SCRIPT_SET_INT_VALUE, nullptr, { 5, SCRIPT_PARAM_INT1 } },
            { SCRIPT_SIGNAL_ROOM, "INTRUDER", { SCRIPT_PARAM_CH1, SECOND_ROOM_VNUM } },
            tell_room("ch2 [%s]", SCRIPT_PARAM_CH2_NAME), tell_room("ob1 [%s]", SCRIPT_PARAM_OB1_NAME),
            tell_room("str2 [%s]", SCRIPT_PARAM_STR2) };
        guard_rows.insert(guard_rows.end(), after_the_answer.begin(), after_the_answer.end());
        install_scripts({ { SCRIPT_VNUM, { { ON_RECEIVE, guard_rows }, { ON_HEAR_SIGNAL, std::move(when_answered) } } },
            { OTHER_SCRIPT_VNUM,
                { { ON_HEAR_SIGNAL, { { SCRIPT_SIGNAL_CHAR, "COMING", { SCRIPT_PARAM_CH1, SCRIPT_PARAM_CH2 } } } } } },
            { THIRD_SCRIPT_VNUM, { { ON_HEAR_SIGNAL, { { SCRIPT_EXTRACT_CHAR, nullptr, { SCRIPT_PARAM_CH1 } } } } } } });
        obj_data* const stone = make_object(scripted_room::STONE_VNUM, 0);
        obj_to_char(stone, m_guard);
        call_trigger(ON_RECEIVE, m_guard, m_visitor, stone);
    }

    char_data* m_guard = nullptr;
    char_data* m_captain = nullptr;
    char_data* m_visitor = nullptr;
};

TEST_F(ScriptSignalAnswer, TheFirstScriptGoesOnWithItsOwnVariables)
{
    run_guard({ tell_room("Guard hears [%s]", SCRIPT_PARAM_STR1), tell_room("from [%s]", SCRIPT_PARAM_CH2_NAME),
        tell_room("ob1 is empty [%s]", SCRIPT_PARAM_OB1_NAME) });

    EXPECT_TRUE(output_has("Guard hears [COMING]")) << output();
    EXPECT_TRUE(output_has("from [captain]")) << output();
    EXPECT_TRUE(output_has("ob1 is empty []")) << "the answer's own run starts as any trigger does: " << output();
    EXPECT_TRUE(output_has("ch2 [visitor]")) << output();
    EXPECT_TRUE(output_has("ob1 [a grey stone]")) << output();
    EXPECT_TRUE(output_has("str2 [my own text]")) << output();
    EXPECT_LT(output().find("Guard hears"), output().find("ch2 [visitor]")) << "the answer is heard at once";
}

/* Numbers belong to the mob: both scripts see them, so an answer can leave a note. */
TEST_F(ScriptSignalAnswer, NumbersAreStillSharedByBothScripts)
{
    run_guard({ { SCRIPT_SET_INT_SUM, nullptr, { SCRIPT_PARAM_INT2, SCRIPT_PARAM_INT1, script_typed_number(1) } } });

    EXPECT_EQ(5, m_guard->specials.script_info->ints[0]);
    EXPECT_EQ(6, m_guard->specials.script_info->ints[1]);
}

TEST_F(ScriptSignalAnswer, ACharacterRemovedDuringTheAnswerIsNobodyAfterwards)
{
    run_guard({ { SCRIPT_SIGNAL_ROOM, "GO", { SCRIPT_PARAM_CH1, scripted_room::ROOM_VNUM } } });

    EXPECT_FALSE(is_in_game(m_visitor));
    EXPECT_TRUE(output_has("ch2 []")) << output();
    EXPECT_TRUE(output_has("ob1 [a grey stone]")) << output();
}

TEST_F(ScriptSignalAnswer, AnObjectRemovedDuringTheAnswerIsNothingAfterwards)
{
    run_guard({ { SCRIPT_ASSIGN_INV, nullptr,
                    { scripted_room::STONE_VNUM, SCRIPT_PARAM_OB2, SCRIPT_PARAM_CH1, SCRIPT_PARAM_INT3 } },
        { SCRIPT_EXTRACT_OBJ, nullptr, { SCRIPT_PARAM_OB2 } } });

    EXPECT_EQ(nullptr, m_guard->carrying);
    EXPECT_TRUE(output_has("ob1 []")) << output();
    EXPECT_TRUE(output_has("ch2 [visitor]")) << output();
}

/* The first script goes on without its mob, as it does after a say. */
TEST_F(ScriptSignalAnswer, AMobRemovedByItsOwnAnswerLeavesTheRestOfItsVariables)
{
    run_guard({ { SCRIPT_EXTRACT_CHAR, nullptr, { SCRIPT_PARAM_CH1 } } }, { tell_room("ch1 [%s]", SCRIPT_PARAM_CH1_NAME) });

    EXPECT_FALSE(is_in_game(m_guard));
    EXPECT_TRUE(output_has("ch1 []")) << output();
    EXPECT_TRUE(output_has("ch2 [visitor]")) << output();
    EXPECT_TRUE(output_has("str2 [my own text]")) << output();
}

/* A wait in the answering rows resumes them, not the first script, which has run to its end. */
TEST_F(ScriptSignalAnswer, AWaitInTheAnswerResumesTheAnswer)
{
    run_guard({ { SCRIPT_DO_WAIT, nullptr, { 4 } }, tell_room("The answer goes on.") });
    EXPECT_TRUE(output_has("ch2 [visitor]")) << output();
    EXPECT_FALSE(output_has("The answer goes on."));
    ASSERT_TRUE(IS_AFFECTED(m_guard, AFF_WAITING));

    REMOVE_BIT(m_guard->specials.affected_by, AFF_WAITING);
    continue_char_script(m_guard);
    EXPECT_EQ(1, count_in_output("The answer goes on."));
    EXPECT_EQ(1, count_in_output("ch2 [visitor]"));
}

/* Guard's first script has paused once before it signals, and the wait that ends the answer is the
 * script's last row, as it can be in a world file. Guard then ends with that wait: he does not go
 * back to the row after his first one. */
TEST_F(ScriptSignalAnswer, AnAnswerWhoseLastRowIsAWaitEndsWithThatWait)
{
    install_scripts({ { SCRIPT_VNUM,
                          { { ON_RECEIVE,
                                { { SCRIPT_DO_WAIT, nullptr, { 4 } }, tell_room("The first script goes on."),
                                    { SCRIPT_SIGNAL_ROOM, "INTRUDER", { SCRIPT_PARAM_CH1, SECOND_ROOM_VNUM } } } },
                              { ON_HEAR_SIGNAL, { tell_room("Answered."), { SCRIPT_DO_WAIT, nullptr, { 4 } } } } } },
        { OTHER_SCRIPT_VNUM,
            { { ON_HEAR_SIGNAL, { { SCRIPT_SIGNAL_CHAR, "COMING", { SCRIPT_PARAM_CH1, SCRIPT_PARAM_CH2 } } } } } } });
    script_data* last_wait = nullptr;
    for (script_data* row = script_table[0].script; row; row = row->next) {
        if (row->command_type == SCRIPT_DO_WAIT) {
            last_wait = row;
        }
    }
    ASSERT_NE(nullptr, last_wait);
    last_wait->next = nullptr; // cuts the END row install_scripts adds
    obj_data* const stone = make_object(scripted_room::STONE_VNUM, 0);
    obj_to_char(stone, m_guard);
    call_trigger(ON_RECEIVE, m_guard, m_visitor, stone);

    for (int wait_number = 1; wait_number <= 2; ++wait_number) {
        ASSERT_TRUE(IS_AFFECTED(m_guard, AFF_WAITING)) << "wait " << wait_number;
        REMOVE_BIT(m_guard->specials.affected_by, AFF_WAITING);
        continue_char_script(m_guard);
    }

    EXPECT_EQ(1, count_in_output("The first script goes on.")) << output();
    EXPECT_EQ(1, count_in_output("Answered.")) << output();
    EXPECT_FALSE(IS_AFFECTED(m_guard, AFF_WAITING)) << "nothing is left waiting";
}

TEST_F(ScriptSignalAnswer, AWaitInTheFirstScriptStillResumesItAfterAnAnswer)
{
    run_guard({ tell_room("Answered.") }, { { SCRIPT_DO_WAIT, nullptr, { 4 } }, tell_room("The first script goes on.") });
    ASSERT_TRUE(IS_AFFECTED(m_guard, AFF_WAITING));

    REMOVE_BIT(m_guard->specials.affected_by, AFF_WAITING);
    continue_char_script(m_guard);
    EXPECT_EQ(1, count_in_output("The first script goes on."));
}

/* Guard signals again from its answer until runs may go no deeper, and still has its own
 * variables at the end. */
TEST_F(ScriptSignalAnswer, VariablesComeBackThroughAnswersInsideAnswers)
{
    testing::internal::CaptureStderr();
    run_guard({ { SCRIPT_ASSIGN_STR, "another text", { SCRIPT_PARAM_STR2 } },
        { SCRIPT_SIGNAL_CHAR, "MORE", { SCRIPT_PARAM_CH1, SCRIPT_PARAM_CH2 } } });
    EXPECT_NE(std::string::npos, testing::internal::GetCapturedStderr().find("too many scripts are running"));

    EXPECT_TRUE(output_has("ch2 [visitor]")) << output();
    EXPECT_TRUE(output_has("ob1 [a grey stone]")) << output();
    EXPECT_TRUE(output_has("str2 [my own text]")) << output();
}

/* As the last, but the deepest answer the guard gets to run removes the guard itself. */
TEST_F(ScriptSignalAnswer, AMobRemovedDeepInsideItsAnswersIsHandledOnce)
{
    run_guard({ { SCRIPT_SET_INT_SUM, nullptr, { SCRIPT_PARAM_INT1, SCRIPT_PARAM_INT1, script_typed_number(1) } },
        { SCRIPT_IF_INT_EQUAL, nullptr, { SCRIPT_PARAM_INT1, script_typed_number(20) } },
        { SCRIPT_EXTRACT_CHAR, nullptr, { SCRIPT_PARAM_CH1 } },
        { SCRIPT_SIGNAL_CHAR, "MORE", { SCRIPT_PARAM_CH1, SCRIPT_PARAM_CH2 } } });

    EXPECT_FALSE(is_in_game(m_guard));
    EXPECT_TRUE(output_has("ch2 [visitor]")) << output();
    EXPECT_TRUE(output_has("str2 [my own text]")) << output();
}

} // namespace
