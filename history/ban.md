# Historical comments from `src/ban.cpp`

Verbatim pre-2026 developer comments archived from `src/ban.cpp` to keep the source
readable without losing RotS design and engineering history. These notes are historical
snapshots and are not authoritative for current behavior.

## read-invalid-list-null-termination

- **Source:** `src/ban.cpp` (`read_invalid_list`, lines `377-382` at `80b7f569`)
- **Provenance:** `Noobinabox, noobinabox` (`2019-2023`)

```text
        /*
         * When fscanf fails during conversion, the contents
         * of invalid_list[i] will be undefined.  So, we make
         * the string NULL terminated so that later uses of
         * the string won't crash and burn.
         */
```
