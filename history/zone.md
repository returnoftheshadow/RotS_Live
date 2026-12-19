# Historical comments from `src/zone.cpp`

Verbatim pre-2026 developer comments archived from `src/zone.cpp` to keep the source
readable without losing RotS design and engineering history. These notes are historical
snapshots and are not authoritative for current behavior.

## reset-q-element-generic-queue

- **Source:** `src/zone.cpp` (`struct reset_q_element`, lines `21-28` at `80b7f569`)
- **Provenance:** `noobinabox` (`2019`)

```text
/*
 * XXX: These structures have been moved here from zone.h since
 * they aren't part of the exported zone handling API.  I'd
 * rather see these structures disappear completely and be re-
 * placed by a -single- generic queue implementation.
 */

/* for queueing zones for update */
```

## load-zones-s-command-terminator

- **Source:** `src/zone.cpp` (`load_zones`, lines `91-99` at `80b7f569`)
- **Provenance:** `Noobinabox` (`2023`)

```text
        /*
         * Marks the end of the zone command list
         * XXX: Question: if we originally allocated a command structure
         * even for 'S' commands (which are unused), then does other code
         * depend on finding 'S' commands to terminate the list?  We could
         * use the cmd_no data we have here to set a number in the zone
         * structure to tell us how many commands there are, so we don't
         * NEED the terminating 'S' command.
         */
```

## load-zones-comment-discard

- **Source:** `src/zone.cpp` (`load_zones`, lines `155-168` at `80b7f569`)
- **Provenance:** `Noobinabox, ahumbert, noobinabox` (`2019-2026`)

```text
        /*
         * Read in the comment.
         * XXX: The comment is only saved to the zone structure in
         * shapezon.cc.  This *is* somewhat efficient, since we don't
         * need zone comments unless someone's actually looking at
         * them . . but that won't be very general.  We should save
         * the comment here.
         */
        /*
         * Read the rest of the line, however long the comment is.  Reading
         * only one buffer's worth left a long comment's tail unread, and the
         * next pass took that tail as a command: a phantom row, or, when the
         * tail was just the line end, the next real command swallowed whole.
         */
```

## zone-update-pulse-timer-constant

- **Source:** `src/zone.cpp` (`zone_update`, lines `489-496` at `80b7f569`)
- **Provenance:** `Noobinabox, noobinabox` (`2019-2023`)

```text
    /*
     * The 4 constant comes from 4 passes per second.  This apparently
     * means that one minute has passed and is not accurate unless
     * PULSE_ZONE is a multiple of 4 or a factor of 60.
     *
     * I don't think this applies anymore, since comm.cc uses pulses
     * to determine whether or not zone_update should even be called.
     */
```

## zone-update-dequeue-for-loop

- **Source:** `src/zone.cpp` (`zone_update`, lines `545-550` at `80b7f569`)
- **Provenance:** `Noobinabox, noobinabox` (`2019-2023`)

```text
    /*
     * Dequeue a single zone (if possible) and reset.
     *
     * XXX: What the hell is the point of this for loop if there's
     * an unconditional break in its body?
     */
```

## get-from-reset-q-pool-modularity

- **Source:** `src/zone.cpp` (`get_from_reset_q_pool`, lines `1157-1165` at `80b7f569`)
- **Provenance:** `noobinabox` (`2019`)

```text
/*
 * Return the head of the current pool if it exists.
 * Otherwise create a new element and return it.
 *
 * XXX: The modularity is cute, but do we really need it?
 * This file is the only place in the entire codebase that
 * makes use of any of these reset_q_pool functions, and
 * usually they're only called at one place.
 */
```

## is-empty-naming-note

- **Source:** `src/zone.cpp` (`is_empty`, lines `1189-1196` at `80b7f569`)
- **Provenance:** `noobinabox` (`2019`)

```text
/*
 * For use in reset_zone; return TRUE if zone 'nr' is free
 * of players.
 *
 * XXX: This is a terrible name.  How would anyone casually
 * reading the code know that "is_empty" has anything to do
 * with a zone and the players in it?
 */
```
