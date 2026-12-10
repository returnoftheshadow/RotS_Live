# Historical comments from `src/object_utils.cpp`

Verbatim pre-2026 developer comments archived from `src/object_utils.cpp` to keep the source
readable without losing RotS design and engineering history. These notes are historical
snapshots and are not authoritative for current behavior.

## apply-owner-to-object-level-maluses

- **Source:** `src/object_utils.cpp` (`apply_owner_to_object_level`, lines `60-70` at `80b7f569`)
- **Provenance:** `Noobinabox, noobinabox` (`2019-2023`)

```text
        /*
         * If the weapon is owned by someone (i.e., we aren't just statting
         * an object), then that person will affect how well the weapon
         * works.  Currently, there are two maluses:
         *   (1) If the wielder's level is a good deal lower than the
         *       object's level, then the level of the object is lowered
         *       to be closer to the wielder's; thus reducing damage.
         *   (2) If the wielder has low weapon skill for the object, then
         *       we reduce the damage.
         */
```

## get-weight-bulk-factor-rationale

- **Source:** `src/object_utils.cpp` (`get_weight_bulk_factor`, lines `155-162` at `80b7f569`)
- **Provenance:** `Noobinabox, noobinabox` (`2019-2023`)

```text
        /*
         * A lot of these numbers seem arbitrary, but I am not going to adjust them.
         * The purpose of this exercise isn't to change how much damage characters do,
         * it's to understand the code and make it easier to read.
         */

        /* all equal damage in 2-hands, with 20 str 20 dex. 100% attack */
```
