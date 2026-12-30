# Historical comments from `src/act_move.cpp`

Verbatim pre-2026 developer comments archived from `src/act_move.cpp` to keep the source
readable without losing RotS design and engineering history. These notes are historical
snapshots and are not authoritative for current behavior.

## check-simple-move-return-codes

- **Source:** `src/act_move.cpp` (`check_simple_move`, lines 146-165 at `80b7f569`)
- **Provenance:** `Noobinabox, drelidan7` (`2024-2026`)

```text
/* Assumes,
     1. That there is no master and no followers.
     2. That the direction exists.

     Returns :

     0 : success
     1 : intercepted by specials, or something like that; also when a special
         procedure or an ON_BEFORE_ENTER script removed ch, which the caller must
         then not touch
     2 : need a boat
     3 : not enough move points
     4 : mount exhausted // obsolete
     5 : mount would not move // obsolete
     6 : has no control over mount
     7 : riders can't go indoors
     8 : race guard mob is in the room

     Also returns movement cost in mv_cost
  */
```
