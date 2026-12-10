# Historical comments from `src/act_obj1.cpp`

Verbatim pre-2026 developer comments archived from `src/act_obj1.cpp` to keep the source
readable without losing RotS design and engineering history. These notes are historical
snapshots and are not authoritative for current behavior.

## get-from-container-corpse-looting

- **Source:** `src/act_obj1.cpp` (`get_from_container`, lines `296-301` at `80b7f569`)
- **Provenance:** `Noobinabox, noobinabox` (`2019-2023`)

```text
        /*
         * This if prevents people from spam
         * looting corpses while still allowing
         * for characters to use the get all corpse
         * command while looting their own corpse.
         */
```
