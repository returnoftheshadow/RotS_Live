# Zone 91: Harness corner zone

A zone for summon's zone-distance scenarios: its map square (20, 20) is twenty squares from zone
90's (20, 0), the same distance as zone 11's (0, 0) from zone 90 in another direction. The world
map has no square below 0 (`symbol_to_map`, `db.cpp`), so the second direction is along y rather
than west of the arena. Files: `wld/91.wld`, `zon/91.zon`. Vnums 9100 to 9199 (top 9199); no
resets.

`python -m rots_harness.world_catalogue --zone 91` (from `tests/integration`) lists it.

## Rooms

| Vnum | Name | Constant | Notes |
| --- | --- | --- | --- |
| 9101 | Corner Cell | `ROOM_CORNER_CELL` in `test_summon.py` | the only room of zone 91; sector 0, no flags, no exits |
