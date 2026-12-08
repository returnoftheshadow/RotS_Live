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

// Sends ch's MSDP client what ch can see of its current room (only changed values are flushed):
// - Visible room: VNUM, NAME, TERRAIN, and visible exits (with destination vnums where visible).
// - Unseen room: visible exits only, empty ROOM_NAME, and ROOM_VNUM = MSDP_UNSEEN_ROOM_VNUM.
// - No-op for NPCs, missing descriptor/protocol, or an out-of-range in_room.
// - While PLR_WRITING, sends nothing and marks the room held for msdp_room_refresh().
void msdp_room_update(const char_data* ch);

// Periodic MSDP room refresh for a protocol-capable connection playing ch in a valid room:
// - No-op while PLR_WRITING, keeping the client's previous room state.
// - Re-sends the room (as in msdp_room_update()) if room/exit visibility changed since the last
//   send or a room was held during note writing.
// - Otherwise (or before any room has been sent), re-stores ROOM_NAME and ROOM_VNUM without
//   allocating or sending while they remain unchanged.
void msdp_room_refresh(const descriptor_data* desc, const char_data& ch);

#endif /* ACT_MOVE_H */
