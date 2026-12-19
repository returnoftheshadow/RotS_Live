# Historical comments from `src/mage.cpp`

Verbatim pre-2026 developer comments archived from `src/mage.cpp` to keep the source
readable without losing RotS design and engineering history. These notes are historical
snapshots and are not authoritative for current behavior.

## spell-categories-and-create-light

- **Source:** `src/mage.cpp` (`spell_create_light`, lines `150-187` at `80b7f569`)
- **Provenance:** `Noobinabox, noobinabox` (`2019-2023`)

```text
/*
 *Spells are listed below have been split into five categories.
 * - Non Offensive spells.
 * - Teleportation spells.
 * - Offensive spells.
 * - Uruk Lhuth spells.
 * - Specilization spells.
 *Each group of spells is seperated by a double commented striaght line, with the group
 * name and which spells are withing the code segement.
 *Each single Spell function is seperated by a _SINGLE_ commented line, under which the
 * spells general details will commented.
 *I'm quite aware at the fact that this is probably not needed, but i think this is a
 * good practice, as it makes code easily readable.
 * Khronos 26/03/05
 */

/*-----------------------------------------------------------------------------------------------------------*/
/*-----------------------------------------------------------------------------------------------------------*/
/*
 * Non Offensive Spells
 * Spells in this segement in order
 * - Create Light
 * - Locate Living (plus the locate life coordinates function)
 * - Cure Self
 * - Detect Evil
 * - Reveal Life
 * - Shield
 * - Flash
 * - Vitalize Self
 * - Summon
 * - Identify
 */

/*-----------------------------------------------------------------------------------------------------------*/
/*
 * Spell Create light
 * Basically loads object 7006 (a brilliant orb of light) to the caster
 */
```

## spell-reveal-life-save-mechanics

- **Source:** `src/mage.cpp` (`spell_reveal_life`, lines `557-581` at `80b7f569`)
- **Provenance:** `noobinabox` (`2019`)

```text
/*
 * Saving a reveal spell:
 * Saving a reveal spell is a tricky deal, since we're dealing
 * with so many factors.  These are:
 *   - the hider's spell save: half of the hider's spell save
 *     is effective when determining a save against a reveal
 *     spell; this is accomplished by adding a negative bonus
 *     to the saves_spell function.
 *   - the hider's hide level: for every x points of hide level
 *     the hider is bonused by one spell save.  This x is
 *     dependent on the spell being cast; word of sight has a
 *     slightly higher x, thus making it harder to save.
 *   - the LEVELA/GET_PROF_MAGE difference: since the LEVELA /
 *     GET_PROF_MAGE difference is so extreme (in order to give
 *     offensive mid-ranged mages a much harder time), we have
 *     to give these mid-mages a bit of a bonus for reveal,
 *     otherwise, it'd be absolutely useless at lower levels,
 *     and this is not the intent of the LEVELA/GPM difference.
 *     We achieve this difference in the 'negative bonus' way.
 *
 * Additionally, when a reveal spell saves, it has a decent
 * chance to lower the hider's GET_HIDING value (hide level);
 * this chance is slightly higher for word of sight than it is
 * for reveal life.
 */
```

## spell-shield-balance-note

- **Source:** `src/mage.cpp` (`spell_shield`, lines `629-636` at `80b7f569`)
- **Provenance:** `Noobinabox, noobinabox` (`2019-2023`)

```text
/*----------------------------------------------------------------------------------------------------------*/
/* Spell Shield
 * Gives the caster a magical shield that absorbs damage
 * which is currently hugely disproportioned to the actual
 * ammount of mana lose, making this spell as it stands very
 * overpowered. IT NEEDS TO BE CHANGED
 * Khronos 27/03/05
 */
```

## spell-flash-balance-note

- **Source:** `src/mage.cpp` (`spell_flash`, lines `665-670` at `80b7f569`)
- **Provenance:** `noobinabox` (`2019`)

```text
/*
 * Flash Spell Whitie Only
 * Disengages the caster from their victim
 * Gives darkie races POA when cast in the same room as them
 * Should we prehaps give Darkies a similar ability?
 */
```

## spell-summon-removal-note

- **Source:** `src/mage.cpp` (`spell_summon`, lines `756-762` at `80b7f569`)
- **Provenance:** `Noobinabox, noobinabox` (`2019-2023`)

```text
/*
 * Summon spell
 * Transfers a character from where they are to
 * the casters room.
 * We don't use this spell anymore should it be completely
 * removed?
 */
```

## teleportation-spells-lore-note

- **Source:** `src/mage.cpp` (`Teleportation spells / random_exit`, lines `863-878` at `80b7f569`)
- **Provenance:** `noobinabox` (`2019`)

```text
/*----------------------------------------------------------------------------------------------------------*/
/*----------------------------------------------------------------------------------------------------------*/

/* Teleportation Spells
 *Spells in this segement in order
 * - Blink (and blink related funcations)
 * - Relocate
 * - Beacon
 * On the note of Teleportation spells they are very
 * UnTolkienish, even moreso than our other spells
 * should we perhaps give thought to removing them from the
 * game completely, with the possible exception of blink
 * Khronos 27/03/05
 */

/*----------------------------------------------------------------------------------------------------------*/
```

## spell-chill-ray-balance-note

- **Source:** `src/mage.cpp` (`spell_chill_ray`, lines `1380-1389` at `80b7f569`)
- **Provenance:** `noobinabox` (`2019`)

```text
/*----------------------------------------------------------------------------------------------------------*/
/*
 * Spell Chill Ray
 * This spell is supposed to do medium ammounts of damage
 * but is currently our MOST effective spells vs everything
 * its "freezeing" affect means people can spam chill ray smobs
 * and never get hit. Plus i've seen it do 48 damage a cast
 * This spell needs to be addresses ASAP AND CHANGED
 * Khronos 27/03/05
 */
```

## spell-lightning-bolt-spec-note

- **Source:** `src/mage.cpp` (`spell_lightning_bolt`, lines `1427-1437` at `80b7f569`)
- **Provenance:** `Noobinabox, noobinabox` (`2019-2023`)

```text
/*----------------------------------------------------------------------------------------------------------*/
/*
 * Spell Lightning bolt
 * Very effective spell if a little under used
 * Its fast and does reasonable damage, if we tweak chill ray
 * i can see this spell becomming more popular, also if lightning
 * spec was introduced this could become a prefered spell
 * On a side note if we do introduce spec lightning perhaps if a
 * player was speced in lightning there would be no lose of spell
 * affectiveness if they were indoors
 */
```

## spell-cone-of-cold-design-note

- **Source:** `src/mage.cpp` (`spell_cone_of_cold`, lines `1537-1545` at `80b7f569`)
- **Provenance:** `Noobinabox, noobinabox` (`2019-2023`)

```text
/*----------------------------------------------------------------------------------------------------------*/
/*
 * Spell cone of cold
 * Powerful upper end cold spell
 * not as popular as chill ray as it can't perma bash chars
 * Should we perhaps remove the directional stuff on this spell
 * Will we ever use it??
 * Khronos 27/03/05
 */
```

## spell-earthquake-balance-note

- **Source:** `src/mage.cpp` (`spell_earthquake`, lines `1631-1638` at `80b7f569`)
- **Provenance:** `noobinabox` (`2019`)

```text
/*----------------------------------------------------------------------------------------------------------*/
/*
 * Spell earthquake
 * Powerful spell that deals damage to every character in the room
 * has the ability to demolish Orc's quite quickly, perhaps orcs should
 * have a specific save vs the spell
 * Khronos 27/03/05
 */
```

## spell-lightning-strike-spec-note

- **Source:** `src/mage.cpp` (`spell_lightning_strike`, lines `1771-1780` at `80b7f569`)
- **Provenance:** `Noobinabox, noobinabox` (`2019-2023`)

```text
/*----------------------------------------------------------------------------------------------------------*/
/*
 * Spell lightning strike
 * Very powerful spell capable of doing huge damage
 * Only works when the weather is stormy
 * Perhaps in future if we imp a lighhning spec a character
 * speced in lightning won't have to wait on weather to cast
 * this spell (but have the damage reduced slightly)
 * Khronos 27/03/05
 */
```

## spell-blaze-history-note

- **Source:** `src/mage.cpp` (`spell_blaze`, lines `2275-2281` at `80b7f569`)
- **Provenance:** `noobinabox` (`2019`)

```text
/*
 * Spell blaze
 * powerful spell that sets the room the spell is casted in
 * on fire, literally.
 * Are we going to imp this every?
 * Khronos 27/03/05
 */
```

## spell-freeze-design-and-balance-note

- **Source:** `src/mage.cpp` (`spell_freeze`, lines `2374-2393` at `80b7f569`)
- **Provenance:** `Noobinabox, noobinabox` (`2019-2023`)

```text
/*
 * Bear in mind that `targ2' is the target_info structure that
 * contains our door.  Also realize that we don't really do any
 * exit validation at this point in the game; that's all been
 * done in (first) interpre.cc when the command was originally
 * entered, and then done again in spell_pa.cc's do_cast.
 *
 * TODO: now we just need to make a new 'is frozen' affection
 * for exits, add behavior all over the code for that flag
 * (mainly in stuff like do_open, do_close, maybe pick, and, of
 * course, the shaping interface [including manuals]).  We also
 * need a flag like NO_FREEZE for exits so that builders can
 * designate certain doors as unfreezable.
 */

/*
 *I think personally this spell is a bad idea,
 * i envisage alot of trap kills from it
 * Khronos 27/03/05
 */
```

## spell-mist-of-baazunga-design-note

- **Source:** `src/mage.cpp` (`spell_mist_of_baazunga`, lines `2420-2434` at `80b7f569`)
- **Provenance:** `noobinabox` (`2019`)

```text
/*
 * uruk mage spell: mist of baazunga
 * The mist of baazunga causes the room it is casted in to
 * be affected become dark for a short period of time.
 * Additionally, every room directly connected to the misted
 * room is affected.  The only other place where the mists
 * are dealt with is in affect_update_room in limits.cc:
 * that code maintains the mist, and causes it to float
 * about from room to room.
 *
 * TODO: mist should actually cause rooms to be dark.  We
 * should also generalize the affection "branching" code so
 * that we can also have things like blaze branch from room
 * to room.
 */
```

## spell-mist-of-baazunga-renewal-messages

- **Source:** `src/mage.cpp` (`spell_mist_of_baazunga`, lines `2467-2474` at `80b7f569`)
- **Provenance:** `Noobinabox, noobinabox` (`2019-2023`)

```text
        /*
         * This has been commented out for a pretty long time;
         * why exactly don't we want to output a message if the
         * caster is renewing the mists?
         *
         * act("$n breathes out dark mists.", TRUE, caster, 0, 0, TO_ROOM);
         * send_to_char("You breathe out dark mists.\n\r", caster);
         */
```
