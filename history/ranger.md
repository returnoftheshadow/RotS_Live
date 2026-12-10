# Historical comments from `src/ranger.cpp`

Verbatim pre-2026 developer comments archived from `src/ranger.cpp` to keep the source
readable without losing RotS design and engineering history. These notes are historical
snapshots and are not authoritative for current behavior.

## check-gather-conditions-nested-switch

- **Source:** `src/ranger.cpp` (`check_gather_conditions`, lines `304-309` at `80b7f569`)
- **Provenance:** `Noobinabox` (`2018-2023`)

```text
    /*
     * The way gather was originally implemented was terrible,
     * because of this i have to but in a second checker for
     * argument here to stop a bug. Nested switch statements
     * using the same variable to switch is a bad idea. . .
     */
```

## do-hide-well-flag-persistence

- **Source:** `src/ranger.cpp` (`do_hide`, lines `662-669` at `80b7f569`)
- **Provenance:** `Noobinabox` (`2018-2023`)

```text
    /*
     * We can't use an in-function `well' flag for this.  why?  because then
     * we charge the player 5* as many beats for hide, then return.  we're
     * then called again to perform the actual hide, but our well variable
     * has been lost.  making `well' static well also not work, because then
     * if two people hid on the same tick, we could confuse who hid well and
     * who did not
     */
```

## do-trap-subcommand-callbacks

- **Source:** `src/ranger.cpp` (`do_trap`, lines `1204-1222` at `80b7f569`)
- **Provenance:** `Noobinabox` (`2018-2023`)

```text
    /*
     * Subcommand callbacks:
     *  -1   Cancel the current trap.  See the SUPER HACK note in case 2 to
     *       see what the purpose of ignore_recursion is.
     *   0   Command issued by a player or mob.  Has either a text keyword
     *       as an argument or has no argument.
     *   1   Callback: trap setup complete.  We cheat a little and store
     *       important target data on the character's waiting structure.
     *       This may cause problems if some other wait activity happens,
     *       because then the target data for our trap will be cleared.
     *   2   do_trap was called from react_trap in spec_pro.cc.  This means
     *       that someone has entered the room with ch.  If the person who
     *       entered matches ch's target data, then ch will attempt to trap
     *       them.  We delay ch's trap for 1 game tick before letting it go
     *       off.
     *   3   The trap is actually occurring.  Damage and bash the victim if
     *       the trap is successful.  Damage and success percent are heavily
     *       based on ambush success and damage.
     */
```

## do-trap-ignore-recursion-hack

- **Source:** `src/ranger.cpp` (`do_trap`, lines `1274-1286` at `80b7f569`)
- **Provenance:** `Noobinabox` (`2018-2023`)

```text
        /*
         * XXX: SUPER HACK.  If we are here, then case 1 has happened already.
         * In case 1, we store trap's target information in the character's
         * delay variable.  However, when we call WAIT_STATE_FULL, it will call
         * complete_delay, which will then call do_trap with subcmd -1 to clear
         * the data we stored there.  Once those targets are deleted, we're
         * screwed.
         *
         * So what we have here is a static variable that we set to 1 when we
         * know this screwball scenario is going to happen.  When ignore_recursion
         * is 1, then case -1 above reacts accordingly and does not clear the
         * target data.
         */
```

## snuck-in-design-notes

- **Source:** `src/ranger.cpp` (`snuck_in`, lines `1909-1929` at `80b7f569`)
- **Provenance:** `Noobinabox` (`2018`)

```text
/*
 * Used when a character successfully sneaks into a room
 * without anyone noticing.  As the name implies, `snuck_in'
 * assumes that `ch' has snuck into his new room successfully;
 * this, of course, assumes that `ch' is at least sneaking!
 * Note also that the small hide value awarded by snuck_in is
 * a normal hide value, and will vanish should the character
 * perform any revealing action; because of the HIDE_SNUCK_IN
 * bit, stop_hiding needs to unset this bit in addition to
 * removing the GET_HIDING level.  snuck_in also facilitates
 * the small delay associated with using sneak.
 * The purpose is to:
 *   - notify the player that he moved without catching attention,
 *     assuming that there is at least one visible character visible
 *     to `ch' in the room he is entering.
 *   - cause a regular hide (this is so that sneak can actually be
 *     used vs. mobs.)
 *   - set the SNUCK_IN bit in specials2, so that get_real_stealth
 *     calls can determine whether or not we should bonus this
 *     character for his sneaking
 */
```

## snuck-in-wait-state-and-double-delays

- **Source:** `src/ranger.cpp` (`snuck_in`, lines `1949-1976` at `80b7f569`)
- **Provenance:** `Noobinabox` (`2018-2023`)

```text
    /*
     * If you're hunting, we don't want sneak to make your hunt delay
     * non-existent, so we add the hunt delay to the sneak delay if
     * you're hunting.
     *
     * For those confused as to why we use the variable `wait': since
     * macro expansion simply replaces the text in the macro with the
     * text we send it as arguments, sending 'ch->delay.wait_value + 2'
     * doesn't actually work.  WAIT_STATE is called, it calls
     * WAIT_STATE_FULL, which will call abort_delay (in the case of
     * hunt), which will set ch->delay.wait_value to 0.  Your wait time
     * will still be using the simple ch->delay.wait_value + 2 syntax
     * when it actually performs the wait_value assignment in
     * WAIT_STATE_FULL, but the value in ch->delay.wait_value will
     * already be 0.
     *
     * Another worthy thing to note is that the WAIT_STATE macros seem
     * to go through a lot of angst to circumvent the buzz-worthy 'double
     * delays'; a double delay is just what is happening here: the hunt
     * delay is still active, and we're throwing another on top of it.
     * I don't really see what the problem with this is, assuming both
     * delays were set with WAIT_STATE (and they are, for this case).
     * Notice that if anyone ever muddles any sort of delay, sneak won't
     * destroy the delay's value, but it'll destroy its other info.. not
     * quite sure what we should do about this.
     */

    // Characters that are stealth spec do not have a sneak delay.
```

## hide-prof-tuning-ranges

- **Source:** `src/ranger.cpp` (`hide_prof`, lines `2013-2030` at `80b7f569`)
- **Provenance:** `Noobinabox` (`2018`)

```text
/*
 * hide_prof calculates the level of GET_HIDING that `hider'
 * should be able to hide himsef at, using mainly the number
 * generated by get_real_stealth and `hider's hide skill.
 * See get_real_stealth to see what's involved in this.
 *
 * Numbers for non-30 ranger below are absolete
 * hide_chance for a level 30 ranger with 100% hide and 100%
 * stealth in the an average stealth-bonus area operates in the
 * range of [75, 125].  A level 36 ranger hobbit with 100% hide/
 * stealth in the highest stealth area pulls a hide_chance in the
 * range of [135, 180].  In all generality, it's pretty safe to
 * target the [110, 140] range as the "legend hide" range.
 *
 * Note: the low end of the ranges above assume the hider is
 * performing a normal hide; the high end assumes the hider is
 * performing a hide well.
 */
```

## shoot-calculate-damage-history

- **Source:** `src/ranger.cpp` (`shoot_calculate_damage`, lines `2169-2182` at `80b7f569`)
- **Provenance:** `Noobinabox` (`2018`)

```text
/*
 * shoot_calculate_damage
 *
 * Damage should be based on the archer's ranger level, dexterity modifier,
 *  the arrows that they are using, and the bow that they are using.
 *
 * If the archer performs an accurate shot, the target's armor is ignored.
 * --------------------------- Change Log --------------------------------
 * slyon: Jan 24, 2017 - Created function
 * drelidan: Jan 31, 2017 - First pass implementation.  Doesn't take weapon or
 *   arrow type into account.
 * slyon: Feb 3, 2017 - Added arrowto_dam into the equation
 * drelidan: Feburary 7, 2017 - Add weapon damage into the equation.
 */
```

## move-arrow-to-victim-design

- **Source:** `src/ranger.cpp` (`move_arrow_to_victim`, lines `2315-2328` at `80b7f569`)
- **Provenance:** `Noobinabox` (`2018-2022`)

```text
/*
 * move_arrow_to_victim will take the arrow out of the shooters quiver and
 * tag the arrow with their character_id. After that it will move the arrow
 * into the victims inventory. We tag the arrow so the shooter can type recover
 * after the kill, and it will return all arrows with his character_id on it.
 *
 * This function will also handle the breaking of arrows based on the
 * victims armor and percentage on arrows themselves.
 *
 * Returns true if the arrow was moved to the victim, false if it was destroyed.
 * --------------------------- Change Log --------------------------------
 * slyon: Jan 25, 2017 - Created function
 * drelidan: Jan 26, 2017 - Implemented function logic.
 */
```

## move-arrow-to-room-design

- **Source:** `src/ranger.cpp` (`move_arrow_to_room`, lines `2348-2360` at `80b7f569`)
- **Provenance:** `Noobinabox` (`2018-2023`)

```text
/*
 * move_arrow_to_room will take the arrow out of the shooters quiver and
 * tag the arrow with their character_id. After that it will deposit the arrow
 * on the ground. We tag the arrow so the shooter can type recover
 * after the kill and it will return all arrows with his character_id on it.
 *
 * This function will also handle the breaking of arrows based on the
 * victims armor and percentage on arrows themself.
 *
 * Returns true if the arrow was moved to the victim, false if it was destroyed.
 * --------------------------- Change Log --------------------------------
 * drelidan: Feb 07, 2017 - Created function
 */
```

## do-scan-design-notes

- **Source:** `src/ranger.cpp` (`do_scan`, lines `2905-2913` at `80b7f569`)
- **Provenance:** `Noobinabox` (`2018`)

```text
/*=================================================================================
   do_scan:
   This will scan all rooms in a straight line from the player and report back
   all mobs in the rooms. The characters ranger level determines how far they
   can scan. There are two hard stops for the loop one is if the room is dark and
   the player doesn't have infravision and two is if the direction is a door.
   ------------------------------Change Log---------------------------------------
   slyon: Sept 6, 2017 - Documented
==================================================================================*/
```

## mark-calculate-duration-formula

- **Source:** `src/ranger.cpp` (`mark_calculate_duration`, lines `2990-2996` at `80b7f569`)
- **Provenance:** `Noobinabox` (`2018`)

```text
/*=================================================================================
   mark_calculate_duration:
   The duration for mark is ranger level - 10 and then ranger_level / 2 *
   sec_per_mud_hour(60) * 4 / pulse_fast_update (12)
   ------------------------------Change Log---------------------------------------
   slyon: Sept 5, 2017 - Created
==================================================================================*/
```

## mark-calculate-damage-rationale

- **Source:** `src/ranger.cpp` (`mark_calculate_damage`, lines `3004-3010` at `80b7f569`)
- **Provenance:** `Noobinabox` (`2018-2023`)

```text
/*=================================================================================
   mark_calculate_damage:
   Here we do a simple damage calculation on mark. It's damage is similar to
   magic missile. The mark ability isn't meant to do that much damage.
   ------------------------------Change Log---------------------------------------
   slyon: Sept 5, 2017 - Created
==================================================================================*/
```

## on-mark-miss-original-archery-design

- **Source:** `src/ranger.cpp` (`on_mark_miss`, lines `3048-3054` at `80b7f569`)
- **Provenance:** `Noobinabox` (`2018`)

```text
/*=================================================================================
   on_mark_miss:
   If the harad archer misses his mark it moves the arrow they used to shoot
   to the room they are in.
   ------------------------------Change Log---------------------------------------
   slyon: Sept 5, 2017 - Created
==================================================================================*/
```

## mark-calculate-success-history

- **Source:** `src/ranger.cpp` (`mark_calculate_success`, lines `3060-3068` at `80b7f569`)
- **Provenance:** `Noobinabox, Seth Lyon` (`2018-2020`)

```text
/*=================================================================================
   mark_calculate_success:
   Here we calculate the success chance of the Haradrim using the mark skill. Current
   forumla is ranger level + (ranger dex / 2) + (mark skill / 2)
   ------------------------------Change Log---------------------------------------
   slyon: Sept 6, 2017 - Created
   slyon: June 12, 2018 - Remove archery and make success based on touch attack
   slyon: April 21, 2020 - Changes success rate to a better formula
==================================================================================*/
```

## do-mark-ability-design

- **Source:** `src/ranger.cpp` (`do_mark`, lines `3184-3193` at `80b7f569`)
- **Provenance:** `Noobinabox` (`2018`)

```text
/*=================================================================================
   do_mark:
   This is a race specific harad ability. It will mark the victim and they
   will leave a blood trail as they enter and leave rooms. It will also
   slow down movement regeneration. When the harad is shooting a marked target they
   will receive a bonus on damage and their success rate.
   Cure self and regeneration will reduce the duration of the mark ability.
   ------------------------------Change Log---------------------------------------
   slyon: Sept 5, 2017 - Created
==================================================================================*/
```

## do-blinding-ability-design

- **Source:** `src/ranger.cpp` (`do_blinding`, lines `3435-3441` at `80b7f569`)
- **Provenance:** `Noobinabox` (`2018`)

```text
/*=================================================================================
  do_blinding:
  This is a race specific harad ability. It will blind the target provided the harad
  has GATHER_DUST in his inventory and the target fails their dex and con save.
  ------------------------------Change Log---------------------------------------
  slyon: Sept 27, 2017 - Created
==================================================================================*/
```

## do-bendtime-ability-design

- **Source:** `src/ranger.cpp` (`do_bendtime`, lines `3626-3633` at `80b7f569`)
- **Provenance:** `Noobinabox` (`2018-2023`)

```text
/*=================================================================================
  do_bendtime:
  This is a race specific harad ability. It will allow the Haradrim to double it's
  current energy and increase their temporary ob by 20, for a short duration.
  The cost of this skill is the players max mana and 100 moves.
  ------------------------------Change Log---------------------------------------
  slyon: Oct 04, 2018 - Created
==================================================================================*/
```

## do-windblast-ability-design

- **Source:** `src/ranger.cpp` (`do_windblast`, lines `3811-3819` at `80b7f569`)
- **Provenance:** `noobinabox` (`2019`)

```text
/*=================================================================================
  do_windblast:
  This is a race specific harad ability. Each creature in the room must make a
  saving throw. Any creature that fails their saving throw takes damage and are
  pushed out of the room, random directions. On a successful save, they take reduced
  damage.
  ------------------------------Change Log---------------------------------------
  slyon: Feb 17, 2019 - Created
==================================================================================*/
```
