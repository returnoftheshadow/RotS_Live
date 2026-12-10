# Historical comments from `src/utility.cpp`

Verbatim pre-2026 developer comments archived from `src/utility.cpp` to keep the source
readable without losing RotS design and engineering history. These notes are historical
snapshots and are not authoritative for current behavior.

## universal-list-documentation

- **Source:** `src/utility.cpp` (file header, lines 11-21 at `80b7f569`)
- **Provenance:** `Noobinabox, noobinabox` (`2019-2023`)

```text
/**************************************************************************
 * ROTS Documentation                                                      *
 *                                                                         *
 *                                                                         *
 * Universal list                                                          *
 *   A simple linked list structure which can hold pointers to char_data   *
 *   room_data or obj_data.  The number of universal_list structures are   *
 *   counted with universal_list_counter, and the number actively used in  *
 *   lists is held in used_in_universal_list.  Pool_to_list will add a new *
 *   or existing but unused universal_list structure into a linked list.   *
 **************************************************************************/
```

## retire-character-notes

- **Source:** `src/utility.cpp` (`retire`, lines 70-75 at `80b7f569`)
- **Provenance:** `noobinabox` (`2019`)

```text
/*
 * Adds data to the char_data structure specifying that
 * `ch' has been retired (the PLR_RETIRED bit), sets the
 * time at which `ch' retired (specials1.retiredon), and
 * appends a retirement exploit to `ch's exploits.
 */
```
