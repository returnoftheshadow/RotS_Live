# Historical comments from `src/act_othe.cpp`

Verbatim pre-2026 developer comments archived from `src/act_othe.cpp` to keep the source
readable without losing RotS design and engineering history. These notes are historical
snapshots and are not authoritative for current behavior.

## do-set-option-list-hack

- **Source:** `src/act_othe.cpp` (`do_set`, lines `1602-1607` at `80b7f569`)
- **Provenance:** `Noobinabox` (`2018-2023`)

```text
        /*
         * Such. a. fucking. hack.  This doesn't even really work: slowns
         * is implementor-only, as may be the case for other future
         * options.  We really need a generic type of list that can deal
         * with permissions based on level.
         */
```

## do-apply-design-intent

- **Source:** `src/act_othe.cpp` (`do_apply`, lines `2080-2088` at `80b7f569`)
- **Provenance:** `Noobinabox` (`2018-2023`)

```text
/*=================================================================================
   do_apply:
   This will apply a poison to a weapon or apply an antidote to a player if they
   are poisoned. The characters ranger level and gather skill determines how
   successful they are with apply the poison to the weapon, but there is no
   restriction on the antidote.
   ------------------------------Change Log---------------------------------------
   slyon: June 4, 2018 - Created ACMD
==================================================================================*/
```
