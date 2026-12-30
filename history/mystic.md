# Historical comments from `src/mystic.cpp`

Verbatim pre-2026 developer comments archived from `src/mystic.cpp` to keep the source
readable without losing RotS design and engineering history. These notes are historical
snapshots and are not authoritative for current behavior.

## mystic-file-origin

- **Source:** `src/mystic.cpp` (`file header`, lines `11-17` at `80b7f569`)
- **Provenance:** `Noobinabox, noobinabox` (`2019-2023`)

```text
/*
 * Mystic.cc is part of a code clean up project
 * Mystic.cc is derived from circlemuds magic.cc
 * The change over was made in an effort to better organise
 * the code base by the rots-devel team (go us)
 * Change made by Khronos 28/03/05
 */
```

## mystic-spell-categories

- **Source:** `src/mystic.cpp` (`Perception and mental spells`, lines `102-118` at `80b7f569`)
- **Provenance:** `Noobinabox, noobinabox` (`2019-2023`)

```text
/*
 * Mystic spells are order by category and level
 * The spells are split into 4 Categories
 *  - Perception and Mental Skills
 *  - Self_Affection Spells
 *  - Regeneration Spells
 *  - Offensive (for lack of a better word) skills
 *  - Everything Else
 */

/* Perception and Mental skills ordered by level
 * - Curse
 * - Revive
 * - Mind Block
 * - Insight
 * - Pragmatism
 */
```

## misc-mystic-spells

- **Source:** `src/mystic.cpp` (`spell_attune / misc spells`, lines `1384-1394` at `80b7f569`)
- **Provenance:** `Noobinabox, noobinabox` (`2019-2023`)

```text
/*
 * Misc Mystic Spells listed below
 *  - Attune
 *  - Sanctuary
 *  - Enchant Weapon
 *  - Death Ward
 *  - Confuse
 *  - Guardian
 *  - Shift -should we remove this spell completely?
 *  - Protection
 */
```
