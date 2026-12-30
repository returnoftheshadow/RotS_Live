# Historical comments from `src/fight.cpp`

Verbatim pre-2026 developer comments archived from `src/fight.cpp` to keep the source
readable without losing RotS design and engineering history. These notes are historical
snapshots and are not authoritative for current behavior.

## stop-fighting-energy-delay-intent

- **Source:** `src/fight.cpp` (`stop_fighting`, lines `283-287` at `80b7f569`)
- **Provenance:** `Noobinabox` (`2018-2023`)

```text
    /*
     *If we didn't find a character above, and ch has not regenned energy or
     * has mental delay, and ch is alive (stunned or better), ch is no longer
     * fighting anyone, and we return.
     */
```

## move-gold-duplication-loophole

- **Source:** `src/fight.cpp` (`move_gold`, lines `550-559` at `80b7f569`)
- **Provenance:** `Noobinabox` (`2017`)

```text
/*
 * This fucntion creates and put money
 * into the corpse. It also prevents a gold
 * duplication loophole.
 * It also sets, after death, the characters
 * gold back to zero.
 * If the option passed in is zero we place the gold
 * in the object "object", if its not zero it all drops
 * on the ground.
 */
```

## corpse-decay-time-duration-rationale

- **Source:** `src/fight.cpp` (`corpse_decay_time`, lines `578-584` at `80b7f569`)
- **Provenance:** `Noobinabox` (`2017`)

```text
/*
 * This function determines how long the corpse will last
 * before it decays. I've added an extra int value called
 * duration here. This is just for possible future re-use
 * of the function. Might be nice to have varying decay
 * times in certain circumstances.
 */
```

## remove-random-item-tuning

- **Source:** `src/fight.cpp` (`remove_random_item`, lines `602-607` at `80b7f569`)
- **Provenance:** `Noobinabox` (`2017`)

```text
/*
 * This function gives a 4% random chance of an item disappearing
 * At most 1 item goes if your carrying under 25 items.
 * The first two objects that an NPC carries are immune to the
 * chance of being taken.
 */
```

## die-mob-memory-critique

- **Source:** `src/fight.cpp` (`die`, lines `1079-1085` at `80b7f569`)
- **Provenance:** `Noobinabox` (`2018-2023`)

```text
        /*
         * If a mob kills a player, it no longer has memory of the player.
         *
         * Greeeeaaaat, so if a player dies to one mob with memory, every
         * other mob who remembers the player still has him on memory.  So
         * death isn't a clean start-over.
         */
```

## damage-shield-spell-designs

- **Source:** `src/fight.cpp` (`damage`, lines `1963-1997` at `80b7f569`)
- **Provenance:** `Noobinabox` (`2018-2023`)

```text
    /*
     * Seether's shield:
     * If the victim has the shield spell up, we're going to take
     * some of his mana before his hitpoints, if he makes the roll.
     * It will only drain mana to 1 (not 0) and will do at -least-
     * 1 hp of damage; we allow for the hit to take at most all of
     * their mana minus one.
     *   if(affected_by_spell(victim, SPELL_SHIELD) &&
     *      attacktype != SKILL_AMBUSH) {
     *     if(number(1, 101) < (29 + GET_PROF_LEVEL(PROF_MAGE, victim) * 2)) {
     *       int shield_prof, mana_remove = 0;
     *
     *       shield_prof = number(1, GET_PROF_LEVEL(PROF_MAGE, victim)) +
     *                     number(1, GET_MANA(victim) / 3);
     *       mana_remove = MIN(MIN(dam - 1, shield_prof), GET_MANA(victim));
     *       GET_MANA(victim) -= mana_remove;
     *       dam -= mana_remove;
     *     }
     *   }
     *
     *
     * Fingol's shield:
     * We should compare the two - see how they work in the game.  If
     * the victim has shield spell up it absorbs up to 40% of damage
     * remaining by now (after other abs etc) at a cost of mana
     * dependent on mage level.  My simple version: 20 / mage_level
     * cost in mana.
     *
     * Dim's shield:
     *   mana cost = level * 20 / mage_level +
     *               number(0, mage_level) > i * 20 % mage_level ? 1 : 0;
     *
     * 01/01/00: now we check that attack is not bash, else damage will
     * be absorbed and the bash message won't be given.
     */
```

## armor-effect-torches-could-parry

- **Source:** `src/fight.cpp` (`armor_effect`, lines `2369-2376` at `80b7f569`)
- **Provenance:** `Noobinabox` (`2017`)

```text
/*
 * Given a hit location and a damage, calculate how much damage
 * should be done after the victim's armor is factored in.  The
 * modified amount is returned.
 *
 * This used to be (tmp >= 0); this implied that torches
 * could parry. - Tuh
 */
```

## armor-effect-smiting-bone-crushing

- **Source:** `src/fight.cpp` (`armor_effect`, lines `2420-2437` at `80b7f569`)
- **Provenance:** `Noobinabox` (`2018-2023`)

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

## hit-non-damage-engagement-note

- **Source:** `src/fight.cpp` (`hit`, lines `2805-2824` at `80b7f569`)
- **Provenance:** `Noobinabox` (`2018-2023`)

```text
    /*
     * Following moved here from damage function, so dodge/parry
     * would engage.  It might be better done by just rewriting
     * dodge to go through damage parser, we'll see.
     *
     * Later: I think it could be marginally better to send this
     * code through the damage function, mainly so that we don't
     * have to worry about duplicated code.  However, we might
     * not have a very elegant way to preclude parries/dodges
     * from calling the SPECIAL_DAMAGE proc in that case.
     *
     * NOTE: Everything beyond this point happens ONLY if 'ch'
     * didn't have enough energy to hit, or 'ch' was parried,
     * dodged or evaded.  If any amount of damage is dealt
     * (whether it be by riposte, a normal hit, etc), this code
     * is not reached, and its functionality is duplicated in
     * damage().  It is for this reason why I think these calls
     * for SPECIAL_DAMAGE procs are highly out of place, and
     * this mess of position updating is also absolutely horrid.
     */
```
