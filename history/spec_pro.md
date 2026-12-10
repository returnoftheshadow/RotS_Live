# Historical comments from `src/spec_pro.cpp`

Verbatim pre-2026 developer comments archived from `src/spec_pro.cpp` to keep the source
readable without losing RotS design and engineering history. These notes are historical
snapshots and are not authoritative for current behavior.

## recalc-skills-guild-notes

- **Source:** `src/spec_pro.cpp` (`recalc_skills`, lines `126-131` at `80b7f569`)
- **Provenance:** `Noobinabox, noobinabox` (`2019-2023`)

```text
/*
 * Procedures for skills, guilds
 * difficulty: pracs for perfection * 10.
 * pracs_used: pracs used * 100000 with adjustments
 */
```

## gatekeeper-no-knock

- **Source:** `src/spec_pro.cpp` (`gatekeeper_no_knock`, lines `1045-1054` at `80b7f569`)
- **Provenance:** `noobinabox` (`2019`)

```text
/*
 * Gatekeeper_no_knock is a basic copy of gatekeeper that
 * doesn't react to people. This proc can and should be re-
 * written at a later date.
 *
 * Does not react to subcommands; simply keeps a gate either:
 *   - open, if it's daytime,
 *   - closed, if it's night time.
 *
 */
```

## gatekeeper2-paranoid-gatekeeper

- **Source:** `src/spec_pro.cpp` (`gatekeeper2`, lines `1092-1122` at `80b7f569`)
- **Provenance:** `noobinabox` (`2019`)

```text
/*
 * The "paranoid" gatekeeper: he doesn't leave the gates open
 * during the day.  Rather, they're always closed.
 *
 * We react to these callflags for these reasons:
 *   - NONE: do not ask me why, but the people who coded knock
 *     decided that it should generate a SPECIAL_NONE; not a
 *     SPECIAL_COMMAND.  This seems like a bad idea to me--we
 *     should probably change it some day.
 *   - SELF: for the paranoid gatekeeper, the self callflag
 *     is only useful to cause the gatekeeper to close and
 *     lock a gate that has been left open.
 *   - COMMAND: this is the most obviously required callflag.
 *     The command callflag is sent when characters perform a
 *     command, and thus facilitate saying "open" and knocking.
 *   - DELAY: We use delays throughout the gatekeeper specproc
 *     to cause both opening and closing of doors to happen
 *     after small delays from when an open/knock command is
 *     issued.
 *
 * Looks like the only difference between this gatekeeper
 * and the other is that this one doesn't open its doors
 * at sunrise and close them at sunset.  Why the _hell_ do
 * we have completely different functions for this minor
 * alteration in functionality?
 *
 * Subcommands:
 *  - 0: On start
 *  - 1: Going to open the door
 *  - 2: Going to close the door
 */
```

## temporary-mob-spell-list-table

- **Source:** `src/spec_pro.cpp` (`spell_list`, lines `1544-1549` at `80b7f569`)
- **Provenance:** `noobinabox` (`2019`)

```text
/*
 * This is a temporary array housing an index of spell lists
 * I am currently working on making each mob hold an individual
 * and unique set of spells for each mob, so once that
 * gets imped i'll remove all stuff relating to these.
 */
```

## mystic-spell-selection-temporary-random

- **Source:** `src/spec_pro.cpp` (`choose_mystic_spell`, lines `1604-1610` at `80b7f569`)
- **Provenance:** `Noobinabox, noobinabox` (`2019-2023`)

```text
    /*
     * If the mob is engaged its going to cast
     * its mystic spells from the list.
     * I'm using a random number one to ten here on a
     * temporary basis until i've written the code
     * that allows for individual mob spell lists.
     */
```

## mob-ranger-kick-removal

- **Source:** `src/spec_pro.cpp` (`mob_ranger`, lines `2151-2157` at `80b7f569`)
- **Provenance:** `Noobinabox, noobinabox` (`2019-2023`)

```text
    /*
     * Ranger mobs were coded to kick, but coded incorrectly
     * I removed the kick as it wasn't a random Kick, rather
     * the mob kept constantly kicking while engaged in
     * Combat
     */
```
