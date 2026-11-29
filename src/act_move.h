/* act_move.h */

#ifndef ACT_MOVE_H
#define ACT_MOVE_H

struct char_data;
struct descriptor_data;

/* Leaves in <room> the stay-zone items <ch> wears or carries, as <ch> moves to another zone.
 * Returns false when taking a worn one off (unequip_char) killed or removed ch: the item then
 * lies in room, and the move must not go on. ch may then be freed, so it must not be touched
 * again. */
bool prohibit_item_stay_zone_move(char_data* ch, int room);

// The ROOM_VNUM MSDP sends while a player cannot see the room it stands in.
constexpr int MSDP_UNSEEN_ROOM_VNUM = -1;

// Sends ch's MSDP client what ch can see of the room it stands in: its name, number and terrain,
// and the exits the protocols show ch, each with the room it leads to where ch can tell that
// room. In a room ch cannot see, the exits come alone, ROOM_NAME is empty and ROOM_VNUM is
// MSDP_UNSEEN_ROOM_VNUM. Does nothing for an NPC, a character without a protocol-capable
// connection, or a room outside the world. Only values that changed are sent.
void msdp_room_update(const char_data* ch);

// For the periodic MSDP update of desc, the protocol-capable connection playing ch, a player
// standing in a room of the world: when whether ch can see its room differs from the room last
// sent on desc, sends the room again as msdp_room_update() does; otherwise stores its ROOM_NAME
// and ROOM_VNUM again, which sends nothing while they are unchanged.
void msdp_room_refresh(const descriptor_data* desc, const char_data& ch);

#endif /* ACT_MOVE_H */
