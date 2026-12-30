# Historical comments from `src/graph.cpp`

Verbatim pre-2026 developer comments archived from `src/graph.cpp` to keep the source
readable without losing RotS design and engineering history. These notes are historical
snapshots and are not authoritative for current behavior.

## track-through-doors-toggle

- **Source:** `src/graph.cpp` (`TRACK_THROUGH_DOORS`, lines `13-18` at `80b7f569`)
- **Provenance:** `Noobinabox, noobinabox` (`2019-2023`)

```text
/*
 * You can define or not define TRACK_THOUGH_DOORS, above, depending on
 * whether or not you want track to find paths which lead through closed
 * or hidden doors.
 */
```

## do-wiztrack-track-is-skill

- **Source:** `src/graph.cpp` (`do_wiztrack`, lines `189-193` at `80b7f569`)
- **Provenance:** `Noobinabox, noobinabox` (`2019-2023`)

```text
        /*
         * if you want to make this into a skill instead of a command,
         * the next few lines make it give you a random direction if you
         * fail the random skill roll.
         */
```
