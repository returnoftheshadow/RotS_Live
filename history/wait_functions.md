# Historical comments from `src/wait_functions.cpp`

Verbatim pre-2026 developer comments archived from `src/wait_functions.cpp` to keep the source
readable without losing RotS design and engineering history. These notes are historical
snapshots and are not authoritative for current behavior.

## intrusive-wait-list-replacement-note

- **Source:** `src/wait_functions.cpp` (`CODE_SAVER::add_char_to_waitlist`, lines `69-73` at `80b7f569`)
- **Provenance:** `noobinabox` (`2019`)

```text
        // If there is no waiting list, the character is moved into the waiting list.
        // If there is a waiting list, ensure that the character is at the end of it.

        // All of this list wait stuff held in the character->.. ugh.
        // This will be replaced by an appropriate data structure.
```
