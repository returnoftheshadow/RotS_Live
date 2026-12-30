// Script execution engine and event trigger dispatch (Return of the Shadow).
// Trigger functions return 1 to let the event go ahead, or 0 when the script ends with
// RETURN_FALSE (e.g. ON_DIE returning 0 prevents death) or is refused with EVENT_STOPS; ABORT
// still returns 1. Most character triggers skip a character with AFF_WAITING (ON_DAMAGE checks
// the attacker).
// History: history/script.md#script-file-header-notes

#include "platdef.h"
#include <algorithm>
#include <cassert>
#include <ctype.h>
#include <fcntl.h>
#include <optional>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <utility>
#include <vector>

#include "rots/text_formatting/ascii.h"
#include "comm.h"
#include "db.h"
#include "freed_watch.h"
#include "handler.h"
#include "interpre.h"
#include "limits.h"
#include "object_skins.h"
#include "object_text.h"
#include "perf_monitor.h"
#include "pkill.h"
#include "protos.h"
#include "script.h"
#include "structs.h"
#include "utils.h"
#include "zone.h"

// External declarations
ACMD(do_say);
ACMD(do_hit);
ACMD(do_flee);
ACMD(do_emote);
ACMD(do_gen_com);
ACMD(do_wear);
ACMD(do_action);
extern struct script_head* script_table;
extern struct room_data world;
extern int top_of_script_table;
int set_exit_state(const struct room_data* room, int dir, int newstate);
extern int rev_dir[];
extern struct char_data* waiting_list;
extern void raw_kill(char_data* ch, const char_data* killer, int attacktype);
void perform_give(struct char_data* ch, struct char_data* vict, struct obj_data* obj);
int perform_drop(struct char_data* ch, struct obj_data* obj, sh_int RDR);
bool perform_remove(struct char_data* ch, int pos);
int find_eq_pos(const struct char_data* ch, const struct obj_data* obj, char* arg);
bool perform_wear(struct char_data* ch, struct obj_data* obj, int where, bool wearall = false);
bool take_off_items_on_belt(char_data* wearer, bool excess_falls);
int find_action(const char* arg);
extern struct index_data* obj_index;
extern char* get_param_text(int); /* shapescript.cpp */

// Internal declarations
int trigger_room_enter(const room_data* room, const char_data* ch);
int trigger_room_event(int trigger_type, room_data* room, char_data* ch);
int trigger_char_enter(char_data* ch, char_data* vict, room_data* room);
script_data* char_has_script(int* index, char_data* ch, int script_type);
int trigger_char_die(char_data* ch);
int trigger_char_path_end(char_data* ch);
int trigger_char_receive(char_data* ch1, char_data* ch2, obj_data* ob1);
int trigger_before_char_enter(char_data* ch, char_data* vict, room_data* room);
static int trigger_object_event(int trigger_type, obj_data* obj, char_data* ch,
    bool& out_object_freed);
void clear_script_info(info_script* inf);
int trigger_char_hear(char_data* ch, char_data* speaking, char* text);
static int run_signal_script(char_data* hearer, char_data* speaker, char* text);
int trigger_char_damage(char_data* vict, char_data* ch);
int trigger_object_damage(obj_data* obj, char_data* vict, char_data* ch);

/*
 * Script lines that name a mobile, object or room by vnum.  Scripts keep the
 * vnum as written and look it up only when the line runs, so a vnum that does
 * not exist can be reported with the script number and line number -- the
 * address the builder needs to fix it.  Reporting only: a bad line still runs
 * exactly as it did before.
 */
enum script_ref_kind { SREF_MOB,
    SREF_OBJ,
    SREF_ROOM };
static const char* sref_name[] = { "mobile", "object", "room" };

// Returns a short display name for vnum/range-checked script commands, or "?" if unknown.
static const char* script_cmd_name(int command)
{
    switch (command) {
    case SCRIPT_ASSIGN_EQ:
        return "assign eq";
    case SCRIPT_ASSIGN_INV:
        return "assign inv";
    case SCRIPT_ASSIGN_ROOM:
        return "assign room";
    case SCRIPT_CHANGE_EXIT_TO:
        return "change exit to";
    case SCRIPT_DO_REMOVE:
        return "do remove";
    case SCRIPT_EQUIP_CHAR:
        return "equip char";
    case SCRIPT_LOAD_MOB:
        return "load mob";
    case SCRIPT_IF_ROOM_SUNLIT:
        return "if room sunlit";
    case SCRIPT_LOAD_OBJ:
        return "load obj";
    case SCRIPT_OBJ_FROM_ROOM:
        return "obj from room";
    case SCRIPT_OBJ_TO_ROOM:
        return "obj to room";
    case SCRIPT_RESTYLE_OBJ:
        return "restyle obj";
    case SCRIPT_SEND_TO_ROOM:
        return "send to room";
    case SCRIPT_SEND_TO_ROOM_X:
        return "send to room x";
    case SCRIPT_SET_EXIT_STATE:
        return "set exit state";
    case SCRIPT_SIGNAL_ROOM:
        return "signal room";
    case SCRIPT_TELEPORT_CHAR:
        return "teleport";
    case SCRIPT_TELEPORT_CHAR_X:
        return "teleport x";
    case SCRIPT_TELEPORT_CHAR_XL:
        return "teleport xl";
    }
    return "?";
}

// Logs a missing mobile/object/room vnum reference in script_index to mudlog and optionally to
// the builder `to` (avoiding duplicates if mudlog already reaches them).
static void report_script_vnum(int script_index, const script_data* cmd, int kind, int vnum,
    const char_data* to)
{
    char errbuf[256];
    int script_no = (script_index >= 0 && script_index <= top_of_script_table)
        ? script_table[script_index].number
        : -1;

    sprintf(errbuf, "SCRIPT ERROR: script #%d, line %d (%s): %s vnum %d not found",
        script_no, cmd->number, script_cmd_name(cmd->command_type), sref_name[kind], vnum);
    mudlog(errbuf, NRM, LEVEL_AREAGOD, TRUE);
    /* The builder who implemented it sees it straight away -- unless mudlog
     * already reached them, which would duplicate it. */
    if (to && !mudlog_reaches(to, LEVEL_AREAGOD, NRM)) {
        send_to_char(errbuf, to);
        send_to_char("\n\r", to);
    }
}

/* A change exit to line whose room has no exit in that direction, or whose
 * direction is not 0-5.  Writing to it would crash, so the line is skipped. */
static void report_script_bad_exit(int script_index, const script_data* cmd, int room_vnum, int dir)
{
    char errbuf[256];
    int script_no = (script_index >= 0 && script_index <= top_of_script_table)
        ? script_table[script_index].number
        : -1;

    sprintf(errbuf, "SCRIPT ERROR: script #%d, line %d (%s): room %d has no exit %d",
        script_no, cmd->number, script_cmd_name(cmd->command_type), room_vnum, dir);
    mudlog(errbuf, NRM, LEVEL_AREAGOD, TRUE);
}

/* A line whose room parameter names no room (an unset room variable, or the
 * room of a character that is not set).  Using it would crash, so the line
 * is skipped. */
static void report_script_no_room(int script_index, const script_data* cmd)
{
    char errbuf[256];
    int script_no = (script_index >= 0 && script_index <= top_of_script_table)
        ? script_table[script_index].number
        : -1;

    sprintf(errbuf, "SCRIPT ERROR: script #%d, line %d (%s): room not found",
        script_no, cmd->number, script_cmd_name(cmd->command_type));
    mudlog(errbuf, NRM, LEVEL_AREAGOD, TRUE);
}

/* A slot or direction typed into the line that is outside the range the
 * command indexes with (0 to limit - 1).  The line is skipped when it runs. */
static void report_script_range(int script_index, const script_data* cmd, const char* what, int value,
    int limit, const char_data* to)
{
    char errbuf[256];
    int script_no = (script_index >= 0 && script_index <= top_of_script_table)
        ? script_table[script_index].number
        : -1;

    sprintf(errbuf, "SCRIPT ERROR: script #%d, line %d (%s): %s %d is not 0-%d",
        script_no, cmd->number, script_cmd_name(cmd->command_type), what, value, limit - 1);
    mudlog(errbuf, NRM, LEVEL_AREAGOD, TRUE);
    if (to && !mudlog_reaches(to, LEVEL_AREAGOD, NRM)) {
        send_to_char(errbuf, to);
        send_to_char("\n\r", to);
    }
}

/* The equipment slot or exit direction a line names, checked at boot and on
 * implement like the vnums below. */
static void check_script_ranges(int script_index, const script_data* cmd, const char_data* to)
{
    int p, limit;
    const char* what;

    switch (cmd->command_type) {
    case SCRIPT_ASSIGN_EQ:
        p = 2;
        what = "slot";
        limit = MAX_WEAR;
        break;
    case SCRIPT_DO_REMOVE:
        p = 1;
        what = "slot";
        limit = MAX_WEAR;
        break;
    case SCRIPT_SET_EXIT_STATE:
        p = 0;
        what = "direction";
        limit = NUM_OF_DIRS;
        break;
    case SCRIPT_CHANGE_EXIT_TO:
        p = 1;
        what = "direction";
        limit = NUM_OF_DIRS;
        break;
    default:
        return;
    }
    if (cmd->param[p] < 0 || cmd->param[p] >= limit)
        report_script_range(script_index, cmd, what, cmd->param[p], limit, to);
}

/* Report every vnum in one script that names nothing.  Run at boot, once
 * rooms, mobiles and objects exist, and when a builder implements a script.
 * A 0 parameter names nothing, so there is nothing to report. */
void check_script_vnums(int script_index, char_data* to)
{
    script_data* cmd;
    int first, last, kind, p, v, found;

    for (cmd = script_table[script_index].script; cmd; cmd = cmd->next) {
        check_script_ranges(script_index, cmd, to);
        const int room_field = script_room_field(cmd->command_type);
        if (room_field >= 0 && is_script_typed_room(cmd->param[room_field]) && real_room(cmd->param[room_field]) < 0) {
            report_script_vnum(script_index, cmd, SREF_ROOM, cmd->param[room_field], to);
        }
        switch (cmd->command_type) {
        case SCRIPT_LOAD_MOB:
            first = last = 0;
            kind = SREF_MOB;
            break;
        case SCRIPT_LOAD_OBJ:
        case SCRIPT_ASSIGN_INV:
        case SCRIPT_ASSIGN_ROOM:
            first = last = 0;
            kind = SREF_OBJ;
            break;
        case SCRIPT_TELEPORT_CHAR:
        case SCRIPT_TELEPORT_CHAR_X:
            first = last = 0;
            kind = SREF_ROOM;
            break;
        case SCRIPT_CHANGE_EXIT_TO:
            first = last = 2;
            kind = SREF_ROOM;
            break;
        case SCRIPT_EQUIP_CHAR:
            first = 1;
            last = 5;
            kind = SREF_OBJ;
            break;
        case SCRIPT_RESTYLE_OBJ:
            /* a typed vnum; a variable (int1, ob2.vnum) is read, or refused, when the line runs */
            if (get_param_text(cmd->param[1]))
                continue;
            first = last = 1;
            kind = SREF_OBJ;
            break;
        default:
            continue;
        }
        for (p = first; p <= last; p++) {
            if (!(v = cmd->param[p]))
                continue;
            if (kind == SREF_ROOM && is_script_room_variable(v)) {
                continue; /* read when the line runs */
            }
            found = (kind == SREF_MOB) ? real_mobile(v)
                : (kind == SREF_OBJ)   ? real_object(v)
                                       : real_room(v);
            if (found < 0)
                report_script_vnum(script_index, cmd, kind, v, to);
        }
    }
}

/*
 * The script line run_script is executing, so a failure several calls deep
 * (world[] given a negative room) can name the script and line.  A guard in
 * run_script saves and restores it, so nested scripts and every exit path
 * leave the outer script's line in place.
 */
static int running_script_index = -1;
static script_data* running_script_cmd = 0;

struct running_script_guard {
    int index;
    script_data* cmd;
    running_script_guard()
        : index(running_script_index)
        , cmd(running_script_cmd)
    {
    }
    ~running_script_guard()
    {
        running_script_index = index;
        running_script_cmd = cmd;
    }
};

/* world[] was given a negative room while a script line is running. */
bool report_script_negative_room(void)
{
    char errbuf[256];
    int script_no;

    if (!running_script_cmd)
        return false;

    script_no = (running_script_index >= 0 && running_script_index <= top_of_script_table)
        ? script_table[running_script_index].number
        : -1;
    sprintf(errbuf, "SCRIPT ERROR: script #%d, line %d: negative room lookup",
        script_no, running_script_cmd->number);
    mudlog(errbuf, NRM, LEVEL_AREAGOD, TRUE);
    return true;
}

/* Whether <cmd> names <room_code> as its room, or as the room it leads an exit to. */
static bool uses_room(const script_data* cmd, int room_code)
{
    switch (cmd->command_type) {
    case SCRIPT_TELEPORT_CHAR:
    case SCRIPT_TELEPORT_CHAR_X:
        return cmd->param[0] == room_code;
    case SCRIPT_CHANGE_EXIT_TO:
        return cmd->param[0] == room_code || cmd->param[2] == room_code;
    default:
        break;
    }
    const int room_field = script_room_field(cmd->command_type);
    return room_field >= 0 && cmd->param[room_field] == room_code;
}

static bool is_script_trigger(int command_type)
{
    return command_type >= ON_ENTER && command_type <= ON_HEAR_SIGNAL;
}

void warn_of_unplaced_mob_rooms(int script_index, const char_data* to)
{
    /* What the rows read so far say about chN. */
    struct loaded_mob {
        // LOAD_MOB made it and no row has placed it since.
        bool is_unplaced = false;
        // How many blocks deep the LOAD_MOB row is; the end of its block ends what is known.
        int depth = 0;
    };
    constexpr int CHARACTER_COUNT = 3;
    constexpr int CHARACTER_CODES[CHARACTER_COUNT] = { SCRIPT_PARAM_CH1, SCRIPT_PARAM_CH2, SCRIPT_PARAM_CH3 };
    constexpr int ROOM_CODES[CHARACTER_COUNT] = { SCRIPT_PARAM_CH1_ROOM, SCRIPT_PARAM_CH2_ROOM, SCRIPT_PARAM_CH3_ROOM };
    loaded_mob mobs[CHARACTER_COUNT];
    int depth = 0;

    for (const script_data* cmd = script_table[script_index].script; cmd; cmd = cmd->next) {
        const int command = cmd->command_type;
        const bool is_teleport = command == SCRIPT_TELEPORT_CHAR || command == SCRIPT_TELEPORT_CHAR_X
            || command == SCRIPT_TELEPORT_CHAR_XL;
        const bool ends_block = command == SCRIPT_END || command == SCRIPT_END_ELSE_BEGIN;
        for (int character = 0; character < CHARACTER_COUNT; ++character) {
            loaded_mob& mob = mobs[character];
            if (mob.is_unplaced && uses_room(cmd, ROOM_CODES[character])) {
                vsend_to_char(to,
                    "Warning: script #%d, line %d uses ch%d.room, but no line before it has\n\r"
                    "put the mob loaded into ch%d in a room.\n\r",
                    script_table[script_index].number, cmd->number, character + 1, character + 1);
                mob.is_unplaced = false;
            }
            if (is_script_trigger(command) || (ends_block && mob.depth == depth)
                || (is_teleport && cmd->param[1] == CHARACTER_CODES[character])) {
                mob.is_unplaced = false;
            }
            if (command == SCRIPT_LOAD_MOB && cmd->param[1] == CHARACTER_CODES[character]) {
                mob.is_unplaced = true;
                mob.depth = depth;
            }
        }
        if (command == SCRIPT_BEGIN) {
            ++depth;
        } else if (command == SCRIPT_END && depth > 0) {
            --depth;
        }
    }
}

// Runs check_script_vnums() across every script loaded in script_table.
void check_script_table(void)
{
    int i;

    for (i = 0; i <= top_of_script_table; i++)
        check_script_vnums(i, 0);
}

// Returns the index position of a script in the script_table when supplied with a vnum
// -1 == script not found (0 is a valid position in the script_table)

int find_script_by_number(const int number)
{
    int i;

    for (i = 0; i <= top_of_script_table; i++)
        if ((script_table + i)->number == number)
            break;

    if (i > top_of_script_table)
        return -1;
    else
        return i;
}

// Empties what a run starts without: ch1-ch3, ob1-ob3, rm1-rm3, and str2-str3 (released). str1 and
// int1-int3 carry on from run to run.
// A nested run releases str2-str3 under the outer run, so a command copies a state's text before
// calling code that can run a script.
void clear_script_info(info_script* state)
{
    for (int variable = 0; variable < 3; ++variable) {
        state->ch[variable] = nullptr;
        state->ob[variable] = nullptr;
        state->rm[variable] = nullptr;
    }

    for (int text = 1; text < 3; ++text) {
        if (state->str_dynamic[text]) {
            RELEASE(state->str[text]);
        }
        state->str[text] = nullptr;
        state->str_dynamic[text] = 0;
    }
}

// Releases <state>, str1 and every other text it owns included; nothing may be using it.
static void release_script_state_now(info_script*& in_out_state)
{
    clear_script_info(in_out_state);
    if (in_out_state->str_dynamic[0]) {
        RELEASE(in_out_state->str[0]);
    }
    RELEASE(in_out_state);
}

// Makes <info>'s text variable <text> (0 for str1) a copy of <value>, or empty for a null one.
static void set_script_text(info_script& info, int text, const char* value)
{
    // Copied before the old text goes, in case value is that text.
    char* copy = nullptr;
    if (value) {
        copy = str_dup(value);
    }

    if (info.str_dynamic[text]) {
        RELEASE(info.str[text]);
    }
    info.str[text] = copy;
    info.str_dynamic[text] = 0;
    if (copy) {
        info.str_dynamic[text] = 1;
    }
}

namespace {

// The script state of each run_script call in progress, innermost first.
class running_script_frame {
public:
    // Makes this run the innermost one and counts it toward the event's run limit.
    explicit running_script_frame(info_script* state)
        : m_state(state)
        , m_enclosing(innermost)
    {
        innermost = this;
        ++depth;
        ++runs_in_event;
    }

    // Frames are run_script's locals, so they end in the reverse order of their making.
    ~running_script_frame()
    {
        assert(innermost == this);
        innermost = m_enclosing;
        --depth;
        // The outermost run is over, and with it the event.
        if (depth == 0) {
            runs_in_event = 0;
            nesting_refusal_reported = false;
            runs_refusal_reported = false;
        }

        if (m_owns_state) {
            release_script_state_now(m_state);
        }
    }

    running_script_frame(const running_script_frame&) = delete;
    running_script_frame& operator=(const running_script_frame&) = delete;

    // Why another run may not start now, or null if it may: MAX_SCRIPT_NESTING runs are going on
    // inside one another, or MAX_SCRIPT_RUNS_PER_EVENT have run since the outermost began. Sets
    // <out_first_of_its_kind> when this is the event's first refusal for that limit, so that one
    // SYSERR per event and limit reports them.
    static const char* refusal_reason(bool& out_first_of_its_kind)
    {
        out_first_of_its_kind = false;
        if (depth >= MAX_SCRIPT_NESTING) {
            out_first_of_its_kind = !nesting_refusal_reported;
            nesting_refusal_reported = true;
            return "too many scripts are running inside one another";
        }

        if (runs_in_event >= MAX_SCRIPT_RUNS_PER_EVENT) {
            out_first_of_its_kind = !runs_refusal_reported;
            runs_refusal_reported = true;
            return "too many scripts have run for one event";
        }
        return nullptr;
    }

    // Hands <state> to the outermost script running with it, to be released when that script
    // ends. False, with nothing changed, if no script is running with it.
    static bool adopt(info_script* state)
    {
        running_script_frame* outermost_user = nullptr;
        for (running_script_frame* frame = innermost; frame; frame = frame->m_enclosing) {
            if (frame->m_state == state) {
                outermost_user = frame;
            }
        }

        if (!outermost_user) {
            return false;
        }
        outermost_user->m_owns_state = true;
        return true;
    }

    // Whether a script is running with <state>.
    static bool is_running_with(const info_script* state)
    {
        for (const running_script_frame* frame = innermost; frame; frame = frame->m_enclosing) {
            if (frame->m_state == state) {
                return true;
            }
        }
        return false;
    }

    // Empties every running script's ob1-ob3 that names <object>.
    static void forget(const obj_data* object)
    {
        for (running_script_frame* frame = innermost; frame; frame = frame->m_enclosing) {
            for (obj_data*& variable : frame->m_state->ob) {
                if (variable == object) {
                    variable = nullptr;
                }
            }
        }
    }

    // Empties every running script's ch1-ch3 that names <character>.
    static void forget(const char_data* character)
    {
        for (running_script_frame* frame = innermost; frame; frame = frame->m_enclosing) {
            for (char_data*& variable : frame->m_state->ch) {
                if (variable == character) {
                    variable = nullptr;
                }
            }
        }
    }

private:
    // The innermost run_script in progress; each frame points on to the one it runs inside. Null
    // when no script is running, which is nearly always, so a free costs one test.
    static inline running_script_frame* innermost = nullptr;
    // How many frames there are, innermost included.
    static inline int depth = 0;
    // How many runs have started since the outermost one, which counts; back to 0 when it ends.
    static inline int runs_in_event = 0;
    // Set once this event has reported a MAX_SCRIPT_NESTING refusal.
    static inline bool nesting_refusal_reported = false;
    // Set once this event has reported a MAX_SCRIPT_RUNS_PER_EVENT refusal.
    static inline bool runs_refusal_reported = false;

    // The state this run_script call reads and writes; it outlives the call unless m_owns_state.
    info_script* m_state;
    // Set by adopt: the state's subject has been freed, so this frame releases the state on exit.
    bool m_owns_state = false;
    // The frame of the script this one runs inside, or null; innermost again once this one ends.
    running_script_frame* m_enclosing;
};

// A subject's script state ready for one trigger run: created on first use and emptied of what
// a run starts without (clear_script_info). A trigger set off while the subject's script runs
// shares this state with that run, unless a separate_answer_state keeps them apart.
class trigger_state {
public:
    // <in_out_own_state> is the subject's script_info. <index> is the script's place in
    // script_table, or -1, to resume the paused run, to keep the one the state has.
    trigger_state(info_script*& in_out_own_state, int index)
    {
        if (!in_out_own_state) {
            CREATE1(in_out_own_state, info_script);
        }
        m_state = in_out_own_state;
        clear_script_info(m_state);
        if (index != -1) {
            m_state->index = index;
        }
    }

    trigger_state(const trigger_state&) = delete;
    trigger_state& operator=(const trigger_state&) = delete;

    // The state the trigger's script is to run with.
    info_script& info() { return *m_state; }

private:
    // The subject's state; it outlives the run even if the subject is freed meanwhile.
    info_script* m_state = nullptr;
};

} // namespace

// Releases a subject's script state as the subject is freed: at once, or when the script still
// running with it ends.
static void release_script_state(info_script*& in_out_state)
{
    if (!in_out_state) {
        return;
    }

    if (!running_script_frame::adopt(in_out_state)) {
        release_script_state_now(in_out_state);
    }
    in_out_state = nullptr;
}

namespace {

// While it lives, a mob in the middle of a script has a second script state for what it hears
// meanwhile; the first script then goes on with its own ch1-ch3, ob1-ob3, rm1-rm3 and str1-str3.
// The running script's frame still empties any of them that is freed (running_script_frame::forget).
// int1-int3 belong to the mob, not to a run, so both see them.
// The mob has one place to resume at, so only one of the two may use DO_WAIT, and a paused answer
// has no str1 of its own when it goes on. The help tells builders to wait in the first script only.
// Does nothing for a mob that is not in the middle of a script.
class separate_answer_state {
public:
    explicit separate_answer_state(char_data& character)
        : m_character(character)
        , m_character_watch(&character)
    {
        info_script* const own_state = character.specials.script_info;
        if (!own_state || !running_script_frame::is_running_with(own_state)) {
            return;
        }
        m_interrupted = own_state;
        CREATE1(character.specials.script_info, info_script);
        carry_over(*m_interrupted, *character.specials.script_info);
    }

    ~separate_answer_state()
    {
        if (!m_interrupted) {
            return;
        }
        if (m_character_watch.freed()) {
            // Freeing the character released only the second state.
            release_script_state(m_interrupted);
            return;
        }
        info_script*& current_state = m_character.specials.script_info;
        if (current_state) {
            carry_over(*current_state, *m_interrupted);
            release_script_state(current_state);
        }
        current_state = m_interrupted;
    }

    separate_answer_state(const separate_answer_state&) = delete;
    separate_answer_state& operator=(const separate_answer_state&) = delete;

private:
    // Copies what the two runs share: int1-int3, and the row a DO_WAIT goes on from.
    static void carry_over(const info_script& from, info_script& to)
    {
        std::copy(std::begin(from.ints), std::end(from.ints), std::begin(to.ints));
        to.next_command = from.next_command;
    }

    // The mob; not used once m_character_watch reports it freed.
    char_data& m_character;
    freed_watch m_character_watch;
    // The state of the script the mob was in the middle of, or null if it was in none.
    info_script* m_interrupted = nullptr;
};

} // namespace

void note_object_freed(obj_data* object)
{
    freed_watch::note_freed(object);
    running_script_frame::forget(object);
    release_script_state(object->obj_flags.script_info);
}

void note_char_freed(char_data* character)
{
    freed_watch::note_freed(character);
    running_script_frame::forget(character);
    release_script_state(character->specials.script_info);
}

void release_char_script_state(char_data* character)
{
    release_script_state(character->specials.script_info);
}

// Returns the address of a writable string slot (str1-str3 or ob1-ob3 short_description) in info,
// or nullptr (logging to mudlog on an unsupported parameter code).
char**
get_text_param_writable(int param, struct info_script* info)
{
    switch (param) {
    case SCRIPT_PARAM_STR1:
        return &info->str[0];
    case SCRIPT_PARAM_STR2:
        return &info->str[1];
    case SCRIPT_PARAM_STR3:
        return &info->str[2];
    case SCRIPT_PARAM_OB1_NAME:
        if (info->ob[0])
            return &info->ob[0]->short_description;
        else
            return NULL;
    case SCRIPT_PARAM_OB2_NAME:
        if (info->ob[1])
            return &info->ob[1]->short_description;
        else
            return NULL;
    case SCRIPT_PARAM_OB3_NAME:
        if (info->ob[2])
            return &info->ob[2]->short_description;
        else
            return NULL;
    default:
        /* The format had a %s with no argument to go with it. */
        vmudlog(BRF, "Script #%d attempted to write to string "
                     "variable %d.",
            script_table[info->index].number, param);
        return NULL;
    }
}

/*
 * Expand a builder-authored script message safely.  The stored text is NOT a
 * printf format string: the first "%s" is replaced with `arg` (empty when
 * `arg` is null), "%%" becomes one '%', and every other character -- a stray
 * '%', a "%n", or a second "%s" -- is copied literally.  A script whose text
 * carries extra conversions can therefore never read or write memory when it
 * fires.  The result is always NUL-terminated and never exceeds outsz-1 bytes.
 */
void script_format_text(char* out, size_t outsz, const char* text, const char* arg)
{
    size_t o = 0;
    int used_arg = 0;
    if (!out || outsz == 0)
        return;
    if (!text) {
        out[0] = 0;
        return;
    }
    for (const char* p = text; *p && o < outsz - 1; p++) {
        if (*p == '%' && *(p + 1) == '%') {
            out[o++] = '%';
            p++;
        } else if (*p == '%' && *(p + 1) == 's' && !used_arg) {
            for (const char* a = arg; a && *a && o < outsz - 1; a++)
                out[o++] = *a;
            used_arg = 1;
            p++;
        } else {
            out[o++] = *p;
        }
    }
    out[o] = 0;
}

// Resolves a readable string parameter (str1-3, ch1-3.name, ob1-3.name, rm1-3.name) from info,
// returning nullptr if unset or unrecognized.
char* get_text_param(int param, const info_script* info)
{
    switch (param) {

    case SCRIPT_PARAM_STR1:
        return info->str[0];
    case SCRIPT_PARAM_STR2:
        return info->str[1];
    case SCRIPT_PARAM_STR3:
        return info->str[2];
    case SCRIPT_PARAM_CH1_NAME:
        if (info->ch[0])
            return GET_NAME(info->ch[0]);
        else
            return 0;
    case SCRIPT_PARAM_CH2_NAME:
        if (info->ch[1])
            return GET_NAME(info->ch[1]);
        else
            return 0;
    case SCRIPT_PARAM_CH3_NAME:
        if (info->ch[2])
            return GET_NAME(info->ch[2]);
        else
            return 0;
    case SCRIPT_PARAM_OB1_NAME:
        if (info->ob[0])
            return info->ob[0]->short_description;
        else
            return 0;
    case SCRIPT_PARAM_OB2_NAME:
        if (info->ob[1])
            return info->ob[1]->short_description;
        else
            return 0;
    case SCRIPT_PARAM_OB3_NAME:
        if (info->ob[2])
            return info->ob[2]->short_description;
        else
            return 0;
    case SCRIPT_PARAM_RM1_NAME:
        if (info->rm[0])
            return info->rm[0]->name;
        else
            return 0;
    case SCRIPT_PARAM_RM2_NAME:
        if (info->rm[1])
            return info->rm[1]->name;
        else
            return 0;
    case SCRIPT_PARAM_RM3_NAME:
        if (info->rm[2])
            return info->rm[2]->name;
        else
            return 0;

    default:
        return 0;
    }
}

/* A RESTYLE_OBJ target held in a variable: int1-3 or obN.vnum, read when the line runs. */
bool is_restyle_target_param(int param)
{
    switch (param) {
    case SCRIPT_PARAM_INT1:
    case SCRIPT_PARAM_INT2:
    case SCRIPT_PARAM_INT3:
    case SCRIPT_PARAM_OB1_VNUM:
    case SCRIPT_PARAM_OB2_VNUM:
    case SCRIPT_PARAM_OB3_VNUM:
        return true;
    }
    return false;
}

bool is_script_number_variable(int param)
{
    switch (param) {
    case SCRIPT_PARAM_INT1:
    case SCRIPT_PARAM_INT2:
    case SCRIPT_PARAM_INT3:
    case SCRIPT_PARAM_CH1_HIT:
    case SCRIPT_PARAM_CH2_HIT:
    case SCRIPT_PARAM_CH3_HIT:
    case SCRIPT_PARAM_CH1_LEVEL:
    case SCRIPT_PARAM_CH2_LEVEL:
    case SCRIPT_PARAM_CH3_LEVEL:
    case SCRIPT_PARAM_CH1_RACE:
    case SCRIPT_PARAM_CH2_RACE:
    case SCRIPT_PARAM_CH3_RACE:
    case SCRIPT_PARAM_CH1_EXP:
    case SCRIPT_PARAM_CH2_EXP:
    case SCRIPT_PARAM_CH3_EXP:
    case SCRIPT_PARAM_CH1_RANK:
    case SCRIPT_PARAM_CH2_RANK:
    case SCRIPT_PARAM_CH3_RANK:
    case SCRIPT_PARAM_CH1_SIDE:
    case SCRIPT_PARAM_CH2_SIDE:
    case SCRIPT_PARAM_CH3_SIDE:
    case SCRIPT_PARAM_OB1_VNUM:
    case SCRIPT_PARAM_OB2_VNUM:
    case SCRIPT_PARAM_OB3_VNUM:
        return true;
    default:
        return false;
    }
}

bool is_script_room_variable(int param)
{
    switch (param) {
    case SCRIPT_PARAM_RM1:
    case SCRIPT_PARAM_RM2:
    case SCRIPT_PARAM_RM3:
    case SCRIPT_PARAM_CH1_ROOM:
    case SCRIPT_PARAM_CH2_ROOM:
    case SCRIPT_PARAM_CH3_ROOM:
        return true;
    default:
        return false;
    }
}

bool is_script_typed_room(int param)
{
    return param > 0 && !get_param_text(param);
}

int script_room_field(int command_type)
{
    switch (command_type) {
    case SCRIPT_SEND_TO_ROOM:
    case SCRIPT_SEND_TO_ROOM_X:
    case SCRIPT_CHANGE_EXIT_TO:
    case SCRIPT_IF_ROOM_SUNLIT:
    case SCRIPT_TELEPORT_CHAR_XL:
        return 0;
    case SCRIPT_OBJ_TO_ROOM:
    case SCRIPT_OBJ_FROM_ROOM:
    case SCRIPT_SIGNAL_ROOM:
        return 1;
    case SCRIPT_ASSIGN_ROOM:
    case SCRIPT_SET_EXIT_STATE:
        return 2;
    default:
        return -1;
    }
}

/*
 * Return 0 if the script is not allowed to write to the
 * integer param.  For writable integer params, return 1.
 */
int is_int_param_writable(int param)
{
    /* Most chx, rmx and obx variables are non-writable */
    switch (param) {
    case SCRIPT_PARAM_CH1_LEVEL:
    case SCRIPT_PARAM_CH2_LEVEL:
    case SCRIPT_PARAM_CH3_LEVEL:
    case SCRIPT_PARAM_CH1_RANK:
    case SCRIPT_PARAM_CH2_RANK:
    case SCRIPT_PARAM_CH3_RANK:
    case SCRIPT_PARAM_CH1_SIDE:
    case SCRIPT_PARAM_CH2_SIDE:
    case SCRIPT_PARAM_CH3_SIDE:
    case SCRIPT_PARAM_CH1_RACE:
    case SCRIPT_PARAM_CH2_RACE:
    case SCRIPT_PARAM_CH3_RACE:
    case SCRIPT_PARAM_CH1_EXP:
    case SCRIPT_PARAM_CH2_EXP:
    case SCRIPT_PARAM_CH3_EXP:
    case SCRIPT_PARAM_OB1_VNUM:
    case SCRIPT_PARAM_OB2_VNUM:
    case SCRIPT_PARAM_OB3_VNUM:
        return 0;
    default:
        return 1;
    }
}

/* The most hit points a script may write: far beyond any real character's but well inside int
 * range, so code that scales GET_HIT() (report_char_health(), add_prompt()) never gets a
 * pathological value. */
static constexpr int MAX_SCRIPT_HIT_VALUE = 1000000;

/* <hit>, kept to what a script may write as <character>'s hit points. A script's write skips the
 * game's own death, so it must not kill: it stops at 0, which only stuns, or at 1 for someone
 * whose constitution is so low that update_pos() counts 0 as dying. A character already below that
 * is not healed up to it, but goes no lower. RAW_KILL is how a script kills. */
static int allowed_script_hit(const char_data& character, int hit)
{
    const bool is_dying_at_zero = 0 <= -GET_CON(&character) / 4;
    const int lowest_hit = is_dying_at_zero ? 1 : 0;
    return std::clamp(hit, std::min(GET_HIT(&character), lowest_hit), MAX_SCRIPT_HIT_VALUE);
}

/*
 * Set dest to val if dest is a valid destination.  dest
 * should refer to one of the settable variables in a script,
 * such as chx.hit.
 */
void set_int_value(struct info_script* info, int param, int val)
{
    int* x;
    extern char* get_param_text(int); /* shapescript.cc */
    int* get_int_param(int, struct info_script*);

    x = get_int_param(param, info);
    if (x == NULL)
        return;

    if (is_int_param_writable(param)) {
        char_data* affected_ch = NULL;

        switch (param) {
        case SCRIPT_PARAM_CH1_HIT:
            affected_ch = info->ch[0];
            break;
        case SCRIPT_PARAM_CH2_HIT:
            affected_ch = info->ch[1];
            break;
        case SCRIPT_PARAM_CH3_HIT:
            affected_ch = info->ch[2];
            break;
        default:
            break;
        }

        if (affected_ch) {
            val = allowed_script_hit(*affected_ch, val);
        }
        *x = val;

        // Resync position only when hit drops to <= 0 or when healing a character stuck in
        // DEAD/INCAP/STUNNED; skip positive writes on healthy targets so resting/sleeping
        // characters are not forced standing, and leave POSITION_SHAPING untouched.
        if (affected_ch) {
            bool already_dying = GET_POS(affected_ch) == POSITION_DEAD || GET_POS(affected_ch) == POSITION_INCAP || GET_POS(affected_ch) == POSITION_STUNNED;
            if (val <= 0 || already_dying)
                update_pos(affected_ch);
        }
    } else
        vmudlog(BRF, "Script #%d tried to write to unwritable "
                     "integer parameter %s",
            script_table[info->index].number,
            get_param_text(param));
}

// Logs an unrecognized integer opcode in the currently executing script.
void op_error(const struct info_script* info, int command)
{
    vmudlog(BRF, "Unrecognized binary integer operation %d in script #%d",
        command, script_table[info->index].number);
    vmudlog(BRF, "Please notify an implementor.");
}

/*
 * Return the value of the binary operation denoted by
 * command on first and second.  I.e., if command is MULT, then
 * return first * second.
 */
static int int_binary_op(const struct info_script* info, int command, int first, int second)
{
    switch (command) {
    case SCRIPT_SET_INT_SUM:
        return first + second;
    case SCRIPT_SET_INT_SUB:
        return first - second;
    case SCRIPT_SET_INT_MULT:
        return first * second;
    case SCRIPT_SET_INT_DIV:
        if (second != 0)
            return first / second;
        else {
            vmudlog(BRF, "Script #%d tried to divide by 0.",
                script_table[info->index].number);
            return 0;
        }
    case SCRIPT_SET_INT_RANDOM:
        return number(first, second);
    default:
        op_error(info, command);
    }

    return 0;
}

// Evaluates a 0-ary integer script opcode (SCRIPT_SET_INT_WAR_STATUS: 1 good leads, -1 evil
// leads, 0 tied); logs and returns 0 otherwise.
int int_0ary_op(const struct info_script* info, int command)
{
    switch (command) {
    case SCRIPT_SET_INT_WAR_STATUS:
        if (pkill_get_good_fame() > pkill_get_evil_fame())
            return 1;
        else if (pkill_get_evil_fame() > pkill_get_good_fame())
            return -1;
        else
            return 0;
    default:
        op_error(info, command);
    }

    return 0;
}

/* The SCRIPT_SIDE_ number of a character's race. The RACE_ tests are the ones other_side() uses,
 * asked in its order: Easterlings and the third side also count as RACE_EVIL. */
static int script_side(const char_data& character)
{
    if (RACE_EAST(&character)) {
        return SCRIPT_SIDE_EASTERLING;
    }
    if (RACE_MAGI(&character)) {
        return SCRIPT_SIDE_THIRD;
    }
    if (RACE_EVIL(&character)) {
        return SCRIPT_SIDE_DARK;
    }
    if (RACE_GOOD(&character)) {
        return SCRIPT_SIDE_LIGHT;
    }
    return SCRIPT_SIDE_NONE;
}

// Resolves an integer script parameter (chN stats/rank/side, int1-3, obN.vnum) to a pointer, or
// nullptr if unset/invalid. Rank and side queries return a pointer to a function-local static int.
int* get_int_param(int param, info_script* info)
{
    /* XXX: Dummy so that we can return something.  VERY thread unsafe */
    static int r;

    if (param == 0) {
        vmudlog(BRF, "Invalid integer parameter in script #%d",
            script_table[info->index].number);
        return NULL;
    }

    switch (param) {
    case SCRIPT_PARAM_CH1_HIT:
        if (info->ch[0])
            return &GET_HIT(info->ch[0]);
        else
            return 0;
    case SCRIPT_PARAM_CH2_HIT:
        if (info->ch[1])
            return &GET_HIT(info->ch[1]);
        else
            return 0;
    case SCRIPT_PARAM_CH3_HIT:
        if (info->ch[2])
            return &GET_HIT(info->ch[2]);
        else
            return 0;
    case SCRIPT_PARAM_CH1_LEVEL:
        if (info->ch[0])
            return &GET_LEVEL(info->ch[0]);
        else
            return 0;
    case SCRIPT_PARAM_CH2_LEVEL:
        if (info->ch[1])
            return &GET_LEVEL(info->ch[1]);
        else
            return 0;
    case SCRIPT_PARAM_CH3_LEVEL:
        if (info->ch[2])
            return &GET_LEVEL(info->ch[2]);
        else
            return 0;
    case SCRIPT_PARAM_CH1_RACE:
        if (info->ch[0])
            return &GET_RACE(info->ch[0]);
        else
            return 0;
    case SCRIPT_PARAM_CH2_RACE:
        if (info->ch[1])
            return &GET_RACE(info->ch[1]);
        else
            return 0;
    case SCRIPT_PARAM_CH3_RACE:
        if (info->ch[2])
            return &GET_RACE(info->ch[2]);
        else
            return 0;
    case SCRIPT_PARAM_CH1_EXP:
        if (info->ch[0])
            return &GET_EXP(info->ch[0]);
        else
            return 0;
    case SCRIPT_PARAM_CH2_EXP:
        if (info->ch[1])
            return &GET_EXP(info->ch[1]);
        else
            return 0;
    case SCRIPT_PARAM_CH3_EXP:
        if (info->ch[2])
            return &GET_EXP(info->ch[2]);
        else
            return 0;
    case SCRIPT_PARAM_CH1_RANK:
        if (info->ch[0])
            r = pkill_get_rank_by_character(info->ch[0], false);
        else
            r = PKILL_UNRANKED;

        if (r != PKILL_UNRANKED)
            ++r;
        return &r;
    case SCRIPT_PARAM_CH2_RANK:
        if (info->ch[1])
            r = pkill_get_rank_by_character(info->ch[1], false);
        else
            r = PKILL_UNRANKED;

        if (r != PKILL_UNRANKED)
            ++r;
        return &r;
    case SCRIPT_PARAM_CH3_RANK:
        if (info->ch[2])
            r = pkill_get_rank_by_character(info->ch[2], false);
        else
            r = PKILL_UNRANKED;

        if (r != PKILL_UNRANKED)
            ++r;
        return &r;
    case SCRIPT_PARAM_CH1_SIDE:
        if (!info->ch[0]) {
            return nullptr;
        }
        r = script_side(*info->ch[0]);
        return &r;
    case SCRIPT_PARAM_CH2_SIDE:
        if (!info->ch[1]) {
            return nullptr;
        }
        r = script_side(*info->ch[1]);
        return &r;
    case SCRIPT_PARAM_CH3_SIDE:
        if (!info->ch[2]) {
            return nullptr;
        }
        r = script_side(*info->ch[2]);
        return &r;

    case SCRIPT_PARAM_INT1:
        return &info->ints[0];
    case SCRIPT_PARAM_INT2:
        return &info->ints[1];
    case SCRIPT_PARAM_INT3:
        return &info->ints[2];

    case SCRIPT_PARAM_OB1_VNUM:
        if (info->ob[0])
            return ((info->ob[0]->item_number >= 0) ? &obj_index[info->ob[0]->item_number].virt : &obj_index[0].virt);
        else
            return 0;
    case SCRIPT_PARAM_OB2_VNUM:
        if (info->ob[1])
            return ((info->ob[1]->item_number >= 0) ? &obj_index[info->ob[1]->item_number].virt : &obj_index[0].virt);
        else
            return 0;
    case SCRIPT_PARAM_OB3_VNUM:
        if (info->ob[2])
            return ((info->ob[2]->item_number >= 0) ? &obj_index[info->ob[2]->item_number].virt : &obj_index[0].virt);
        else
            return 0;
    default:
        // We shouldn't get here.
        return NULL;
    }

    // We shouldn't get here.
    return NULL;
}

/* The number a field that takes a variable or a typed number stands for; nothing when the field is
 * empty, or its variable is not a number or belongs to a character or object that is not set. Only
 * for reading: a result is written with set_int_value, which knows no typed numbers. */
static std::optional<int> read_script_number(int param, info_script* info)
{
    if (is_script_typed_number(param)) {
        return param - SCRIPT_NUMBER_BASE;
    }
    const int* const variable = get_int_param(param, info);
    if (!variable) {
        return std::nullopt;
    }
    return *variable;
}

// Stores obj into info->ob[0..2] according to param (SCRIPT_PARAM_OB1..OB3).
void assign_obj_param(int param, info_script* info, obj_data* obj)
{
    switch (param) {
    case SCRIPT_PARAM_OB1:
        info->ob[0] = obj;
        break;
    case SCRIPT_PARAM_OB2:
        info->ob[1] = obj;
        break;
    case SCRIPT_PARAM_OB3:
        info->ob[2] = obj;
    }
}

// Stores ch into info->ch[0..2] according to param (SCRIPT_PARAM_CH1..CH3).
void assign_char_param(int param, info_script* info, char_data* ch)
{
    switch (param) {
    case SCRIPT_PARAM_CH1:
        info->ch[0] = ch;
        break;
    case SCRIPT_PARAM_CH2:
        info->ch[1] = ch;
        break;
    case SCRIPT_PARAM_CH3:
        info->ch[2] = ch;
        break;
    }
}

// Returns info->ch[0..2] for SCRIPT_PARAM_CH1..CH3, or nullptr otherwise.
char_data* get_char_param(int param, const info_script* info)
{
    switch (param) {
    case SCRIPT_PARAM_CH1:
        return info->ch[0];
    case SCRIPT_PARAM_CH2:
        return info->ch[1];
    case SCRIPT_PARAM_CH3:
        return info->ch[2];
    default:
        return 0;
    }
}

/* The character whose room <param> names (chN.room), or null when it names none or chN is not set. */
static const char_data* character_of_room_param(int param, const info_script* info)
{
    switch (param) {
    case SCRIPT_PARAM_CH1_ROOM:
        return info->ch[0];
    case SCRIPT_PARAM_CH2_ROOM:
        return info->ch[1];
    case SCRIPT_PARAM_CH3_ROOM:
        return info->ch[2];
    default:
        return nullptr;
    }
}

/* Whether <param> is the room of a character who is in none, such as a mob LOAD_MOB made that no row
 * has placed yet. world[] would give the first room in the world for it. */
static bool names_room_of_someone_in_none(int param, const info_script* info)
{
    const char_data* const character = character_of_room_param(param, info);
    return character && character->in_room == NOWHERE;
}

/* The room at <param>: a room variable or a typed vnum, or null when there is no such room. A typed
 * room that does not exist, and the room of someone in none, are reported here. */
room_data* get_room_param(int param, const info_script* info)
{
    switch (param) {
    case SCRIPT_PARAM_RM1:
        return info->rm[0];
    case SCRIPT_PARAM_RM2:
        return info->rm[1];
    case SCRIPT_PARAM_RM3:
        return info->rm[2];
    default:
        break;
    }

    if (names_room_of_someone_in_none(param, info)) {
        if (running_script_cmd) {
            report_script_no_room(running_script_index, running_script_cmd);
        }
        return nullptr;
    }
    if (const char_data* const character = character_of_room_param(param, info)) {
        return &world[character->in_room];
    }
    if (is_script_typed_room(param)) {
        const int room = real_room(param);
        if (room >= 0) {
            return &world[room];
        }
        if (running_script_cmd) {
            report_script_vnum(running_script_index, running_script_cmd, SREF_ROOM, param, 0);
        }
    }
    return nullptr;
}

/* Reports a row whose room at <param> get_room_param did not find, unless it has done so itself. */
static void report_room_not_found(int param, const info_script* info, const script_data* cmd)
{
    if (!is_script_typed_room(param) && !names_room_of_someone_in_none(param, info)) {
        report_script_no_room(info->index, cmd);
    }
}

/* The place in world[] of the room a line moves someone, or leads an exit, to: a typed vnum or a
 * room variable. NOWHERE, with the line reported, when there is no such room. */
static int script_destination_room(int param, const info_script* info, const script_data* cmd)
{
    if (is_script_room_variable(param)) {
        const room_data* const room = get_room_param(param, info);
        if (!room) {
            report_room_not_found(param, info, cmd);
            return NOWHERE;
        }
        return real_room(room->number);
    }
    const int room = real_room(param);
    if (room < 0) {
        report_script_vnum(info->index, cmd, SREF_ROOM, param, 0);
        return NOWHERE;
    }
    return room;
}

// Returns info->ob[0..2] for SCRIPT_PARAM_OB1..OB3, or nullptr otherwise.
obj_data* get_obj_param(int param, const info_script* info)
{
    switch (param) {
    case SCRIPT_PARAM_OB1:
        return info->ob[0];
    case SCRIPT_PARAM_OB2:
        return info->ob[1];
    case SCRIPT_PARAM_OB3:
        return info->ob[2];
    default:
        // We shouldn't reach here.
        return NULL;
    }

    // We shouldn't reach here.
    return NULL;
}

// Finds the trigger node `script_type` inside script vnum `script_no`.
// Sets *return_index to the script_table index (or 0 if not found) and returns the trigger node
// or nullptr.
script_data* char_has_script(int* return_index, const int script_no, const int script_type)
{
    script_data* tmpscript = 0;
    int index;

    *return_index = 0;

    if (!(script_no))
        return tmpscript;
    index = find_script_by_number(script_no);
    if (index == -1)
        return tmpscript;
    for (tmpscript = script_table[index].script; tmpscript; tmpscript = tmpscript->next)
        if (tmpscript->command_type == script_type)
            break;

    *return_index = index;

    return tmpscript;
}

// Top-level dispatcher for non-object-own triggers (see script.h for contract and refusal rules).
int call_trigger(int trigger_type, void* subject, void* subject2, void* subject3)
{
    int return_value = 1;
    obj_data* tmpobj;

    switch (trigger_type) {

    case ON_BEFORE_ENTER:
        return_value = trigger_room_event(ON_BEFORE_ENTER, (room_data*)subject, (char_data*)subject2);
        break;

    case ON_DAMAGE: {
        char_data* victim = (char_data*)subject;
        char_data* attacker = (char_data*)subject2;
        freed_watch victim_watch(victim);
        freed_watch attacker_watch(attacker);
        return_value = trigger_char_damage(victim, attacker);
        /* A script that removed either fighter has ended the blow: nobody is left to strike or
         * be struck, and the attacker's weapon is not looked at. */
        if (victim_watch.freed() || attacker_watch.freed()) {
            return 0;
        }
        if (return_value) {
            if ((tmpobj = attacker->equipment[WIELD])) {
                return_value = trigger_object_damage(tmpobj, victim, attacker);
            }
        }
        if (victim_watch.freed() || attacker_watch.freed()) {
            return 0;
        }
        break;
    }

    case ON_DIE:
        return_value = trigger_char_die((char_data*)subject); // we don't do anything with killer yet
        break;

    case ON_PATH_END:
        return_value = trigger_char_path_end((char_data*)subject);
        break;

    case ON_DRINK:
    case ON_EAT:
    case ON_EXAMINE_OBJECT:
    case ON_PULL:
    case ON_WEAR: {
        char error_message[128];
        snprintf(error_message, sizeof(error_message),
            "SYSERR: %s: trigger %d is an object's own trigger; use call_object_trigger", __func__,
            trigger_type);
        log(error_message);
        return 1;
    }

    case ON_ENTER:
        return_value = trigger_room_event(ON_ENTER, (room_data*)subject, (char_data*)subject2); // This will trigger room, characters, objects
        break;

    case ON_HEAR_SAY:
        return_value = trigger_char_hear((char_data*)subject, (char_data*)subject2, (char*)subject3);
        break;

    case ON_HEAR_YELL:
        return_value = trigger_char_hear((char_data*)subject, (char_data*)subject2, (char*)subject3);
        break;

    case ON_HEAR_SIGNAL:
        return_value = run_signal_script((char_data*)subject, (char_data*)subject2, (char*)subject3);
        break;

    case ON_RECEIVE:
        return_value = trigger_char_receive((char_data*)subject, (char_data*)subject2, (obj_data*)subject3);
        break;

    default:
        log("Error in call_trigger: unknown trigger_type");
        return 1;
    } // switch (trigger_type)
    return return_value;
}

bool is_on_content_list(const obj_data* first, const obj_data* object)
{
    for (const obj_data* content = first; content; content = content->next_content) {
        if (content == object) {
            return true;
        }
    }
    return false;
}

/* True if <person> is one of the people on the next_in_room list that starts with <first>;
 * compared by address and never read, as is_on_content_list. */
static bool is_on_people_list(const char_data* first, const char_data* person)
{
    for (const char_data* listed = first; listed; listed = listed->next_in_room) {
        if (listed == person) {
            return true;
        }
    }
    return false;
}

char_data* next_person_after_trigger(const room_data& room, char_data* current,
    bool current_freed, char_data* following)
{
    if (!current_freed) {
        return current->next_in_room;
    }
    /* following may have been freed or moved too, so it is only compared, never read, until it
     * is found among the room's people. */
    if (is_on_people_list(room.people, following)) {
        return following;
    }
    return nullptr;
}

obj_data* next_content_after_trigger(const room_data& room, obj_data* current,
    bool current_freed, obj_data* following)
{
    if (!current_freed) {
        return current->next_content;
    }
    if (is_on_content_list(room.contents, following)) {
        return following;
    }
    return nullptr;
}

/* Remembers who has had their turn in a walk over a room's people, so that nobody has two: a
 * script can send someone who has run to the end of the list, and mobs that do so to each other
 * once kept the walk going for ever. For each person with a script, ask has_run, make a turn, set
 * off the trigger, and let the turn go out of scope. Pass over everyone else first: they have
 * nothing to run, and in a crowd looking them up takes far longer than the walk. */
class people_turns {
public:
    /* Notes that <person> has run, and forgets whoever is freed until the turn ends: someone made
     * later at the same address has not run. */
    class turn {
    public:
        turn(people_turns& turns, const char_data* person)
            : m_turns(turns)
        {
            m_turns.m_have_run.push_back(person);
        }

        ~turn()
        {
            std::vector<const char_data*>& have_run = m_turns.m_have_run;
            have_run.erase(std::remove_if(have_run.begin(), have_run.end(),
                               [this](const char_data* person) { return m_freed.contains(person); }),
                have_run.end());
        }

        turn(const turn&) = delete;
        turn& operator=(const turn&) = delete;

    private:
        people_turns& m_turns;
        // What the trigger frees.
        freed_log m_freed;
    };

    bool has_run(const char_data* person) const
    {
        return std::find(m_have_run.begin(), m_have_run.end(), person) != m_have_run.end();
    }

private:
    // Compared by address, never read.
    std::vector<const char_data*> m_have_run;
};

/* Sets off ON_HEAR_SIGNAL once on each mob that is in <room> now, but <sender>, as long as it is
 * still there when its turn comes: a script before it may have moved or freed it. */
static void trigger_room_signal(room_data& room, char_data* sender, char* text)
{
    std::vector<char_data*> listeners;
    for (char_data* person = room.people; person; person = person->next_in_room) {
        // Someone without a script has nothing to run.
        if (IS_NPC(person) && person != sender && person->specials.script_number) {
            listeners.push_back(person);
        }
    }

    freed_watch sender_watch(sender);
    // A mob made since then can have the address of one that was here.
    freed_log freed_since;
    for (char_data* const listener : listeners) {
        // Only compared, never read, until it is found in the room.
        if (freed_since.contains(listener) || !is_on_people_list(room.people, listener)) {
            continue;
        }
        call_trigger(ON_HEAR_SIGNAL, listener, sender_watch.freed() ? nullptr : sender, text);
    }
}

void trigger_room_hear(int trigger_type, room_data& room, char_data* speaker, char* text)
{
    if (trigger_type == ON_HEAR_SIGNAL) {
        trigger_room_signal(room, speaker, text);
        return;
    }

    freed_watch speaker_watch(speaker);
    people_turns turns;
    char_data* listener = room.people;
    while (listener) {
        char_data* const following = listener->next_in_room;
        if (!IS_NPC(listener) || listener == speaker || !listener->specials.script_number
            || turns.has_run(listener)) {
            listener = following;
            continue;
        }

        const people_turns::turn listener_turn(turns, listener);
        freed_watch listener_watch(listener);
        call_trigger(trigger_type, listener, speaker, text);
        /* A listener's script can remove the speaker: the rest still hear the words, from
         * nobody, and so does a mob made at the speaker's address. */
        if (speaker_watch.freed()) {
            speaker = nullptr;
        }
        listener = next_person_after_trigger(room, listener, listener_watch.freed(), following);
    }
}

/* Sets off <trigger_type> (ON_BEFORE_ENTER or ON_ENTER) on each of <room>'s people but
 * <entering>, the one entering, until a script returns false, and returns 0 if one did, else 1.
 * Once <entering_watch> (on entering) reports it freed, the rest are told nobody is entering. */
static int trigger_room_people(int trigger_type, room_data& room, char_data* entering,
    const freed_watch& entering_watch)
{
    people_turns turns;
    char_data* person = room.people;
    while (person) {
        char_data* following = person->next_in_room;
        if (person == entering || !person->specials.script_number || turns.has_run(person)) {
            person = following;
            continue;
        }

        const people_turns::turn person_turn(turns, person);
        freed_watch person_watch(person);
        int script_result;
        if (trigger_type == ON_BEFORE_ENTER) {
            script_result = trigger_before_char_enter(person, entering, &room);
        } else {
            script_result = trigger_char_enter(person, entering, &room);
        }
        if (!script_result) {
            return 0;
        }
        if (entering_watch.freed()) {
            entering = nullptr;
        }
        person = next_person_after_trigger(room, person, person_watch.freed(), following);
    }
    return 1;
}

/* Sets off ON_ENTER once on each object that is in <room> now, as long as it is still there when
 * its turn comes, with <entering> entering, until a script returns false, and returns 0 if one did, else 1. Once <entering_watch> (on entering) reports it
 * freed, the rest are told nobody is entering. */
static int trigger_room_contents(room_data& room, char_data* entering,
    const freed_watch& entering_watch)
{
    if (entering_watch.freed()) {
        entering = nullptr;
    }
    /* A script can move its object, even back to the top of this list, so the list is not followed
     * while scripts run. */
    std::vector<obj_data*> scripted_objects;
    for (obj_data* object = room.contents; object; object = object->next_content) {
        if (object->obj_flags.script_number) {
            scripted_objects.push_back(object);
        }
    }
    // An object made since then can have the address of one that was here.
    freed_log freed_since;
    for (obj_data* const object : scripted_objects) {
        // Only compared, never read, until it is found in the room.
        if (freed_since.contains(object) || !is_on_content_list(room.contents, object)) {
            continue;
        }
        bool object_freed = false;
        if (!trigger_object_event(ON_ENTER, object, entering, object_freed)) {
            return 0;
        }
        if (entering_watch.freed()) {
            entering = nullptr;
        }
    }
    return 1;
}

// Dispatches ON_BEFORE_ENTER (room people) or ON_ENTER (room, people, contents) for ch entering
// room, stopping as soon as any trigger returns 0.
int trigger_room_event(int trigger_type, room_data* room, char_data* ch)
{
    int return_value = 1;
    /* A script can free the one entering; the room's later people and objects are then told
     * nobody is entering. */
    freed_watch entering_watch(ch);

    switch (trigger_type) {

    case ON_BEFORE_ENTER:
        return_value = trigger_room_people(ON_BEFORE_ENTER, *room, ch, entering_watch);
        break;

    case ON_ENTER:
        if (!(return_value = trigger_room_enter(room, ch)))
            return_value = 0;
        if (return_value) {
            return_value = trigger_room_people(ON_ENTER, *room, ch, entering_watch);
        }
        if (return_value) {
            return_value = trigger_room_contents(*room, ch, entering_watch);
        }
        break;

    default:
        log("Error in trigger_room_event: unknown trigger_type");
        return_value = 1;

    } // switch (trigger_type)
    return return_value;
}

/* Scans forward from a block and returns the command to resume at.

   The `curr = curr->next` in the for-increment is LOAD-BEARING: do not fold it
   into an else-branch of the SCRIPT_BEGIN test. When the scan meets a nested
   SCRIPT_BEGIN, the recursive call returns the command after that nested block's
   FIRST terminator -- and for the `IF / BEGIN / ... / END_ELSE_BEGIN / END` shape
   that nearly every world script uses, the first terminator is the
   END_ELSE_BEGIN, so the call hands back the (usually empty) else-branch's END,
   not the end of the nested statement. The extra advance steps over that END so
   the scan keeps hunting for THIS level's terminator.

   Without it the scan stops on the nested END, mistakes it for this block's own,
   and resumes one END too early -- inside the very block it was asked to skip.
   That regression shipped in 8446205 and broke the skip target at 79 sites across
   44 live scripts (e.g. Brali #2709: giving any non-quest item ran the quest
   reward). See src/tests/script_flow_tests.cpp.

   Section rows are invisible to the scan: it steps over any that follow a
   nested block before taking the extra step, so a script skips the same rows
   with or without them. */
script_data* get_next_command(const script_data* curr)
{

    curr = curr->next;
    for (; (curr) && ((curr->command_type != SCRIPT_END) && (curr->command_type != SCRIPT_END_ELSE_BEGIN));
         curr = curr->next)
        if (curr->command_type == SCRIPT_BEGIN) {
            curr = get_next_command(curr);
            /* The extra step must land where it would with no section rows:
             * a section labelling an empty else branch would otherwise take
             * the place of the END the step is meant to pass. */
            while (curr && curr->command_type == SCRIPT_SECTION)
                curr = curr->next;
            if (!curr)
                break; /* the nested block never ended */
        }

    if (curr)
        return curr->next;
    else
        return 0;
}

/* The command an IF guards: the next one that is not a section, so that a
 * section between an IF and its BEGIN (or its one command) changes nothing. */
static script_data* script_guarded(script_data* curr)
{
    for (curr = curr->next; curr && curr->command_type == SCRIPT_SECTION; curr = curr->next)
        ;
    return curr;
}

/* RESTYLE_OBJ <ob1-3> <vnum, int1-3 or obN.vnum>: changes the object, in place, into another
 * look of its family. A refusal changes nothing and is logged; the script carries on. */
static void restyle_script_object(info_script* info, script_data* curr)
{
    char errbuf[256];
    int script_no = (info->index >= 0 && info->index <= top_of_script_table)
        ? script_table[info->index].number
        : -1;
    int obj_var = curr->param[0];
    bool obj_var_ok = obj_var == SCRIPT_PARAM_OB1 || obj_var == SCRIPT_PARAM_OB2 || obj_var == SCRIPT_PARAM_OB3;
    obj_data* old_obj = obj_var_ok ? get_obj_param(obj_var, info) : 0;
    int vnum = curr->param[1];
    const char* problem = 0;
    char reason[96];

    /* The editor allows only these; a world file edited by hand can hold anything. */
    if (is_restyle_target_param(vnum)) {
        int* v = get_int_param(vnum, info);
        vnum = v ? *v : 0;
    } else if (get_param_text(vnum)) {
        problem = "target must be a vnum, int1-3 or obN.vnum";
    }
    if (!obj_var_ok)
        problem = "object must be ob1-3";
    if (!problem && (!old_obj || old_obj->item_number < 0)) {
        problem = "no object";
    } else if (!problem) {
        int old_vnum = obj_index[old_obj->item_number].virt;
        obj_data* new_obj = 0;
        switch (restyle_object(old_obj, real_object(vnum), &new_obj)) {
        case restyle_result::ok: {
            /* new_obj is old_obj, changed in place: the script's ob[] and the trigger's caller
             * still hold a valid object. */
            obj_data* top = new_obj;
            while (top->in_obj)
                top = top->in_obj;
            if (top->carried_by && !IS_NPC(top->carried_by))
                SET_BIT(PLR_FLAGS(top->carried_by), PLR_CRASH);
            return;
        }
        case restyle_result::no_such_object:
            report_script_vnum(info->index, curr, SREF_OBJ, vnum, 0);
            return;
        case restyle_result::same_object:
            sprintf(reason, "already obj %d", vnum);
            break;
        case restyle_result::not_same_family:
            sprintf(reason, "obj %d -> %d not same family", old_vnum, vnum);
            break;
        default:
            strcpy(reason, "no object");
            break;
        }
        problem = reason;
    }
    sprintf(errbuf, "SCRIPT ERROR: script #%d, line %d (%s): %s", script_no, curr->number,
        script_cmd_name(curr->command_type), problem);
    mudlog(errbuf, NRM, LEVEL_AREAGOD, TRUE);
}

// Logs a run refused for <reason> (running_script_frame::refusal_reason).
static void report_refused_run(const info_script* info, const char* reason)
{
    char error_message[256];
    int script_number = -1;
    if (info->index >= 0 && info->index <= top_of_script_table) {
        script_number = script_table[info->index].number;
    }
    const char* character_name = "none";
    if (info->ch[0] && GET_NAME(info->ch[0])) {
        character_name = GET_NAME(info->ch[0]);
    }
    const char* object_name = "none";
    if (info->ob[0] && info->ob[0]->short_description) {
        object_name = info->ob[0]->short_description;
    }
    snprintf(error_message, sizeof(error_message),
        "SYSERR: %s: script #%d not run: %s (limits %d deep, %d runs; ch1 %s, ob1 %s)", __func__,
        script_number, reason, MAX_SCRIPT_NESTING, MAX_SCRIPT_RUNS_PER_EVENT, character_name,
        object_name);
    log(error_message);
}

static bool is_worn_belt(const obj_data& object)
{
    return object.carried_by && object.carried_by->equipment[WEAR_WAISTE] == &object;
}

/* Takes <object> from whoever carries or wears it. A worn belt brings what hangs on it off too, as for
 * the remove command, but always into the wearer's inventory, however full it is. */
static void take_object_from_carrier(obj_data& object)
{
    char_data& carrier = *object.carried_by;
    const bool was_worn_belt = is_worn_belt(object);
    obj_from_char(&object);
    if (was_worn_belt) {
        take_off_items_on_belt(&carrier, false);
    }
}

/* Takes <object> out of the room, inventory, equipment or container it is in, if any, so that it is
 * nowhere. */
static void take_object_out(obj_data& object)
{
    if (object.in_room != NOWHERE) {
        obj_from_room(&object);
    } else if (object.carried_by) {
        take_object_from_carrier(object);
    } else if (object.in_obj) {
        const obj_data* outermost = object.in_obj;
        while (outermost->in_obj) {
            outermost = outermost->in_obj;
        }
        // Without a new save, a crash would give the owner the item back.
        if (outermost->carried_by && !IS_NPC(outermost->carried_by)) {
            SET_BIT(PLR_FLAGS(outermost->carried_by), PLR_CRASH);
        }
        obj_from_obj(&object);
    }
}

/* OBJ_TO_ROOM: moves <object> from wherever it is to the room at <room> in world[]. */
static void move_object_to_room(obj_data& object, int room)
{
    if (object.in_room == room) {
        return;
    }
    take_object_out(object);
    obj_to_room(&object, room);
}

/* OBJ_TO_CHAR: moves <object> from wherever it is to <receiver>'s inventory. */
static void move_object_to_char(obj_data& object, char_data& receiver)
{
    if (object.carried_by == &receiver && is_on_content_list(receiver.carrying, &object)) {
        return;
    }
    take_object_out(object);
    obj_to_char(&object, &receiver);
}

// What the event does when its script is refused by MAX_SCRIPT_NESTING or
// MAX_SCRIPT_RUNS_PER_EVENT.
enum class RefusedScriptOutcome { EVENT_GOES_AHEAD, EVENT_STOPS };

// Runs the script from <position> with <info>, and returns 1 to let the event go ahead or 0 if
// the script ended with RETURN_FALSE. A run refused at either limit runs nothing and returns 1
// for EVENT_GOES_AHEAD or 0 for EVENT_STOPS.
static int run_script(struct info_script* info, struct script_data* position,
    RefusedScriptOutcome when_refused)
{
    char output[500];
    int return_value = 1;
    int exit = FALSE;
    int x;
    int* ptrint;
    script_data* curr;
    char** wtxt = NULL;
    char* txt1 = 0;
    char* txt2 = 0;
    char* txt3 = 0;
    char_data* tmpch = 0;
    room_data* tmprm = NULL;
    room_data* tmprm2;
    char_data* tmpch2;
    struct waiting_type tmpwtl;
    obj_data* tmpobj = 0;
    int tobjcnt;
    int tmpint, tmpint2;
    struct follow_type *k, *next_fol;

    bool first_refusal_of_its_kind = false;
    const char* refusal = running_script_frame::refusal_reason(first_refusal_of_its_kind);
    if (refusal) {
        if (first_refusal_of_its_kind) {
            report_refused_run(info, refusal);
        }

        if (when_refused == RefusedScriptOutcome::EVENT_STOPS) {
            return 0;
        }
        return 1;
    }

    running_script_guard script_context;
    running_script_frame frame(info);
    PerfTimedScriptScope hang_place(PerfScriptKind::SCRIPT,
        script_table != nullptr && info->index >= 0 && info->index <= top_of_script_table
            ? script_table[info->index].number
            : -1);

    curr = position;
    if (!position)
        exit = TRUE;
    while (!exit) {
        running_script_index = info->index;
        running_script_cmd = curr;
        hang_place.at_line(curr->number);

        switch (curr->command_type) {

        case SCRIPT_ABORT:
            exit = TRUE;
            break;

        case SCRIPT_ASSIGN_EQ:
            if (curr->param[0] && curr->param[1]) {
                /* The slot indexes equipment[]; outside it, skip the line. */
                if (curr->param[2] < 0 || curr->param[2] >= MAX_WEAR) {
                    report_script_range(info->index, curr, "slot", curr->param[2], MAX_WEAR, 0);
                    /* A miss, like an empty slot: the result reads "not found". */
                    ptrint = get_int_param(curr->param[3], info);
                    if (ptrint == &info->ints[0] || ptrint == &info->ints[1] || ptrint == &info->ints[2])
                        *ptrint = 0;
                    curr = curr->next;
                    break;
                }
                /* Cleared first, as ASSIGN_INV and ASSIGN_ROOM do: with no
                 * character it used to keep an earlier line's object. */
                tmpobj = 0;
                tmpch = get_char_param(curr->param[0], info);
                if (tmpch)
                    tmpobj = tmpch->equipment[curr->param[2]];
                ptrint = get_int_param(curr->param[3], info);

                // just in case somone puts something like obj1.vnum here...
                if (!(ptrint == &info->ints[0] || ptrint == &info->ints[1] || ptrint == &info->ints[2]))
                    ptrint = 0;
                if (tmpobj) {
                    assign_obj_param(curr->param[1], info, tmpobj);
                    if (ptrint)
                        *ptrint = 1;
                } else if (ptrint)
                    *ptrint = 0;
            }
            curr = curr->next;
            break;

        case SCRIPT_ASSIGN_INV:
            if (curr->param[0] && curr->param[1] && curr->param[2] && curr->param[3]) {
                tmpobj = 0;
                tmpch = get_char_param(curr->param[2], info);
                if (tmpch) {
                    tmpobj = get_obj_in_list_num_containers(real_object(curr->param[0]), tmpch->carrying);
                    tobjcnt = count_obj_in_list(real_object(curr->param[0]), tmpch->carrying);
                    if (real_object(curr->param[0]) < 0)
                        report_script_vnum(info->index, curr, SREF_OBJ, curr->param[0], 0);
                }
                ptrint = get_int_param(curr->param[3], info);

                // just in case somone puts something like obj1.vnum here...
                if (!(ptrint == &info->ints[0] || ptrint == &info->ints[1] || ptrint == &info->ints[2]))
                    ptrint = 0;
                if (tmpobj) {
                    assign_obj_param(curr->param[1], info, tmpobj);
                    if (ptrint)
                        *ptrint = tobjcnt;
                } else if (ptrint)
                    *ptrint = 0;
            }
            curr = curr->next;
            break;

        case SCRIPT_ASSIGN_ROOM:
            if (curr->param[0] && curr->param[1] && curr->param[2] && curr->param[3]) {
                tmpobj = 0;
                tmprm = get_room_param(curr->param[2], info);
                if (tmprm) {
                    tmpobj = get_obj_in_list_vnum(curr->param[0], tmprm->contents);
                    tobjcnt = count_obj_in_list(real_object(curr->param[0]), tmprm->contents);
                    if (real_object(curr->param[0]) < 0)
                        report_script_vnum(info->index, curr, SREF_OBJ, curr->param[0], 0);
                }
                ptrint = get_int_param(curr->param[3], info);

                // just in case somone puts something like obj1.vnum here...
                if (!(ptrint == &info->ints[0] || ptrint == &info->ints[1] || ptrint == &info->ints[2]))
                    ptrint = 0;
                if (tmpobj) {
                    assign_obj_param(curr->param[1], info, tmpobj);
                    if (ptrint)
                        *ptrint = tobjcnt;
                } else if (ptrint)
                    *ptrint = 0;
            }
            curr = curr->next;
            break;

        case SCRIPT_ASSIGN_STR:
            if (curr->param[0] && curr->text) {
                wtxt = get_text_param_writable(curr->param[0], info);
                /* Only str1-3 and obN.name can be written; anything else
                 * crashed the server. */
                if (wtxt) {
                    const size_t text_size = strlen(curr->text) + 1;
                    char* new_text = nullptr;
                    CREATE(new_text, char, text_size);
                    script_format_text(new_text, text_size, curr->text, NULL);
                    /* obN.name: the object gets a text of its own with the new name; the text
                     * it showed stays with its prototype and the other copies sharing it. */
                    obj_data* renamed_object = nullptr;
                    for (obj_data* object : info->ob) {
                        if (object && wtxt == &object->short_description) {
                            renamed_object = object;
                        }
                    }
                    // str1-str3 own their text: release the old; the state releases the new one.
                    int owned_text = -1;
                    for (int text = 0; text < 3; ++text) {
                        if (wtxt == &info->str[text]) {
                            owned_text = text;
                        }
                    }

                    if (renamed_object) {
                        object_text::fields text = object_text_fields_of(*renamed_object);
                        text.short_description = take_allocated_string(new_text);
                        renamed_object->set_text(create_object_text(std::move(text)));
                    } else {
                        if (owned_text >= 0 && info->str_dynamic[owned_text]) {
                            RELEASE(*wtxt);
                        }
                        *wtxt = new_text;
                        if (owned_text >= 0) {
                            info->str_dynamic[owned_text] = 1;
                        }
                    }
                }
            }
            curr = curr->next;
            break;

        case SCRIPT_BEGIN:
            curr = curr->next;
            break;

        case SCRIPT_CHANGE_EXIT_TO:
            if (curr->param[0] && curr->param[2]) {
                tmprm = get_room_param(curr->param[0], info);
                tmpint = script_destination_room(curr->param[2], info, curr);
                if (tmprm && (tmpint != NOWHERE)) {
                    /* The old check (-1 < dir < 6) was always true, and a
                     * missing exit is a null pointer: either one crashed. */
                    if (curr->param[1] < 0 || curr->param[1] >= NUM_OF_DIRS
                        || !tmprm->dir_option[curr->param[1]])
                        report_script_bad_exit(info->index, curr, tmprm->number, curr->param[1]);
                    else
                        tmprm->dir_option[curr->param[1]]->to_room = tmpint;
                }
            }
            curr = curr->next;
            break;

        case SCRIPT_DO_DROP:
            if (curr->param[0] && curr->param[1]) {
                tmpch = get_char_param(curr->param[0], info);
                tmpobj = get_obj_param(curr->param[1], info);
                if (tmpch && tmpobj && (tmpobj->carried_by == tmpch))
                    perform_drop(tmpch, tmpobj, 0);
            }
            curr = curr->next;
            break;

        case SCRIPT_DO_EMOTE:
            if (curr->param[0] && curr->text) {
                tmpch = get_char_param(curr->param[0], info);
                if (tmpch)
                    do_emote(tmpch, curr->text, 0, 36, 0);
            }
            curr = curr->next;
            break;

        case SCRIPT_DO_FLEE:
            if (curr->param[0]) {
                tmpch = get_char_param(curr->param[0], info);
                if (tmpch)
                    do_flee(tmpch, "", 0, 0, 0);
            }
            curr = curr->next;
            break;

        case SCRIPT_DO_FOLLOW:
            // tmpch is follower
            // tmpch2 is leader
            if (curr->param[0] && curr->param[1]) {
                tmpch = get_char_param(curr->param[0], info);
                tmpch2 = get_char_param(curr->param[1], info);
                if (tmpch && tmpch2) {
                    if (circle_follow(tmpch, tmpch2, FOLLOW_MOVE)) {
                        stop_follower(tmpch2, FOLLOW_MOVE);
                    }
                    add_follower(tmpch, tmpch2, FOLLOW_MOVE);
                }
            }
            curr = curr->next;
            break;

        case SCRIPT_DO_GIVE:
            if (curr->param[0] && curr->param[1] && curr->param[2]) {
                tmpch = get_char_param(curr->param[0], info);
                tmpch2 = get_char_param(curr->param[1], info);
                tmpobj = get_obj_param(curr->param[2], info);
                if ((tmpch && tmpch2 && tmpobj) && (tmpobj->carried_by == tmpch))
                    perform_give(tmpch, tmpch2, tmpobj);
                tmpobj = 0;
                assign_obj_param(curr->param[2], info, tmpobj);
            }
            curr = curr->next;
            break;

        case SCRIPT_DO_HIT:
            if (curr->param[0] && curr->param[1]) {
                tmpch = get_char_param(curr->param[0], info);
                tmpch2 = get_char_param(curr->param[1], info);
                if (tmpch && tmpch2) {
                    tmpwtl.targ1.type = TARGET_CHAR;
                    tmpwtl.targ1.ptr.ch = tmpch2;
                    tmpwtl.targ1.ch_num = tmpch2->abs_number;
                    tmpwtl.cmd = CMD_HIT;
                    tmpwtl.subcmd = 0;
                    do_hit(tmpch, 0, &tmpwtl, CMD_HIT, SCMD_MURDER);
                }
            }
            curr = curr->next;
            break;

        case SCRIPT_DO_REMOVE:
            /* param[1] is the slot, and 0 is the light: testing it for
             * non-zero made the light impossible to remove, and the old range
             * check (-1 < slot < MAX_WEAR) was always true. */
            if (curr->param[0]) {
                if (curr->param[1] < 0 || curr->param[1] >= MAX_WEAR)
                    report_script_range(info->index, curr, "slot", curr->param[1], MAX_WEAR, 0);
                else {
                    tmpch = get_char_param(curr->param[0], info);
                    if (tmpch && tmpch->equipment[curr->param[1]])
                        perform_remove(tmpch, curr->param[1]);
                }
            }
            curr = curr->next;
            break;

        case SCRIPT_DO_SAY:
            if (curr->text && curr->param[0]) {
                txt1 = get_text_param(curr->param[1], info);
                script_format_text(output, sizeof(output), curr->text, txt1);
                tmpch = get_char_param(curr->param[0], info);
                if (tmpch)
                    do_say(tmpch, output, 0, 0, 0);
            }
            curr = curr->next;
            break;

        case SCRIPT_DO_SOCIAL:
            if (curr->text && curr->param[0])
                if ((tmpint = find_action(curr->text)) != -1) {
                    tmpch = get_char_param(curr->param[0], info);
                    tmpch2 = get_char_param(curr->param[1], info);
                    /* An unset performer crashed the server. */
                    if (!tmpch) {
                        curr = curr->next;
                        break;
                    }
                    if ((tmpch2) && (tmpch2->in_room == tmpch->in_room)) {
                        tmpwtl.targ1.ptr.ch = tmpch2;
                        tmpwtl.targ1.type = TARGET_CHAR;
                        tmpwtl.targ1.ch_num = tmpwtl.targ1.ptr.ch->abs_number;
                    } else {
                        tmpwtl.targ1.type = TARGET_NONE;
                        tmpwtl.targ1.ptr.ch = 0;
                    }
                    tmpwtl.cmd = CMD_SOCIAL;
                    tmpwtl.subcmd = tmpint;
                    do_action(tmpch, curr->text, &tmpwtl, 0, 0);
                }
            curr = curr->next;
            break;

        case SCRIPT_DO_WAIT:
            if ((curr->param[0]) && (info->ch[0]) && !(IS_SET(info->ch[0]->specials.affected_by, AFF_WAITING))) {
                // When the wait ends, the waiting character resumes from its own state. That is
                // <info> only for the mob whose script this is, not for an object's script or a
                // mob loaded into ch1; those resume nothing, so a row left in their state by an
                // earlier pause is cleared.
                char_data* waiter = info->ch[0];
                info_script* waiter_state = waiter->specials.script_info;
                if (waiter_state == info) {
                    // Null at the script's last row: the script ends when the wait does.
                    info->next_command = curr->next;
                } else if (waiter_state) {
                    waiter_state->next_command = nullptr;
                }
                (void)WAIT_STATE_BRIEF(waiter, curr->param[0], CMD_SCRIPT, 0, 0, AFF_WAITING);
            }
            exit = TRUE;
            break;

        case SCRIPT_DO_WEAR:
            if (curr->param[0] && curr->param[1]) {
                tmpch = get_char_param(curr->param[0], info);
                tmpobj = get_obj_param(curr->param[1], info);
                /* find_eq_pos reads the object: an unset one crashed the server. */
                tmpint = (tmpch && tmpobj) ? find_eq_pos(tmpch, tmpobj, 0) : -1;
                // An ON_WEAR script freeing the object or wearer empties every variable naming it.
                if ((tmpint >= 0) && tmpch && tmpobj && (tmpobj->carried_by == tmpch) && (tmpch->equipment[tmpint] != tmpobj)) {
                    perform_wear(tmpch, tmpobj, tmpint);
                }
            }
            curr = curr->next;
            break;

        case SCRIPT_DO_YELL:
            if (curr->text && curr->param[0]) {
                txt1 = get_text_param(curr->param[1], info);
                script_format_text(output, sizeof(output), curr->text, txt1);
                tmpch = get_char_param(curr->param[0], info);
                if (tmpch)
                    do_gen_com(tmpch, output, 0, 0, SCMD_YELL);
            }
            curr = curr->next;
            break;

        case SCRIPT_END:
            curr = curr->next;
            break;

        case SCRIPT_SECTION: /* a title in the editor's list; nothing to run */
            curr = curr->next;
            break;

        case SCRIPT_END_ELSE_BEGIN:
            curr = get_next_command(curr);
            break;

        case SCRIPT_EQUIP_CHAR:
            if (curr->param[0]) {
                tmpch = get_char_param(curr->param[0], info);
                if (tmpch) {
                    for (tmpint = 1; tmpint < 6; tmpint++) {
                        /* A 0 slot is empty.  Skip it before the lookup: real
                         * number 0 is a valid object, so an object with vnum 0
                         * would otherwise load into every empty slot. */
                        if (!curr->param[tmpint])
                            continue;
                        if ((tmpint2 = real_object(curr->param[tmpint])) >= 0) {
                            tmpobj = read_object(tmpint2, REAL);
                            obj_to_char(tmpobj, tmpch);
                        } else
                            report_script_vnum(info->index, curr, SREF_OBJ, curr->param[tmpint], 0);
                    }
                    do_wear(tmpch, "all", 0, 0, 0);
                }
            }
            curr = curr->next;
            break;

        case SCRIPT_EXTRACT_CHAR:
            if (curr->param[0]) {
                tmpch = get_char_param(curr->param[0], info);
                if (tmpch) {
                    if (IS_NPC(tmpch))
                        extract_char(tmpch);
                    tmpch = 0;
                    assign_char_param(curr->param[0], info, tmpch);
                }
            }
            curr = curr->next;
            break;

        case SCRIPT_EXTRACT_OBJ:
            if (curr->param[0]) {
                tmpobj = get_obj_param(curr->param[0], info);
                if (tmpobj) {
                    if (is_worn_belt(*tmpobj)) {
                        // What hangs on it stays with the wearer.
                        take_object_from_carrier(*tmpobj);
                    }
                    extract_obj(tmpobj);
                }
                tmpobj = 0;
                assign_obj_param(curr->param[0], info, tmpobj);
            }
            curr = curr->next;
            break;

        case SCRIPT_RESTYLE_OBJ:
            restyle_script_object(info, curr);
            curr = curr->next;
            break;

        case SCRIPT_GAIN_EXP:
            if (curr->param[0] && curr->param[1]) {
                tmpch = get_char_param(curr->param[0], info);
                ptrint = get_int_param(curr->param[1], info);
                if (tmpch && ptrint)
                    if (!IS_NPC(tmpch)) {
                        int exp;

                        exp = *ptrint;
                        if (GET_LEVEL(tmpch) > 30) {
                            exp = exp * 25 / GET_LEVEL(tmpch);
                            exp = 6 * exp / (GET_LEVEL(tmpch) - 25);
                        }
                        gain_exp(tmpch, exp);
                    }
            }
            curr = curr->next;
            break;

        case SCRIPT_IF_INT_EQUAL:
            if (curr->param[0] && curr->param[1]) {
                const std::optional<int> left = read_script_number(curr->param[0], info);
                const std::optional<int> right = read_script_number(curr->param[1], info);
                if (left && right) {
                    if (*left == *right) {
                        curr = curr->next;
                    } else {
                        if (script_guarded(curr)) {
                            if (script_guarded(curr)->command_type == SCRIPT_BEGIN) {
                                curr = script_guarded(curr);
                                curr = get_next_command(curr);
                            } else
                                curr = script_guarded(curr)->next;
                        } else
                            exit = TRUE;
                    }
                } else
                    exit = TRUE;
            } else
                exit = TRUE;
            break;

        case SCRIPT_IF_INT_LESS:
            if (curr->param[0] && curr->param[1]) {
                const std::optional<int> left = read_script_number(curr->param[0], info);
                const std::optional<int> right = read_script_number(curr->param[1], info);
                if (left && right) {
                    if (*left < *right) {
                        curr = curr->next;
                    } else {
                        if (script_guarded(curr)) {
                            if (script_guarded(curr)->command_type == SCRIPT_BEGIN) {
                                curr = script_guarded(curr);
                                curr = get_next_command(curr);
                            } else
                                curr = script_guarded(curr)->next;
                        } else
                            exit = TRUE;
                    }
                } else
                    exit = TRUE;
            } else
                exit = TRUE;
            break;

        case SCRIPT_IF_INT_GREATER:
            if (curr->param[0] && curr->param[1]) {
                const std::optional<int> left = read_script_number(curr->param[0], info);
                const std::optional<int> right = read_script_number(curr->param[1], info);
                if (left && right) {
                    if (*left > *right) {
                        curr = curr->next;
                    } else {
                        if (script_guarded(curr)) {
                            if (script_guarded(curr)->command_type == SCRIPT_BEGIN) {
                                curr = script_guarded(curr);
                                curr = get_next_command(curr);
                            } else
                                curr = script_guarded(curr)->next;
                        } else
                            exit = TRUE;
                    }
                } else
                    exit = TRUE;
            } else
                exit = TRUE;
            break;

        case SCRIPT_IF_INT_TRUE:
            if (curr->param[0]) {
                ptrint = 0;
                ptrint = get_int_param(curr->param[0], info);
                if (ptrint) {
                    if (*ptrint > 0) {
                        curr = curr->next;
                    } else {
                        if (script_guarded(curr)) {
                            if (script_guarded(curr)->command_type == SCRIPT_BEGIN) {
                                curr = script_guarded(curr);
                                curr = get_next_command(curr);
                            } else
                                curr = script_guarded(curr)->next;
                        } else
                            exit = TRUE;
                    }
                } else
                    exit = TRUE;
            } else
                exit = TRUE;
            break;

        case SCRIPT_IF_INT_FALSE:
            if (!curr->param[0]) {
                exit = TRUE;
                break;
            }
            ptrint = 0;
            ptrint = get_int_param(curr->param[0], info);
            if (!ptrint) {
                exit = TRUE;
                break;
            }
            if (*ptrint < 1) {
                curr = curr->next;
            } else {
                if (script_guarded(curr)) {
                    if (script_guarded(curr)->command_type == SCRIPT_BEGIN) {
                        curr = script_guarded(curr);
                        curr = get_next_command(curr);
                    } else {
                        curr = script_guarded(curr)->next;
                    }
                } else {
                    exit = TRUE;
                }
            }
            break;

        case SCRIPT_IF_IS_NPC:
            if (curr->param[0]) {
                tmpch = get_char_param(curr->param[0], info);
                if (tmpch) {
                    if (IS_NPC(tmpch)) {
                        curr = curr->next;
                    } else {
                        if (script_guarded(curr)) {
                            if (script_guarded(curr)->command_type == SCRIPT_BEGIN) {
                                curr = script_guarded(curr);
                                curr = get_next_command(curr);
                            } else
                                curr = script_guarded(curr)->next;
                        } else
                            exit = TRUE;
                    }
                } else
                    exit = TRUE;
            } else
                exit = TRUE;
            break;

        case SCRIPT_IF_ROOM_SUNLIT:
            if (!curr->param[0]) {
                exit = TRUE;
                break;
            }
            tmprm = get_room_param(curr->param[0], info);
            if (!tmprm) {
                exit = TRUE;
                break;
            }
            /* IS_SUNLIT takes the room's place in world[], not its vnum. */
            if (IS_SUNLIT(real_room(tmprm->number))) {
                curr = curr->next;
            } else {
                if (!script_guarded(curr)) {
                    exit = TRUE;
                    break;
                }
                if (script_guarded(curr)->command_type == SCRIPT_BEGIN) {
                    curr = script_guarded(curr);
                    curr = get_next_command(curr);
                } else {
                    curr = script_guarded(curr)->next;
                }
            }
            break;

        case SCRIPT_IF_STR_CONTAINS:
            if (curr->param[0]) {
                txt1 = get_text_param(curr->param[0], info);
                if (txt1) {
                    // CREATE(txt2, char, strlen(txt1));
                    // strcpy(txt2, txt1);
                    txt2 = str_dup(txt1);
                    for (txt3 = txt2; *txt3; txt3++)
                        *txt3 = ascii::to_upper(*txt3);
                    // Bug: calls strstr(txt2, nullptr) when the row has no text. The match is
                    // case-blind only if the builder typed curr->text in capitals, as the editor
                    // asks.
                    if (strstr(txt2, curr->text)) {
                        RELEASE(txt2);
                        txt2 = 0;
                        curr = curr->next;
                    } else {
                        RELEASE(txt2);
                        txt2 = 0;
                        if (script_guarded(curr)) {
                            if (script_guarded(curr)->command_type == SCRIPT_BEGIN) {
                                curr = script_guarded(curr);
                                curr = get_next_command(curr);
                            } else
                                curr = script_guarded(curr)->next;
                        } else
                            exit = TRUE;
                    }
                } else
                    exit = TRUE;
            } else
                exit = TRUE;
            break;

        case SCRIPT_IF_STR_EQUAL:
            if (curr->param[0]) {
                txt1 = get_text_param(curr->param[0], info);
                if (txt1) {
                    // Bug: reads curr->text without checking curr->text != nullptr.
                    if (ascii::equals_ignoring_case(txt1, curr->text)) {
                        curr = curr->next;
                    } else {
                        if (script_guarded(curr)) {
                            if (script_guarded(curr)->command_type == SCRIPT_BEGIN) {
                                curr = script_guarded(curr);
                                curr = get_next_command(curr);
                            } else
                                curr = script_guarded(curr)->next;
                        } else
                            exit = TRUE;
                    }
                } else
                    exit = TRUE;
            } else
                exit = TRUE;
            break;

        case SCRIPT_LOAD_MOB:
            if (curr->param[0] && curr->param[1]) {
                int rnum = real_mobile(curr->param[0]);
                if (rnum < 0) {
                    // Reported here, the line loads nothing and the script goes on.
                    report_script_vnum(info->index, curr, SREF_MOB, curr->param[0], 0);
                } else {
                    tmpch = read_mobile(rnum, REAL);
                    if (tmpch) {
                        assign_char_param(curr->param[1], info, tmpch);
                    }
                }
            }
            curr = curr->next;
            break;

        case SCRIPT_LOAD_OBJ:
            if (curr->param[0] && curr->param[1]) {
                int rnum = real_object(curr->param[0]);
                if (rnum < 0)
                    report_script_vnum(info->index, curr, SREF_OBJ, curr->param[0], 0);
                // Bug (cosmetic): still calls read_object(rnum, REAL) when rnum < 0; read_object
                // refuses it but logs a second SYSERR after the vnum report. LOAD_MOB skips the
                // call.
                tmpobj = read_object(rnum, REAL);
                if (tmpobj)
                    assign_obj_param(curr->param[1], info, tmpobj);
            }
            curr = curr->next;
            break;

        case SCRIPT_LOAD_OBJ_X:
            /* Always copies ob1; with ob1 unset it crashed the server. */
            if (curr->param[0] && curr->param[1] && info->ob[0]) {
                tmpobj = read_object(info->ob[0]->item_number, REAL);
                if (tmpobj) {
                    assign_obj_param(curr->param[1], info, tmpobj);
                }
            }
            curr = curr->next;
            break;

        case SCRIPT_OBJ_FROM_CHAR:
            if (curr->param[0] && curr->param[1]) {
                tmpobj = get_obj_param(curr->param[0], info);
                tmpch = get_char_param(curr->param[1], info);
                if (tmpobj && tmpch)
                    if (tmpobj->carried_by == tmpch)
                        take_object_from_carrier(*tmpobj);
            }
            curr = curr->next;
            break;

        case SCRIPT_OBJ_FROM_ROOM:
            if (curr->param[0] && curr->param[1]) {
                tmpobj = get_obj_param(curr->param[0], info);
                tmprm = get_room_param(curr->param[1], info);
                if (tmpobj && tmprm)
                    /* Was "in_room >= 0 ? room vnum : 0 == wanted", which took the
                     * object out of whatever room it was in.  All 73 live lines
                     * already name the object's own room or extract it next. */
                    if (tmpobj->in_room >= 0 && world[tmpobj->in_room].number == tmprm->number)
                        obj_from_room(tmpobj);
            }
            curr = curr->next;
            break;

        case SCRIPT_OBJ_TO_CHAR:
            if (curr->param[0] && curr->param[1]) {
                tmpobj = get_obj_param(curr->param[0], info);
                tmpch = get_char_param(curr->param[1], info);
                if (tmpobj && tmpch)
                    move_object_to_char(*tmpobj, *tmpch);
            }
            curr = curr->next;
            break;

        case SCRIPT_OBJ_TO_ROOM:
            if (curr->param[0] && curr->param[1]) {
                tmpobj = get_obj_param(curr->param[0], info);
                tmprm = get_room_param(curr->param[1], info);
                if (tmpobj && tmprm)
                    move_object_to_room(*tmpobj, real_room(tmprm->number));
            }
            curr = curr->next;
            break;

        case SCRIPT_PAGE_ZONE_MAP:
            if (curr->param[0] && curr->param[1]) {
                tmpch = get_char_param(curr->param[0], info);
                for (tmpint = 0; (tmpint <= top_of_zone_table) && (zone_table[tmpint].number != curr->param[1]); tmpint++)
                    ;
                if ((tmpch) && (tmpint <= top_of_zone_table))
                    send_to_char(zone_table[tmpint].map, tmpch);
            }
            curr = curr->next;
            break;

        // Could possibly add attacktype to this to create different corpses...?
        case SCRIPT_RAW_KILL:
            if (curr->param[0]) {
                tmpch = get_char_param(curr->param[0], info);
                if (tmpch)
                    raw_kill(tmpch, NULL, 0);
            }
            curr = curr->next;
            break;

        case SCRIPT_RETURN_FALSE:
            return_value = FALSE;
            exit = TRUE;
            break;

        case SCRIPT_SEND_TO_CHAR:
            if (curr->text && curr->param[0]) {
                tmpch = get_char_param(curr->param[0], info);
                txt1 = get_text_param(curr->param[1], info);
                script_format_text(output, sizeof(output), curr->text, txt1);
                if (tmpch) {
                    send_to_char(output, tmpch);
                    send_to_char("\n", tmpch);
                }
            }
            curr = curr->next;
            break;

        case SCRIPT_SEND_TO_ROOM:
            if (curr->text && curr->param[0]) {
                tmprm = get_room_param(curr->param[0], info);
                txt1 = get_text_param(curr->param[1], info);
                script_format_text(output, sizeof(output), curr->text, txt1);
                if (tmprm) {
                    send_to_room(output, real_room(tmprm->number));
                    send_to_room("\n", real_room(tmprm->number));
                }
            }
            curr = curr->next;
            break;

        case SCRIPT_SEND_TO_ROOM_X:
            if (curr->text && curr->param[0] && curr->param[1]) {
                tmprm = get_room_param(curr->param[0], info);
                tmpch = get_char_param(curr->param[1], info);
                txt1 = get_text_param(curr->param[2], info);
                script_format_text(output, sizeof(output), curr->text, txt1);
                if (tmprm && tmpch) {
                    send_to_room_except(output, real_room(tmprm->number), tmpch);
                    send_to_room_except("\n", real_room(tmprm->number), tmpch);
                }
            }
            curr = curr->next;
            break;

        /* As with DO_SAY: a mob does not hear itself, leading spaces are dropped, and an empty text
         * or someone unset sends nothing. */
        case SCRIPT_SIGNAL_ROOM:
        case SCRIPT_SIGNAL_CHAR:
            if (curr->text && curr->param[0] && curr->param[1]) {
                script_format_text(output, sizeof(output), curr->text, get_text_param(curr->param[2], info));
                char* const signal_text = output + strspn(output, " ");
                char_data* const sender = get_char_param(curr->param[0], info);
                if (sender && *signal_text) {
                    if (curr->command_type == SCRIPT_SIGNAL_ROOM) {
                        if (room_data* const room = get_room_param(curr->param[1], info)) {
                            trigger_room_hear(ON_HEAR_SIGNAL, *room, sender, signal_text);
                        } else {
                            report_room_not_found(curr->param[1], info, curr);
                        }
                    } else {
                        char_data* const target = get_char_param(curr->param[1], info);
                        if (target && target != sender && IS_NPC(target)) {
                            call_trigger(ON_HEAR_SIGNAL, target, sender, signal_text);
                        }
                    }
                }
            }
            curr = curr->next;
            break;

        case SCRIPT_SET_EXIT_STATE:
            /* param[0] is the direction, and 0 is north: testing it for
             * non-zero made every north door impossible to set.  Check the
             * range instead, since set_exit_state indexes the exits with it. */
            if (curr->param[0] >= 0 && curr->param[0] < NUM_OF_DIRS) {
                tmprm = get_room_param(curr->param[2], info);
                if (set_exit_state(tmprm, curr->param[0], curr->param[1])) {
                    tmpint = tmprm->dir_option[curr->param[0]]->to_room;
                    tmprm2 = &world[tmpint];
                    if ((tmprm2) && (tmprm2->dir_option[rev_dir[curr->param[0]]]) && (tmprm2->dir_option[rev_dir[curr->param[0]]]->to_room == real_room(tmprm->number)))
                        set_exit_state(tmprm2, rev_dir[curr->param[0]], curr->param[1]);
                }
            } else
                report_script_range(info->index, curr, "direction", curr->param[0], NUM_OF_DIRS, 0);
            curr = curr->next;
            break;

        /* All binary integer operations int1 = f(int2, int3) */
        case SCRIPT_SET_INT_SUM:
        case SCRIPT_SET_INT_SUB:
        case SCRIPT_SET_INT_MULT:
        case SCRIPT_SET_INT_DIV:
        case SCRIPT_SET_INT_RANDOM: {
            const std::optional<int> first = read_script_number(curr->param[1], info);
            const std::optional<int> second = read_script_number(curr->param[2], info);
            if (first && second) {
                x = int_binary_op(info, curr->command_type, *first, *second);
                set_int_value(info, curr->param[0], x);
            } else
                vmudlog(BRF, "Two arguments required for binary integer "
                             "operation in script #%d, but only one given",
                    script_table[info->index].number);

            curr = curr->next;
            break;
        }

        /*
         * This is technically a unary op--however, it sets the
         * variable pointed to by param[1] to the value of param[0],
         * so param[0] is NOT a variable, it is a valid integer
         * value.
         */
        case SCRIPT_SET_INT_VALUE:
            set_int_value(info, curr->param[1], curr->param[0]);
            curr = curr->next;
            break;

        /*
         * All 0-ary integer operations.  I.e., get some value
         * directly from the system.
         */
        case SCRIPT_SET_INT_WAR_STATUS:
            x = int_0ary_op(info, curr->command_type);
            set_int_value(info, curr->param[0], x);
            curr = curr->next;
            break;

        case SCRIPT_TELEPORT_CHAR:
            if (curr->param[0] && curr->param[1]) {
                tmpch = get_char_param(curr->param[1], info);
                tmpint = script_destination_room(curr->param[0], info, curr);
                if ((tmpch) && (tmpint > -1)) {
                    if (IS_RIDING(tmpch))
                        stop_riding(tmpch);
                    for (k = tmpch->followers; k; k = next_fol) {
                        next_fol = k->next;
                        if (!IS_NPC(k->follower))
                            continue;
                        if (k->follower->in_room != tmpch->in_room)
                            continue;
                        char_from_room(k->follower);
                        char_to_room(k->follower, tmpint);
                    }
                    char_from_room(tmpch);
                    char_to_room(tmpch, tmpint);
                }
            }
            curr = curr->next;
            break;

        case SCRIPT_TELEPORT_CHAR_X:
            if (curr->param[0] && curr->param[1]) {
                tmpch = get_char_param(curr->param[1], info);
                tmpint = script_destination_room(curr->param[0], info, curr);
                if ((tmpch) && (tmpint > -1)) {
                    if (IS_RIDING(tmpch))
                        stop_riding(tmpch);
                    char_from_room(tmpch);
                    char_to_room(tmpch, tmpint);
                }
            }
            curr = curr->next;
            break;

        case SCRIPT_TELEPORT_CHAR_XL:
            if (curr->param[0] && curr->param[1]) {
                tmpch = get_char_param(curr->param[1], info);
                if (tmpch) {
                    tmprm = get_room_param(curr->param[0], info);
                    if (!tmprm) {
                        report_room_not_found(curr->param[0], info, curr);
                    } else {
                        if (IS_RIDING(tmpch)) {
                            stop_riding(tmpch);
                        }
                        char_from_room(tmpch);
                        char_to_room(tmpch, real_room(tmprm->number));
                    }
                }
            }
            curr = curr->next;
            break;

        default:
            exit = TRUE;
            break;
        }
        if ((!curr) || (curr->command_type == SCRIPT_ABORT))
            exit = TRUE;
    }
    return return_value;
}

// As run_script(info, position, when_refused) with EVENT_GOES_AHEAD: a refused run returns 1.
int run_script(struct info_script* info, struct script_data* position)
{
    return run_script(info, position, RefusedScriptOutcome::EVENT_GOES_AHEAD);
}

// *******************************************************************************
// ***************************** Triggers for rooms ******************************
// *******************************************************************************

// Empty functions for now - rooms do not have scripts yet

// A room's reaction to a character's entry

int trigger_room_enter(const room_data* room, const char_data* ch)
{
    return 1;
}

// *******************************************************************************
// *********************** Triggers and commands for characters ******************
// *******************************************************************************

void continue_char_script(char_data* ch)
{
    // As at the start of any run: what the variables named before the pause may be gone.
    trigger_state state(ch->specials.script_info, -1);
    info_script& info = state.info();
    info.ch[0] = ch;
    ch->delay.cmd = 0;
    run_script(&info, info.next_command);
}

// Runs ch's ON_BEFORE_ENTER script (ch1=ch, ch2=vict, rm1=room); returning 0 blocks entry.
int trigger_before_char_enter(char_data* ch, char_data* vict, room_data* room)
{
    int index;
    int return_value = 1;
    script_data* script_position;

    if (IS_AFFECTED(ch, AFF_WAITING))
        return 1;

    if ((script_position = char_has_script(&index, ch->specials.script_number, ON_BEFORE_ENTER)))
        if (script_position->next) {
            trigger_state state(ch->specials.script_info, index);
            info_script& info = state.info();
            info.ch[0] = ch;
            info.ch[1] = vict;
            info.rm[0] = room;
            // A guard whose script was refused keeps the door shut.
            return_value = run_script(&info, script_position->next,
                RefusedScriptOutcome::EVENT_STOPS);
        }
    return return_value;
}

// Runs vict's ON_DAMAGE script (ch1=vict, ch2=ch); returning 0 cancels the damage.
int trigger_char_damage(char_data* vict, char_data* ch)
{
    int index;
    int return_value = 1;
    script_data* script_position;

    if (IS_AFFECTED(ch, AFF_WAITING))
        return 1;
    if ((script_position = char_has_script(&index, vict->specials.script_number, ON_DAMAGE)))
        if (script_position->next) {
            trigger_state state(vict->specials.script_info, index);
            info_script& info = state.info();
            info.ch[0] = vict;
            info.ch[1] = ch;
            // A blow whose damage script was refused deals no damage.
            return_value = run_script(&info, script_position->next,
                RefusedScriptOutcome::EVENT_STOPS);
        }
    return return_value;
}

// Runs ch's ON_DIE script (ch1=ch); returning 0 prevents death.
int trigger_char_die(char_data* ch)
{
    int index;
    int return_value = 1;
    script_data* script_position;

    // This could potentially be a problem - someone dying bashed not executing their script
    if (IS_AFFECTED(ch, AFF_WAITING))
        return 1;
    if ((script_position = char_has_script(&index, ch->specials.script_number, ON_DIE)))
        if (script_position->next) {
            trigger_state state(ch->specials.script_info, index);
            info_script& info = state.info();
            info.ch[0] = ch;
            return_value = run_script(&info, script_position->next);
        }
    return return_value;
}

// Runs ch's ON_PATH_END script (ch1=ch) when a walker mob finishes its path or loop.
int trigger_char_path_end(char_data* ch)
{
    int index;
    int return_value = 1;
    script_data* script_position;

    if (IS_AFFECTED(ch, AFF_WAITING))
        return 1;
    if ((script_position = char_has_script(&index, ch->specials.script_number, ON_PATH_END)))
        if (script_position->next) {
            trigger_state state(ch->specials.script_info, index);
            info_script& info = state.info();
            info.ch[0] = ch;
            return_value = run_script(&info, script_position->next);
        }
    return return_value;
}

// Runs ch's ON_ENTER script (ch1=ch, ch2=vict, rm1=room) after vict enters room.
int trigger_char_enter(char_data* ch, char_data* vict, room_data* room)
{
    int index;
    int return_value = 1;
    script_data* script_position;

    if (IS_AFFECTED(ch, AFF_WAITING))
        return 1;
    if ((script_position = char_has_script(&index, ch->specials.script_number, ON_ENTER)))
        if (script_position->next) {
            trigger_state state(ch->specials.script_info, index);
            info_script& info = state.info();
            info.ch[0] = ch;
            info.ch[1] = vict;
            info.rm[0] = room;
            return_value = run_script(&info, script_position->next);
        }
    return return_value;
}

/* Runs <hearer>'s ON_HEAR_SIGNAL script with ch1 the hearer, ch2 the speaker (who may be null) and
 * str1 the text. A waiting mob hears nothing. Unlike the other triggers, this one leaves a script
 * the hearer is in the middle of its variables. */
static int run_signal_script(char_data* hearer, char_data* speaker, char* text)
{
    if (IS_AFFECTED(hearer, AFF_WAITING)) {
        return 1;
    }
    int index;
    const script_data* const trigger_row = char_has_script(&index, hearer->specials.script_number, ON_HEAR_SIGNAL);
    if (!trigger_row || !trigger_row->next) {
        return 1;
    }
    const separate_answer_state separate_state(*hearer);
    trigger_state state(hearer->specials.script_info, index);
    info_script& info = state.info();
    info.ch[0] = hearer;
    info.ch[1] = speaker;
    set_script_text(info, 0, text);
    return run_script(&info, trigger_row->next);
}

// Runs ch's ON_HEAR_SAY and then ON_HEAR_YELL scripts (ch1=ch, ch2=speaking, str1=text).
int trigger_char_hear(char_data* ch, char_data* speaking, char* text)
{
    int index;
    int return_value = 1;
    script_data* script_position;

    if (IS_AFFECTED(ch, AFF_WAITING))
        return 1;
    freed_watch hearer_watch(ch);
    freed_watch speaker_watch(speaking);
    if ((script_position = char_has_script(&index, ch->specials.script_number, ON_HEAR_SAY)))
        if (script_position->next) {
            trigger_state state(ch->specials.script_info, index);
            info_script& info = state.info();
            info.ch[0] = ch;
            info.ch[1] = speaking;
            set_script_text(info, 0, text);
            return_value = run_script(&info, script_position->next);
        }
    /* The yell script is looked up on the mob, which the say script may have removed; a speaker
     * it removed is nobody to the yell script. */
    if (hearer_watch.freed()) {
        return return_value;
    }
    if (speaker_watch.freed()) {
        speaking = nullptr;
    }
    if ((script_position = char_has_script(&index, ch->specials.script_number, ON_HEAR_YELL))) {
        if (script_position->next) {
            trigger_state state(ch->specials.script_info, index);
            info_script& info = state.info();
            info.ch[0] = ch;
            info.ch[1] = speaking;
            set_script_text(info, 0, text);
            return_value = run_script(&info, script_position->next);
        }
    }
    return return_value;
}

// Runs ch1's ON_RECEIVE script (ch1=receiver, ch2=giver, ob1=object).
int trigger_char_receive(char_data* ch1, char_data* ch2, obj_data* ob1)
{
    int index;
    int return_value = 1;
    script_data* script_position;

    if (IS_AFFECTED(ch1, AFF_WAITING))
        return 1;
    if ((script_position = char_has_script(&index, ch1->specials.script_number, ON_RECEIVE)))
        if (script_position->next) {
            trigger_state state(ch1->specials.script_info, index);
            info_script& info = state.info();
            info.ch[0] = ch1;
            info.ch[1] = ch2;
            info.ob[0] = ob1;
            return_value = run_script(&info, script_position->next);
        }

    return return_value;
}

// *******************************************************************************
// **************************** Triggers for objects *****************************
// *******************************************************************************

// Runs obj's ON_DAMAGE script (ch1=vict, ch2=ch, ob1=obj); returning 0 cancels the damage.
int trigger_object_damage(obj_data* obj, char_data* vict, char_data* ch)
{
    int index;
    script_data* script_position;
    int return_value = 1;

    if ((script_position = char_has_script(&index, obj->obj_flags.script_number, ON_DAMAGE)))
        if (script_position->next) {
            trigger_state state(obj->obj_flags.script_info, index);
            info_script& info = state.info();
            info.ch[0] = vict;
            info.ch[1] = ch;
            info.ob[0] = obj;
            // A blow whose damage script was refused deals no damage.
            return_value = run_script(&info, script_position->next,
                RefusedScriptOutcome::EVENT_STOPS);
        }

    return return_value;
}

/* Runs <obj>'s own <trigger_type> script with <ch> as ch1 and the object as ob1, and returns what
 * the script returned (1 when the object has no such script). <out_object_freed> is set when the
 * object was freed while the script ran; it must then not be touched. */
static int trigger_object_event(int trigger_type, obj_data* obj, char_data* ch,
    bool& out_object_freed)
{
    int index;
    out_object_freed = false;

    script_data* script_position
        = char_has_script(&index, obj->obj_flags.script_number, trigger_type);
    if (!script_position || !script_position->next) {
        return 1;
    }

    trigger_state state(obj->obj_flags.script_info, index);
    info_script& info = state.info();
    info.ch[0] = ch;
    info.ob[0] = obj;

    freed_watch watch(obj);
    const int script_result = run_script(&info, script_position->next);
    out_object_freed = watch.freed();
    return script_result;
}

object_trigger_result call_object_trigger(int trigger_type, obj_data* object, char_data* character)
{
    char error_message[128];

    if (!object) {
        snprintf(error_message, sizeof(error_message), "SYSERR: %s: trigger %d for no object",
            __func__, trigger_type);
        log(error_message);
        return object_trigger_result::object_extracted;
    }

    switch (trigger_type) {
    case ON_DRINK:
    case ON_EAT:
    case ON_EXAMINE_OBJECT:
    case ON_PULL:
    case ON_WEAR:
        break;
    default:
        snprintf(error_message, sizeof(error_message),
            "SYSERR: %s: trigger %d is not an object's own trigger", __func__, trigger_type);
        log(error_message);
        return object_trigger_result::proceed;
    }

    bool object_freed = false;
    const int script_result = trigger_object_event(trigger_type, object, character, object_freed);
    if (object_freed) {
        return object_trigger_result::object_extracted;
    }
    if (!script_result) {
        return object_trigger_result::refused;
    }
    return object_trigger_result::proceed;
}
