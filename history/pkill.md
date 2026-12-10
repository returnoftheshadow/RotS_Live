# Historical comments from `src/pkill.h` and `src/pkill.cpp`

Verbatim pre-2026 developer comments archived from `src/pkill.h` and `src/pkill.cpp` to keep the source
readable without losing RotS design and engineering history. These notes are historical
snapshots and are not authoritative for current behavior.

## pkill-struct-binary-layout

- **Source:** `src/pkill.h` (`PKILL`, lines 4-11 at `80b7f569`)
- **Provenance:** `noobinabox` (`2019`)

```text
/*
 * XXX: kill_time should be time_t, killer and victim should be
 * longs.  These cannot be changed without updating the binary
 * pkill file, but this SHOULD be done.
 *
 * These values are stored in the file as idnums, but are
 * converted to player table indexes when the file is read.
 */
```

## pkill-tab-local-variables

- **Source:** `src/pkill.cpp` (`pkill_tab`, lines 30-35 at `80b7f569`)
- **Provenance:** `Noobinabox, noobinabox` (`2019-2023`)

```text
/* Local variables.  Do not ever use these externally.
 * If you think you need access to these variables externally,
 * then you may need to write a new entrypoint to the PKILL API.
 * However, do not, under any circumstances, reference these
 * variables externally.
 */
```

## pkill-side-design-note

- **Source:** `src/pkill.cpp` (`__pkill_side`, lines 83-89 at `80b7f569`)
- **Provenance:** `Noobinabox, noobinabox` (`2019-2023`)

```text
/*
 * Return > 0 if 'race' is a good race; otherwise return -1.
 * This should not have to be implemented here--there should
 * be a globally useful function that can take race as an
 * integer and return the side without requiring a full char
 * data structure.
 */
```

## pkill-update-rank-algorithm

- **Source:** `src/pkill.cpp` (`pkill_update_rank`, lines 304-318 at `80b7f569`)
- **Provenance:** `Noobinabox, noobinabox` (`2019-2023`)

```text
/*
 * Update the rank arrays for each of the RANKING structures.
 * The only argument is the index of the character in the
 * player table.  The idea of the algorithm is:
 *   (1) Identify the character: make sure the index to the
 *       player table is valid and find the player's rank in
 *       the RANKING structures.
 *   (2) Delete the player from the rank structures.
 *   (3) Update the player's warpoint totals.
 *   (4) Re-insert the player into the RANKING structures.
 *       (a) Note that if the player has non-positive fame
 *           after we update his warpoints, then we do not
 *           re-insert him into the RANKINGs.  We only rank
 *           people with fame > 0.
 */
```

## pkill-update-file-idnum-storage

- **Source:** `src/pkill.cpp` (`pkill_update_file`, lines 495-502 at `80b7f569`)
- **Provenance:** `Noobinabox, noobinabox` (`2019-2023`)

```text
            /*
             * The pkill file stores killer and victim IDs, not
             * player table indexes (which would be useless to
             * store).  If we ever move from a binary pkill file
             * to a text pkill file, we should store idnums and
             * player table indexes in the PKILL struct so that
             * we don't have to reference the player_table here.
             */
```

## pkill-get-leader-by-rank

- **Source:** `src/pkill.cpp` (`pkill_get_leader_by_rank`, lines 814-830 at `80b7f569`)
- **Provenance:** `Noobinabox, noobinabox` (`2019-2023`)

```text
/*
 * Get the fame leader of the specified rank.  Rank values
 * are integers in [0, ...].  Hence the highest rank is
 * rank 0, the second highest is 1, etc.  A non-NULL LEADER
 * structure is ALWAYS returned, even if no leader with the
 * requested rank is found.  In this case, a dummy leader is
 * returned.
 *
 * Also note that the leader is pulled from the side of the
 * given reference race.  If a good race is used, a good
 * leader will be returned; otherwise an evil leader will be
 * chosen.
 *
 * A NULL rank_tab happens whenever there are no leaders;
 * i.e., when there have been no pkills or there is no
 * fame.
 */
```
