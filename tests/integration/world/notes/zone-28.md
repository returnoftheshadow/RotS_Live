# Zone 28: Harness crossroads

The zone for the `core_play` group: a crossroads to walk out of in every direction, and a
gatehouse whose ways out are all shut. Files: `wld/28.wld`, `zon/28.zon`. Map square (24, 18);
vnums 2800 to 2899 (top 2899); no mobs, objects or resets, so the scenarios rest on rooms alone.

`python -m rots_harness.world_catalogue --zone 28` (from `tests/integration`) lists the rooms.

## Rooms

Every room is sector 0 (`SECT_INSIDE`), level 0, and has the `INDOORS` flag, so no weather or
daybreak message (`send_to_outdoor`, `send_to_sector`, `comm.cpp`) comes between a command and its
reply.

| Vnum | Name | Notes |
| --- | --- | --- |
| 2800 | Quiet Crossroads | an open exit in each of the six directions, to 2801 (north) to 2806 (down) |
| 2801 to 2806 | North Lane, East Lane, South Lane, West Lane, Lookout Platform, Root Cellar | one open exit each, back to 2800 |
| 2810 | Shut Gatehouse | the two shut doors below, and no other exit |
| 2811 | Gatehouse Store | behind both doors; no scenario opens them, so nobody walks in |

2810's doors, all closed and unlocked:

| Direction | Keywords | Flags | Notes |
| --- | --- | --- | --- |
| north | `gate oak` | 3 (door, closed) | the refusal names it by its first keyword |
| south | `panel` | 515 (door, closed, hidden) | refused as if there were no exit |
