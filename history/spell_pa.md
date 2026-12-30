# Historical comments from `src/spell_pa.cpp`

Verbatim pre-2026 developer comments archived from `src/spell_pa.cpp` to keep the source
readable without losing RotS design and engineering history. These notes are historical
snapshots and are not authoritative for current behavior.

## saves-spell-balance-and-logging

- **Source:** `src/spell_pa.cpp` (`saves_spell`, lines `157-184` at `80b7f569`)
- **Provenance:** `Noobinabox` (`2018-2026`)

```text
/*
 * Saving a mage spell depends on many things (and mystic spells
 * should one day be changed so that they too depend on many
 * things).  First and foremost are the mage level of the caster,
 * passed to saves_spell as `level', and the amount of spell save
 * (`saving_throw' in char_special2_data) of the victim.  To make
 * mid-leveled mages less effective as offensive characters, we
 * apply a bonus of the minimum of: the level of `ch' and 30.  The
 * `bonus' argument is a bonus given to the VICTIM of the spell,
 * and is measured in raw spellsave points.  We then award a point
 * of spellsave for every 5 intelligence of the victim, and use a
 * little random generation to award a point of spellsave for
 * characters with intelligence not divisible by 5.  Finally, we
 * give a racial spellsave bonus to hobbits.
 *
 * Notes:
 * - The randomness of saving a spell ranges between 1 and 20, so
 *   1 point of spellsave is a 5% chance to save a spell.  Magical
 *   equipment should limit themselves to a general +1 (should they
 *   be considered magically resistant); +2 should be the upper
 *   limit for balanced magical save equipment, as +10% chance to
 *   save is quite a large advantage for one piece of equipment.
 * - There is still a bit of a problem when logging for spells like
 *   spear of darkness, which cannot be saved against.  The best
 *   solution to this is to probably make a spllog_* clobbering
 *   function (or macro, more likely) that is called by any spell
 *   that wishes to bypass saving a spell.
 */
```

## get-saving-throw-dc-specialization-note

- **Source:** `src/spell_pa.cpp` (`get_saving_throw_dc`, lines `235-239` at `80b7f569`)
- **Provenance:** `Noobinabox` (`2018`)

```text
//============================================================================
// Calculates the saving throw DC of a caster.
//   Spell_id is not currently used, but may be used in the future to make
//   it harder to save against spells from specialized mages.
//============================================================================
```

## shadow-form-spell-check-notes

- **Source:** `src/spell_pa.cpp` (`can_cast_spell`, lines `529-533` at `80b7f569`)
- **Provenance:** `Noobinabox` (`2018-2023`)

```text
    /* Here checking that the character is allowed to cast the spell if they are
                in shadow form.  Probably a better way of doing this, but I can't think
                of it at the moment :) */

    // These checks spells seem like they are very particular.  Going into and out of shadow form?
```

## do-cast-mob-interrupt-handling-idea

- **Source:** `src/spell_pa.cpp` (`do_cast`, lines `608-612` at `80b7f569`)
- **Provenance:** `Noobinabox` (`2025`)

```text
    // could add handling here for base interrupt=3 stop casting mob handling,
    //    but should block mainly damage spells in combat (could consider letting powers try?)
    //    also if so, ignore this basic handling for: ch->specials.store_prog_number==31
    //      OR BETTER YET: ch->interrupt_handling=1 SET BY a prog that wants to handle itself

```

## do-prepare-removed-checks-history

- **Source:** `src/spell_pa.cpp` (`do_prepare`, lines `1070-1084` at `80b7f569`)
- **Provenance:** `Noobinabox` (`2018-2023`)

```text
/*
 * Prepare used to fail unconditionally if the caster (ch)
 * was confused.  This code has been commented out for a long
 * time, and I just removed it.  It, however, might not be
 * that awful of an idea.  Another bit of commented-out code
 * that I removed caused prepare to fail should the caster
 * not have enough mana (or a cleric not have enough spirit)
 * to cast the spell at prepare time.
 *
 * Subcommmands:
 *   0 - Initial call to prepare, cause delay and store in a
 *       temporary structure what is being prepared.
 *   1 - After the prepare delay, causes the prepared spell to
 *       be stored.
 */
```
