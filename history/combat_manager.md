# Historical comments from `src/combat_manager.cpp`

Verbatim pre-2026 developer comments archived from `src/combat_manager.cpp` to keep the source
readable without losing RotS design and engineering history. These notes are historical
snapshots and are not authoritative for current behavior.

## check-grip-one-handed-weapon-rule

- **Source:** `src/combat_manager.cpp` (`combat_manager::check_grip`, lines 297-304 at `80b7f569`)
- **Provenance:** `noobinabox` (`2019`)

```text
//============================================================================
// Basically, if a character is wielding a one-handed weapon
// with both hands, we cause them to lose energy, and thus slow
// them down.
//
// NOTE: A weapon is considered one handed if it has a bulk of
// 4 or less.
//============================================================================
```

## smiting-armor-damage-rationale

- **Source:** `src/combat_manager.cpp` (`combat_manager::apply_armor_reduction`, lines 490-507 at `80b7f569`)
- **Provenance:** `Noobinabox, noobinabox` (`2019-2023`)

```text
        /*
         * Smiting weapons can sometimes crush an opponent's bones
         * under the armor; wearing armor will actually INCREASE
         * the amount of damage taken, since the bodypart cannot
         * recoil under the disfigured metal.  Additionally, one's
         * head can hit the armor from the inside and add extra
         * damage.
         *
         * Based on a real life program on the discovery channel.
         *
         * Alright, now smiting only works on rigid metal armor,
         * not chain or leather.  Unfortunately, it won't work on
         * armor made of mithril, even if the description says the
         * armor is made of mithril plats.  Perhaps mithril should
         * never appear in plates? Or perhaps we should have some
         * other flag to define rigidity? Or perhaps smiting should
         * not exist? :)
         */
```
