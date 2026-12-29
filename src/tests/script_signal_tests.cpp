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

} // namespace
