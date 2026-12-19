# Historical comments from `src/spells.h`

Verbatim pre-2026 developer comments archived from `src/spells.h` to keep the source
readable without losing RotS design and engineering history. These notes are historical
snapshots and are not authoritative for current behavior.

## weapon-type-range-invariant

- **Source:** `src/spells.h` (`TYPE_HIT..TYPE_CRUSH`, lines `221-227` at `80b7f569`)
- **Provenance:** `Noobinabox` (`2018`)

```text
/*
 * TYPE_HIT and TYPE_CRUSH must be the first and last weapon
 * types, else fight.cc's IS_PHYSICAL macro must be changed to
 * reflect this.  Note that IS_PHYSICAL is not ubiquitously
 * used throughout the code, so changing it will not be suffi-
 * cient to ensure that the rest of the code works properly.
 */
```

## skill-data-target-bits

- **Source:** `src/spells.h` (`struct skill_data`, lines `346-361` at `80b7f569`)
- **Provenance:** `Noobinabox` (`2018`)

```text
/*
 * For the 'target' member, possible targets are:
 *   bit 0: IGNORE TARGET
 *   bit 1: PC/NPC in room
 *   bit 2: PC/NPC in world
 *   bit 3: Object held
 *   bit 4: Object in inventory
 *   bit 5: Object in room
 *   bit 6: Object in world
 *   bit 7: If fighting, and no argument, select tar_char as self
 *   bit 8: If fighting, and no argument, select tar_char as victim (fighting)
 *   bit 9: If no argument, select self, if argument check that it IS self.
 *
 * NOTE: Many more target types exist.  See the skill array in
 * consts.cc for some commentary.
 */
```
