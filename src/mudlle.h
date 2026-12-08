// Mudlle mobile-program VM state, target list, and stack accessors.

#ifndef MUDLLE_H
#define MUDLLE_H

#include "interpre.h"
#include "structs.h" /* For the txt_block structure */

// Entry type tags stored in special_list::field[].type.
inline constexpr int SPECIAL_MARK = -2; // Sentinel marker kept in the target list.
inline constexpr int SPECIAL_VOID = -1; // Unused free slot in special_list::field[].
inline constexpr int SPECIAL_NULL = TARGET_NONE;
inline constexpr int SPECIAL_CHAR = TARGET_CHAR;
inline constexpr int SPECIAL_OBJ = TARGET_OBJ;
inline constexpr int SPECIAL_ROOM = TARGET_ROOM;
inline constexpr int SPECIAL_TEXT = TARGET_TEXT;
inline constexpr int SPECIAL_FILE = 17; // File tag (no corresponding mud target type).

// Call-stack depth limit (indexed by ch->specials.tactics) and stack/list capacity.
inline constexpr int SPECIAL_CALLLIST = 10;
inline constexpr int SPECIAL_STACKLEN = 50;

// VM register accessors layered onto char_data fields reused by mudlle mobiles:
// - SPECIAL_STACK(ch): long[SPECIAL_STACKLEN] integer operand stack (in poofIn).
// - PROG_POINT(ch) / PROG_NUMBER(ch): current instruction offset and program ID at tactics depth.
// - SPECIAL_STACKPOINT(ch): current stack depth (in invis_level).
// - SPECIAL_PROGRAM(ch): compiled bytecode string for the active program.
#define SPECIAL_STACK(ch) ((long*)((ch)->specials.poofIn))
#define PROG_POINT(ch) (ch)->specials.union2.prog_point[(ch)->specials.tactics]
#define PROG_NUMBER(ch) (ch)->specials.union1.prog_number[(ch)->specials.tactics]
#define SPECIAL_STACKPOINT(ch) ((ch)->specials.invis_level)
#define SPECIAL_PROGRAM(ch) (mobile_program[PROG_NUMBER(ch)])

// Legacy typed pointer union for list entries (superseded by target_data in special_list).
union list_field {
    struct char_data* chr;
    struct obj_data* obj;
    struct room_data* room;
    txt_block* text;
    void* other;
    void operator=(list_field x) { other = x.other; }
};

// Fixed-capacity intrusive singly linked list of target_data entries held in ch->specials.poofOut.
struct special_list {
    signed char head; // Slot index of the list head, or -1 if empty.
    //  char               type[SPECIAL_STACKLEN];
    //  union list_field   field[SPECIAL_STACKLEN];
    //  long               refs[SPECIAL_STACKLEN]; // safety numbers for chars
    //                                             // in the list.
    signed char next[SPECIAL_STACKLEN]; // Next slot index per entry, or -1 at tail/unused.
    // Target payload per slot (type == SPECIAL_VOID when free).
    struct target_data field[SPECIAL_STACKLEN];
};

// Accessors for a mobile's special_list and its current head entry.
#define SPECIAL_LIST_AREA(ch) \
    ((struct special_list*)((ch)->specials.poofOut))

#define SPECIAL_LIST_HEAD(ch) \
    (SPECIAL_LIST_AREA(ch)->head)

#define SPECIAL_LIST(ch) \
    (SPECIAL_LIST_AREA(ch)->field[SPECIAL_LIST_HEAD(ch)])

#define SPECIAL_LIST_NEXT(ch) \
    (SPECIAL_LIST_AREA(ch)->next[SPECIAL_LIST_HEAD(ch)])

#define SPECIAL_LIST_TYPE(ch) \
    (SPECIAL_LIST_AREA(ch)->field[SPECIAL_LIST_HEAD(ch)].type)

#define SPECIAL_LIST_REFS(ch) \
    (SPECIAL_LIST_AREA(ch)->field[SPECIAL_LIST_HEAD(ch)].ch_num)

// Special procedure executing a mobile's compiled mudlle program when callflag matches CALL_MASK
// (or on SPECIAL_DELAY). Returns TRUE to intercept the triggering command, FALSE otherwise.
SPECIAL(intelligent);

/* Turns <host>'s value stack <turns> times with <turn_once> (UP_STACK or DOWN_STACK). Each turn
 * moves the stack's values round by one place, so a count past the stack's depth is taken modulo
 * it: the order comes out as the full count gives, in at most depth - 1 turns. */
void turn_stack(const char_data* host, int turns, void (*turn_once)(const char_data*));
/* Turns <host>'s target list <turns> times with <turn_once> (UP_LIST or DOWN_LIST), as that many
 * calls of it would, in at most length - 1 turns. */
void turn_list(char_data* host, int turns, void (*turn_once)(char_data*));

#endif /* MUDLLE_H */
