# Historical comments from `src/script.cpp`

Verbatim pre-2026 developer comments archived from `src/script.cpp` to keep the source
readable without losing RotS design and engineering history. These notes are historical
snapshots and are not authoritative for current behavior.

## script-file-header-notes

- **Source:** `src/script.cpp` (file header, lines `1-17` at `80b7f569`)
- **Provenance:** `Noobinabox, noobinabox` (`2019-2023`)

```text
/**********************************************************
 * File: script.cc                                         *
 *                                                         *
 *                 Return of the Shadow                    *
 *                   script functions                      *
 *                                                         *
 *                       script.cc                         *
 *                                                         *
 * NB                                                      *
 * scripts return 1 if program should continue as normal,  *
 * and 0 if not (eg on_die 0 == do not kill char)          *
 *                                                         *
 * Characters who are on the waiting list cannot run       *
 *   scripts                                               *
 **********************************************************/

// returns 1 if program should continue as normal, 0 if not (eg on_die 0 == do not kill char)
```
