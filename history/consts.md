# Historical comments from `src/consts.cpp`

Verbatim pre-2026 developer comments archived from `src/consts.cpp` to keep the source
readable without losing RotS design and engineering history. These notes are historical
snapshots and are not authoritative for current behavior.

## skills-table-format-and-target-flags

- **Source:** `src/consts.cpp` (`skills` table, lines `369-395` at `80b7f569`)
- **Provenance:** `Noobinabox` (`2017`)

```text
/*
 * The format used below is:
 * name, type, level, func_pointer,
 * min_pos, min_mana, time (beats), targets, learn_diff, \
 *   learn_type, is_fast, skill_spec
 *
 * Flags for valid targets are:
 * It will default to the last target in 1st line (I don't know what
 * this means, yet).
 *
 *     1   Ignore
 *     2   Anyone in the room
 *     4   Anyone in the world
 *     8   Self (default)
 *    16   Victim (fight, default)
 *    32   Only self
 *    64   Never self
 *   128   Object in inventory
 *   256   Object in room
 *   512   Object in world
 *  1024   Object in equipment
 *  2048   No target is OK
 *  4096   Direction is the target (?)
 *  8192   Also a direction, apparently (hence the question mark above)
 * 16384   A single word of text is the target
 * 32768   The full command line is the target
 */
```
